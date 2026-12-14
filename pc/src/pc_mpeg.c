/* PC port: movie decoding for pc_movie.c with pl_mpeg (MPEG-1 video + MP2 audio).
 *
 * The disc's MOVIE/MV_*.PSS files are converted once by pc/tools/convert_movies.py into
 * MV_*.MPG next to them. Video frames are picked by wall-clock time since the movie started
 * (minus pauses) so picture and sound stay together even if the game drops a frame; audio is
 * kept a little ahead in its own mixer voice.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PL_MPEG_IMPLEMENTATION
#include "../third_party/pl_mpeg.h"

#include "pc_audio.h"
#include "pc_kernel.h"
#include "pc_os.h"
#include "pc_platform.h"

static plm_t* plm;
static int voice = -1;
static double start_time, pause_start, paused_total;
static int paused;
static int volume;              /* 0 .. -960 (0.1 dB) */
static double video_time;       /* time of the newest decoded frame, from the first frame */
static double base_time;
static int ended;
static double audio_fed;        /* seconds of sound queued for the open movie */

/* INI movie_vblank_sync=1: with vsync_lock on a ~60.0 Hz display the picture is paced by the game's vblank count (one 29.97 fps frame
 * per 2 vblanks) instead of by the wall clock, so no frame is ever held 3 refreshes or skipped. The movie then runs display_hz/59.94
 * times faster than real time (0.1% at 60.000 Hz); the sound is queued at the same scaled sample rate to stay in sync.
 * Anything else (no lock, a 59.94 Hz display, a rate that is not within 1% of 59.94) keeps the wall clock. */
#define MOVIE_NOMINAL_HZ 59.94
static int vb_sync;
static double vb_ratio = 1.0;
static unsigned int vb_start, vb_pause_start, vb_paused;
static unsigned int vb_calls;   /* llamadas a pcMpegUpdate (frames del juego) desde que empezo el video */
static long vb_target;          /* indice del ultimo frame de video que ya toca mostrar */

/* Ritmo de los frames de video que llegan a pantalla (resumen en el log al cerrar): vblanks del juego entre dos frames nuevos, frames
 * decodificados y no mostrados, e intervalo real entre frames nuevos. */
static unsigned int st_shown, st_skipped, st_gap[5];    /* gap[0..3] = 1, 2, 3, 4+ vblanks; gap[4] = otros (primer frame) */
static unsigned int st_last_vb;
static double st_last_t, st_sum, st_sum2, st_max;
static unsigned int st_n;

static void stats_reset(void)
{
    st_shown = st_skipped = st_n = 0;
    memset(st_gap, 0, sizeof(st_gap));
    st_last_vb = 0;
    st_last_t = st_sum = st_sum2 = st_max = 0.0;
}

static void stats_log(void)
{
    if (st_shown > 1)
    {
        double mean = (st_n > 0) ? st_sum / st_n : 0.0;
        double var = (st_n > 0) ? st_sum2 / st_n - mean * mean : 0.0;

        pcLog("movie: ritmo: %u frames mostrados, %u saltados; vblanks entre frames: 1=%u 2=%u 3=%u 4+=%u; intervalo %.2f ms (desv %.2f, max %.1f)",
              st_shown, st_skipped, st_gap[0], st_gap[1], st_gap[2], st_gap[3], mean, sqrt(var > 0.0 ? var : 0.0), st_max);
    }
}

void pcMpegClose(void);

int pcMpegOpen(const char* path)
{
    pcMpegClose();

    plm = plm_create_with_filename(path);

    if (plm == NULL)
    {
        return 0;
    }

    plm_set_loop(plm, 0);
    plm_set_audio_enabled(plm, plm_get_num_audio_streams(plm) > 0);

    if (plm_get_num_audio_streams(plm) > 0)
    {
        voice = pcAudioOpenVoice();
        pcAudioSetVoiceLabel(voice, "movie");
    }

    start_time = pcOsTime();
    stats_reset();
    vb_sync = 0;
    vb_ratio = 1.0;

    if (pcIniGetInt("movie_vblank_sync", 0) != 0)
    {
        double hz = pcKernelGameVblankHz();
        double r = (hz > 0.0) ? hz / MOVIE_NOMINAL_HZ : 0.0;

        if (r > 0.0 && fabs(r - 1.0) > 0.0003 && fabs(r - 1.0) < 0.01)
        {
            vb_sync = 1;
            vb_ratio = r;
            vb_start = pcKernelVblankCount();
            vb_paused = 0;
            vb_calls = 0;
            vb_target = 0;
            pcLog("movie: sincronizada con el vblank (%.4f Hz de juego, el video y el sonido van x%.5f)", hz, r);
        }
    }

    paused = 0;
    paused_total = 0;
    video_time = -1;
    ended = 0;
    audio_fed = 0;

    /* each movie starts at full volume, as with a new Sofdec player on the PS2; the game only
     * lowers it while fading a skipped movie out, and that must not carry over to the next one */
    volume = 0;

    pcLog("movie: %s (%dx%d, %.1f s)", path, plm_get_width(plm), plm_get_height(plm), plm_get_duration(plm));
    pcLog("movie: %d audio stream(s), mixer voice %d, volume %d", plm_get_num_audio_streams(plm), voice, volume);

    return 1;
}

