/* PC port: ADXRNA, the output stage of CRI ADX (replaces adx_rnap.c + ps2_rna.c).
 *
 * The ADX decoder writes 16-bit PCM for each channel into a stream joint (SJ): lane 1 holds
 * decoded data, lane 0 free space. On the PS2 the RNA layer shipped that data to the IOP's PCM
 * mixer. Here ADXRNA_ExecServer (ADX server thread, every vsync) keeps a short queue filled in
 * pcAudio, which plays it through SDL.
 *
 * Playback position: ADXT_GetTimeSfreq2() computes decoded samples - ADXRNA_GetNumData(), so
 * GetNumData() must count everything decoded but not yet played.
 */
#include <string.h>

#include "../../include/cri/mwlib/ee/lib/libadxe/adx_rnap.h"

#include "pc_platform.h"
#include "pc_audio.h"

#define MAX_RNA 8

typedef struct {
    int used;
    int maxnch;
    int nch;
    SJ sj[2];
    int plysw;
    int trnsw;
    int sfreq;
    int vol;          /* 0 .. -960 (0.1 dB units) */
    int pan[2];       /* -15 .. 15 */
    int bps;
    int voice;        /* pcAudio voice */
    /* diagnostico (solo log): ventana de ~5 s */
    double d_t0;
    double d_minq_ms;     /* cola minima vista antes de rellenar */
    int d_short;          /* veces que el decodificador no tenia las muestras pedidas */
    int d_short_n;        /* muestras que faltaron (int: "long" es de 64 bits en este archivo y rompia el formato del log) */
    int d_got;            /* muestras entregadas al mezclador en la ventana */
    int d_episodes;       /* veces que pasa de no tener nada a tener datos */
    int d_had;            /* la llamada anterior entrego datos */
    int d_calls;
    double d_gap_max_ms;  /* mayor hueco entre dos llamadas de ExecServer */
    double d_last;
} PcRna;

extern double pcOsTime(void);

static PcRna rnas[MAX_RNA];
static int initialized;

void ADXRNA_Init(void)
{
    if (!initialized)
    {
        memset(rnas, 0, sizeof(rnas));
        initialized = 1;
    }
}

void ADXRNA_Finish(void)
{
}

ADXRNA ADXRNA_Create(SJ* sj, Sint32 maxnch)
{
    int i, ch;

    for (i = 0; i < MAX_RNA; i++)
    {
        if (!rnas[i].used)
        {
            PcRna* r = &rnas[i];

            memset(r, 0, sizeof(*r));

            r->used = 1;
            r->maxnch = maxnch;
            r->nch = maxnch;
            r->sfreq = 44100;
            r->bps = 16;

            for (ch = 0; ch < maxnch; ch++)
            {
                r->sj[ch] = sj[ch];
            }

            r->voice = pcAudioOpenVoice();
            pcAudioSetVoiceLabel(r->voice, "adx");

            return r;
        }
    }

    return NULL;
}

void ADXRNA_Destroy(ADXRNA rna)
{
    PcRna* r = (PcRna*)rna;

    r->plysw = 0;
    pcAudioCloseVoice(r->voice);
    r->used = 0;
}

void ADXRNA_SetTransSw(ADXRNA rna, Sint32 sw)
{
    ((PcRna*)rna)->trnsw = sw;
}

void ADXRNA_SetPlaySw(ADXRNA rna, Sint32 sw)
{
    PcRna* r = (PcRna*)rna;

    if (sw && !r->plysw)
    {
        pcLog("adx: play %d ch, %d Hz", r->nch, r->sfreq);
    }

    if (!sw)
    {
        pcAudioFlushVoice(r->voice);
    }

    r->plysw = sw;
}

/* Called by ADXT_StopWithoutLsc() (adx_tlk.c) where the PS2 version reset its IOP buffers. */
void pcAdxRnaReset(ADXRNA rna)
{
    PcRna* r = (PcRna*)rna;

    r->trnsw = 0;
    pcAudioFlushVoice(r->voice);
}