/* frame size of the open movie; 0 when none is open */
int pcMpegSize(int* w, int* h)
{
    if (plm == NULL)
    {
        return 0;
    }

    *w = plm_get_width(plm);
    *h = plm_get_height(plm);
    return 1;
}

void pcMpegClose(void)
{
    if (plm != NULL)
    {
        stats_log();
        pcLog("movie: closed after %.1f s, %.1f s of sound queued, volume %d", pcOsTime() - start_time - paused_total,
              audio_fed, volume);
    }

    if (voice >= 0)
    {
        pcAudioCloseVoice(voice);
        voice = -1;
    }

    if (plm != NULL)
    {
        plm_destroy(plm);
        plm = NULL;
    }
}

void pcMpegPause(int on)
{
    if (on && !paused)
    {
        pause_start = pcOsTime();
        vb_pause_start = pcKernelVblankCount();
    }
    else if (!on && paused)
    {
        paused_total += pcOsTime() - pause_start;
        vb_paused += pcKernelVblankCount() - vb_pause_start;
    }

    paused = on;
}

void pcMpegSetVolume(int vol)
{
    volume = vol;
}

static void feed_audio(double ahead)
{
    static short left[1152 * 4], right[1152 * 4];
    int rate = plm_get_samplerate(plm);

    while ((voice >= 0) && (pcAudioQueuedSamples(voice) < (int)(rate * ahead)))
    {
        plm_samples_t* s = plm_decode_audio(plm);
        unsigned int i;

        if (s == NULL)
        {
            break;
        }

        for (i = 0; i < s->count; i++)
        {
            float l = s->interleaved[i * 2] * 32767.0f, r = s->interleaved[i * 2 + 1] * 32767.0f;

            left[i] = (short)((l > 32767) ? 32767 : (l < -32768) ? -32768 : l);
            right[i] = (short)((r > 32767) ? 32767 : (r < -32768) ? -32768 : r);
        }

        pcAudioQueue(voice, left, right, (int)s->count, vb_sync ? (int)(rate * vb_ratio + 0.5) : rate, volume, -15, 15);
        audio_fed += (double)s->count / rate;
    }
}

/* Advance to the frame due now. Returns 1 if rgba (w*h*4, alpha 0x80) holds a new frame,
 * 0 if the current frame stays, -1 when the movie has ended. */
int pcMpegUpdate(unsigned char* rgba, int max_bytes, int* w, int* h)
{
    double now;
    plm_frame_t* frame = NULL;
    unsigned int decoded = 0;

    if (plm == NULL || ended)
    {
        return -1;
    }

    if (paused)
    {
        return 0;
    }

    feed_audio(0.25);

    if (vb_sync)
    {
        /* Un frame de video por frame del juego (2 vblanks): contar los vblanks en cada llamada no sirve, porque el contador va 1 por delante o por
         * detras segun el instante exacto de la llamada y el frame se mostraba un ciclo tarde o se saltaba. El contador solo corrige despues de
         * un ttiron grande (mas de 1.5 frames de diferencia). */
        double fps = plm_get_framerate(plm);
        double by_vb = (double)(unsigned int)(pcKernelVblankCount() - vb_start - vb_paused) * fps / MOVIE_NOMINAL_HZ;

        if (vb_calls == 0) vb_target = 0; else vb_target++;
        vb_calls++;
        if (by_vb - (double)vb_target >= 1.5 || (double)vb_target - by_vb > 1.5) vb_target = (long)(by_vb + 0.5);
        now = ((double)vb_target + 0.25) / fps;
    }
    else
    {
        now = pcOsTime() - start_time - paused_total;
    }

    /* decode until the newest frame is the one due now (always at least the first frame) */
    while ((video_time < 0) || (video_time + 1.0 / plm_get_framerate(plm) <= now))
    {
        plm_frame_t* f = plm_decode_video(plm);

        if (f == NULL)
        {
            ended = 1;

            if (frame == NULL)
            {
                return -1;
            }

            break;
        }

        if (video_time < 0)
        {
            base_time = f->time;
        }

        frame = f;
        decoded++;
        video_time = f->time - base_time;
    }

    if (frame == NULL)
    {
        return 0;
    }

    if ((int)(frame->width * frame->height * 4) > max_bytes)
    {
        return 0;
    }

    plm_frame_to_rgba(frame, rgba, frame->width * 4);

    {
        unsigned int vb = pcKernelVblankCount();
        double t = pcOsTime();

        if (st_shown > 0)
        {
            unsigned int g = vb - st_last_vb;
            double dt = (t - st_last_t) * 1000.0;

            st_gap[(g >= 1 && g <= 3) ? g - 1 : (g >= 4 ? 3 : 4)]++;
            st_sum += dt; st_sum2 += dt * dt; st_n++;
            if (dt > st_max) st_max = dt;
        }

        if (decoded > 1) st_skipped += decoded - 1;
        st_shown++;
        st_last_vb = vb;
        st_last_t = t;
    }

    {
        unsigned int i, n = frame->width * frame->height;

        for (i = 0; i < n; i++)
        {
            rgba[i * 4 + 3] = 0x80;
        }
    }

    *w = (int)frame->width;
    *h = (int)frame->height;

    return 1;
}