void ADXRNA_GetTime(ADXRNA rna, Sint32* ncount, Sint32* tscale)
{
    (void)rna;

    /* same as PS2RNA_GetTime: the ADXT layer derives time from decoded - queued samples */
    *ncount = 0;
    *tscale = 48000;
}

static int sj_samples(SJ sj, int lane)
{
    return SJ_GetNumData(sj, lane) / 2;
}

Sint32 ADXRNA_GetNumData(ADXRNA rna)
{
    PcRna* r = (PcRna*)rna;

    return sj_samples(r->sj[0], 1) + pcAudioQueuedSamples(r->voice);
}

Sint32 ADXRNA_GetNumRoom(ADXRNA rna)
{
    return sj_samples(((PcRna*)rna)->sj[0], 0);
}

/* Move up to n samples per channel out of the stream joints (into pcAudio). */
static int consume(PcRna* r, int n)
{
    static short buf[2][4096];
    int ch, done = 0;

    for (ch = 0; ch < r->nch; ch++)
    {
        int avail = sj_samples(r->sj[ch], 1);

        if (avail < n)
        {
            n = avail;
        }
    }

    while (done < n)
    {
        int chunk = n - done;

        if (chunk > 4096)
        {
            chunk = 4096;
        }

        for (ch = 0; ch < r->nch; ch++)
        {
            int got = 0;

            while (got < chunk)
            {
                SJCK ck;

                SJ_GetChunk(r->sj[ch], 1, (chunk - got) * 2, &ck);

                if (ck.len <= 0)
                {
                    break;
                }

                memcpy(&buf[ch][got], ck.data, ck.len);
                got += ck.len / 2;

                SJ_PutChunk(r->sj[ch], 0, &ck);
            }
        }

        pcAudioQueue(r->voice, buf[0], (r->nch > 1) ? buf[1] : NULL, chunk, r->sfreq, r->vol,
                     r->pan[0], (r->nch > 1) ? r->pan[1] : r->pan[0]);

        done += chunk;
    }

    return n;
}

extern int pcIniGetInt(const char* key, int def);
extern volatile long adxps2_vsync_skipped;   /* vblanks in which the ADX thread was still busy (adx_mps2.c) */

/* INI adx_queue_ms (defecto 100): cuanto audio por delante del dispositivo mantiene cada voz ADX. Si el servidor ADX tarda mas que eso en volver
 * (se le despierta en cada vblank, pero no si sigue ocupado con el pase anterior) la cola se vacia y se oye un corte; luego entra de golpe lo
 * atrasado. El anillo del mezclador guarda 1.36 s, asi que hasta 1000 ms caben. Solo afecta a las voces ADX (musica, voces, ambientes), no a los
 * efectos del SPU, y ADXRNA_GetNumData suma la cola, asi que el resto del reproductor ve lo mismo. */
static int adx_queue_ms(void)
{
    static int ms = -1;

    if (ms < 0)
    {
        ms = pcIniGetInt("adx_queue_ms", 100);
        if (ms < 50) ms = 50;
        if (ms > 1000) ms = 1000;
        pcLog("adx: colchon de audio por voz %d ms (adx_queue_ms)", ms);
    }
    return ms;
}

void ADXRNA_ExecServer(void)
{
    int i;
    static double skip_t0;
    static long skip_seen;
    {
        double tnow = pcOsTime();

        if (skip_t0 == 0.0) skip_t0 = tnow;
        if (tnow - skip_t0 >= 5.0)
        {
            long sk = adxps2_vsync_skipped;

            if (sk != skip_seen) pcLog("adx: el servidor no fue despertado en %ld vblank(s) en los ultimos %.0f s (seguia ocupado con el pase anterior)", sk - skip_seen, tnow - skip_t0);
            skip_seen = sk;
            skip_t0 = tnow;
        }
    }

    for (i = 0; i < MAX_RNA; i++)
    {
        PcRna* r = &rnas[i];
        int n;

        if (!r->used || !r->plysw)
        {
            continue;
        }

        /* keep ~100 ms queued ahead of the audio device; the device paces playback */
        int queued = pcAudioQueuedSamples(r->voice);
        double now = pcOsTime();
        double qms = (r->sfreq > 0) ? 1000.0 * queued / r->sfreq : 0.0;

        if (r->d_t0 == 0.0) { r->d_t0 = now; r->d_minq_ms = 1e9; r->d_last = now; }
        if (now - r->d_last > r->d_gap_max_ms / 1000.0) r->d_gap_max_ms = (now - r->d_last) * 1000.0;
        r->d_last = now;
        r->d_calls++;
        if (qms < r->d_minq_ms) r->d_minq_ms = qms;

        n = (int)((double)r->sfreq * adx_queue_ms() / 1000.0) - queued;

        if (n > 0)
        {
            int got = consume(r, n);

            if (got < n) { r->d_short++; r->d_short_n += n - got; }
            r->d_got += got;
            if (got > 0 && !r->d_had) r->d_episodes++;
            r->d_had = got > 0;
        }

        if (now - r->d_t0 >= 5.0)
        {
            if (r->d_short > 0 || r->d_minq_ms < 20.0)
            {
                pcLog("adx: voz %d (%d Hz, %d canal(es)), ultimos %.0f s: entrego %.0f ms de audio en %d tandas, cola minima %.0f ms, sin muestras en %d de %d llamadas, hueco maximo entre llamadas %.0f ms",
                      r->voice, r->sfreq, r->nch, now - r->d_t0, (r->sfreq > 0) ? 1000.0 * r->d_got / r->sfreq : 0.0, r->d_episodes,
                      r->d_minq_ms, r->d_short, r->d_calls, r->d_gap_max_ms);
            }
            r->d_t0 = now; r->d_minq_ms = 1e9; r->d_short = 0; r->d_short_n = 0; r->d_calls = 0; r->d_gap_max_ms = 0.0; r->d_got = 0; r->d_episodes = 0;
        }
    }
}

void ADXRNA_SetNumChan(ADXRNA rna, Sint32 nch)
{
    ((PcRna*)rna)->nch = nch;
}

void ADXRNA_SetSfreq(ADXRNA rna, Sint32 sfreq)
{
    ((PcRna*)rna)->sfreq = sfreq;
}

void ADXRNA_SetOutVol(ADXRNA rna, Sint32 vol)
{
    ((PcRna*)rna)->vol = vol;
}

void ADXRNA_SetOutPan(ADXRNA rna, Sint32 chno, Sint32 pan)
{
    if ((chno >= 0) && (chno < 2))
    {
        ((PcRna*)rna)->pan[chno] = pan;
    }
}

void ADXRNA_SetBitPerSmpl(ADXRNA rna, Sint32 bps)
{
    ((PcRna*)rna)->bps = bps;
}

Sint32 ADXRNA_DiscardData(ADXRNA rna, Sint32 nsmpl)
{
    PcRna* r = (PcRna*)rna;
    int ch, done = nsmpl;

    for (ch = 0; ch < r->nch; ch++)
    {
        int left = nsmpl;

        while (left > 0)
        {
            SJCK ck;

            SJ_GetChunk(r->sj[ch], 1, left * 2, &ck);

            if (ck.len <= 0)
            {
                break;
            }

            SJ_PutChunk(r->sj[ch], 0, &ck);
            left -= ck.len / 2;
        }

        if (nsmpl - left < done)
        {
            done = nsmpl - left;
        }
    }

    return done;
}

void ADXRNA_SetTotalNumSmpl(ADXRNA rna, Sint32 nsmpl)
{
    (void)rna; (void)nsmpl;
}

Sint32 ADXRNA_SetStmHdInfo(ADXRNA rna, void* snddat)
{
    (void)rna; (void)snddat;
    return 0;
}

/* PC diagnostic helpers for adx_diag (adx_tlk.c): which mixer voice an RNA feeds and whether its output is switched on. */
int pcAdxRnaVoice(ADXRNA rna) { return ((PcRna*)rna)->voice; }
int pcAdxRnaPlaySw(ADXRNA rna) { return ((PcRna*)rna)->plysw; }
