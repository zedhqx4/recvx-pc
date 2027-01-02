/* PC-side ADX prewarm cache.
 *
 * The worker reads immutable compressed sectors from an independent disc handle.
 * Playback sees them through a read-only CVFS device (ADXMEM), so ADXSTM keeps
 * its original sector-based read/seek/loop behavior and decoder state.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* These CRI declarations must see the game's 64-bit-long compatibility layer
 * from pc_prefix.h before SDL's fixed-width typedefs are introduced. */
#include "../../include/cri/mwlib/ee/lib/libadxe/adx_fini.h"
#include "../../include/cri/mwlib/ee/lib/libadxe/adx_fs.h"
#include "../../include/cri/mwlib/ee/lib/libadxe/cri_cvfs.h"

/* The cache implementation below is PC-side code and must use the host ABI. */
#undef long

#include <SDL3/SDL.h>

#include "pc_adx_cache.h"
#include "pc_jobs.h"
#include "pc_platform.h"
#include "sce_pc.h"

#define PC_ADX_SECTOR_SIZE          2048u
#define PC_ADX_CACHE_MAX_ENTRIES    2048
#define PC_ADX_CACHE_TOTAL_BYTES    (64u * 1024u * 1024u)
#define PC_ADX_CACHE_MAX_FILE_BYTES (8u * 1024u * 1024u)
#define PC_ADX_CACHE_MAX_QUEUE      96

enum
{
    PC_ADX_ENTRY_EMPTY = 0,
    PC_ADX_ENTRY_QUEUED,
    PC_ADX_ENTRY_LOADING,
    PC_ADX_ENTRY_READY,
    PC_ADX_ENTRY_SKIPPED,
    PC_ADX_ENTRY_RETIRED
};

typedef struct
{
    unsigned int generation;
    int state;
    int partition_id;
    int file_id;
    unsigned int lsn;
    unsigned int sectors;
    size_t bytes;
    unsigned int refs;
    unsigned char* data;
} PcAdxCacheEntry;

typedef struct
{
    int slot;
    unsigned int generation;
    unsigned int lsn;
    unsigned int sectors;
    size_t bytes;
} PcAdxCacheJob;

typedef struct
{
    const unsigned char* data;
    size_t bytes;
    unsigned int sectors;
    unsigned int position;
    CVE_FS_ST stat;
} PcAdxMemFile;

static PcAdxCacheEntry cache_entries[PC_ADX_CACHE_MAX_ENTRIES];
static SDL_Mutex* cache_mutex;
static size_t cache_reserved_bytes;
static int cache_initialized;
static int cache_enabled;
static unsigned int cache_prepared;
static unsigned int cache_not_adx;
static unsigned int cache_read_failed;
static unsigned int cache_alloc_failed;
static unsigned int cache_play_hits;
static unsigned int cache_play_misses;

static void cache_lock(void)
{
    SDL_LockMutex(cache_mutex);
}

static void cache_unlock(void)
{
    SDL_UnlockMutex(cache_mutex);
}

static unsigned int next_generation(unsigned int value)
{
    value++;
    return value ? value : 1u;
}

static void cache_reset_entry_locked(PcAdxCacheEntry* entry)
{
    unsigned int generation = next_generation(entry->generation);

    if (entry->data != NULL)
    {
        free(entry->data);
    }

    if (entry->bytes <= cache_reserved_bytes)
    {
        cache_reserved_bytes -= entry->bytes;
    }
    else
    {
        cache_reserved_bytes = 0;
    }

    memset(entry, 0, sizeof(*entry));
    entry->generation = generation;
    entry->state = PC_ADX_ENTRY_EMPTY;
}

static int cache_find_key_locked(int partition_id, int file_id)
{
    int i;

    for (i = 0; i < PC_ADX_CACHE_MAX_ENTRIES; i++)
    {
        PcAdxCacheEntry* entry = &cache_entries[i];

        if ((entry->state != PC_ADX_ENTRY_EMPTY) &&
            (entry->state != PC_ADX_ENTRY_RETIRED) &&
            (entry->partition_id == partition_id) &&
            (entry->file_id == file_id))
        {
            return i;
        }
    }

    return -1;
}

static int cache_acquire(int partition_id, int file_id,
                         const unsigned char** data, size_t* bytes)
{
    int i;
    int found = 0;

    if (!cache_enabled || cache_mutex == NULL || data == NULL || bytes == NULL)
    {
        return 0;
    }

    cache_lock();

    i = cache_find_key_locked(partition_id, file_id);
    if (i >= 0 && cache_entries[i].state == PC_ADX_ENTRY_READY)
    {
        cache_entries[i].refs++;
        *data = cache_entries[i].data;
        *bytes = cache_entries[i].bytes;
        found = 1;
    }

    cache_unlock();
    return found;
}

static void cache_release(const unsigned char* data)
{
    int i;

    if (data == NULL || cache_mutex == NULL)
    {
        return;
    }

    cache_lock();

    for (i = 0; i < PC_ADX_CACHE_MAX_ENTRIES; i++)
    {
        PcAdxCacheEntry* entry = &cache_entries[i];

        if (entry->data == data && entry->refs != 0)
        {
            entry->refs--;

            if (entry->refs == 0 && entry->state == PC_ADX_ENTRY_RETIRED)
            {
                cache_reset_entry_locked(entry);
            }

            break;
        }
    }

    cache_unlock();
}

static void cache_job_finish(PcAdxCacheJob* job, unsigned char* data,
                             int result, int read_failed, int alloc_failed)
{
    PcAdxCacheEntry* entry;
    int keep = 0;

    cache_lock();

    entry = &cache_entries[job->slot];

    if (entry->generation == job->generation &&
        entry->state == PC_ADX_ENTRY_LOADING)
    {
        if (result)
        {
            entry->data = data;
            entry->state = PC_ADX_ENTRY_READY;
            cache_prepared++;
            keep = 1;
        }
        else
        {
            if (entry->bytes <= cache_reserved_bytes)
            {
                cache_reserved_bytes -= entry->bytes;
            }
            else
            {
                cache_reserved_bytes = 0;
            }

            entry->bytes = 0;
            entry->state = PC_ADX_ENTRY_SKIPPED;

            if (read_failed)
            {
                cache_read_failed++;
            }
            else if (alloc_failed)
            {
                cache_alloc_failed++;
            }
            else
            {
                cache_not_adx++;
            }
        }
    }

    cache_unlock();

    if (!keep)
    {
        free(data);
    }
}

static void cache_worker_job(void* userdata)
{
    PcAdxCacheJob* job = (PcAdxCacheJob*)userdata;
    PcAdxCacheEntry* entry;
    unsigned char* data = NULL;
    int valid = 0;
    int is_adx = 0;
    int result = 0;
    int read_failed = 0;
    int alloc_failed = 0;

    cache_lock();

    entry = &cache_entries[job->slot];
    if (entry->generation == job->generation &&
        entry->state == PC_ADX_ENTRY_QUEUED)
    {
        entry->state = PC_ADX_ENTRY_LOADING;
        valid = 1;
    }

    cache_unlock();

    if (valid)
    {
        data = (unsigned char*)malloc(job->bytes);

        if (data == NULL)
        {
            alloc_failed = 1;
        }
        else if (!pcCdReadSectorsBackground(job->lsn, 1, data))
        {
            read_failed = 1;
        }
        else
        {
            /* CRI ADX streams start with the 0x8000 ADX header marker. */
            is_adx = (data[0] == 0x80 && data[1] == 0x00);

            if (is_adx)
            {
                if (job->sectors == 1)
                {
                    result = 1;
                }
                else if (pcCdReadSectorsBackground(job->lsn + 1,
                                                   job->sectors - 1,
                                                   data + PC_ADX_SECTOR_SIZE))
                {
                    result = 1;
                }
                else
                {
                    read_failed = 1;
                }
            }
        }
    }

    if (valid)
    {
        cache_job_finish(job, data, result, read_failed, alloc_failed);
    }
    else
    {
        free(data);
    }

    free(job);
}

static int cache_queue_file(int partition_id, int file_id,
                            unsigned int lsn, unsigned int sectors)
{
    PcAdxCacheJob* job;
    PcAdxCacheEntry* entry;
    size_t bytes;
    unsigned int generation;
    int slot = -1;
    int i;

    if (!cache_enabled || sectors == 0 ||
        sectors > (PC_ADX_CACHE_MAX_FILE_BYTES / PC_ADX_SECTOR_SIZE))
    {
        return 0;
    }

    bytes = (size_t)sectors * PC_ADX_SECTOR_SIZE;
    if (bytes == 0 || bytes > PC_ADX_CACHE_MAX_FILE_BYTES)
    {
        return 0;
    }

    job = (PcAdxCacheJob*)malloc(sizeof(*job));
    if (job == NULL)
    {
        return 0;
    }

    cache_lock();

    if (cache_find_key_locked(partition_id, file_id) >= 0 ||
        bytes > PC_ADX_CACHE_TOTAL_BYTES - cache_reserved_bytes)
    {
        cache_unlock();
        free(job);
        return 0;
    }

    for (i = 0; i < PC_ADX_CACHE_MAX_ENTRIES; i++)
    {
        if (cache_entries[i].state == PC_ADX_ENTRY_EMPTY)
        {
            slot = i;
            break;
        }
    }

    if (slot < 0)
    {
        cache_unlock();
        free(job);
        return 0;
    }

    entry = &cache_entries[slot];
    entry->generation = next_generation(entry->generation);
    generation = entry->generation;
    entry->state = PC_ADX_ENTRY_QUEUED;
    entry->partition_id = partition_id;
    entry->file_id = file_id;
    entry->lsn = lsn;
    entry->sectors = sectors;
    entry->bytes = bytes;
    entry->refs = 0;
    entry->data = NULL;
    cache_reserved_bytes += bytes;

    cache_unlock();

    job->slot = slot;
    job->generation = generation;
    job->lsn = lsn;
    job->sectors = sectors;
    job->bytes = bytes;

    if (!pcJobsSubmit(cache_worker_job, job))
    {
        cache_lock();

        entry = &cache_entries[slot];
        if (entry->generation == generation &&
            entry->state == PC_ADX_ENTRY_QUEUED)
        {
            cache_reset_entry_locked(entry);
        }

        cache_unlock();
        free(job);
        return 0;
    }

    return 1;
}

/* ---- read-only CVFS device for cached compressed ADX sectors ------------------------------- */

static int cache_parse_path(const Sint8* path, int* partition_id, int* file_id)
{
    int consumed = 0;

    if (path == NULL || partition_id == NULL || file_id == NULL ||
        sscanf((const char*)path, "%d/%d%n", partition_id, file_id, &consumed) != 2 ||
        path[consumed] != '\0')
    {
        return 0;
    }

    return (*partition_id >= 0 && *file_id >= 0);
}

static void* adx_mem_open(const Sint8* path, void* prm, CVE_FS_OP mode)
{
    PcAdxMemFile* file;
    const unsigned char* data;
    size_t bytes;
    int partition_id, file_id;

    (void)prm;

    if (mode != CVE_FS_OP_READ ||
        !cache_parse_path(path, &partition_id, &file_id) ||
        !cache_acquire(partition_id, file_id, &data, &bytes))
    {
        return NULL;
    }

    file = (PcAdxMemFile*)calloc(1, sizeof(*file));
    if (file == NULL)
    {
        cache_release(data);
        return NULL;
    }

    file->data = data;
    file->bytes = bytes;
    file->sectors = (unsigned int)(bytes / PC_ADX_SECTOR_SIZE);
    file->stat = CVE_FS_ST_IDLE;

    return file;
}

static void adx_mem_close(void* obj)
{
    PcAdxMemFile* file = (PcAdxMemFile*)obj;

    if (file != NULL)
    {
        cache_release(file->data);
        free(file);
    }
}

static Sint32 adx_mem_seek(void* obj, Sint32 offset, CVE_FS_SK mode)
{
    PcAdxMemFile* file = (PcAdxMemFile*)obj;
    int64_t target;

    if (file == NULL)
    {
        return 0;
    }

    if (mode == CVE_FS_SK_SET)
    {
        target = offset;
    }
    else if (mode == CVE_FS_SK_CUR)
    {
        target = (int64_t)file->position + offset;
    }
    else if (mode == CVE_FS_SK_END)
    {
        target = (int64_t)file->sectors + offset;
    }
    else
    {
        return (Sint32)file->position;
    }

    if (target < 0)
    {
        target = 0;
    }
    if (target > file->sectors)
    {
        target = file->sectors;
    }

    file->position = (unsigned int)target;
    return (Sint32)file->position;
}

static Sint32 adx_mem_tell(void* obj)
{
    PcAdxMemFile* file = (PcAdxMemFile*)obj;
    return file != NULL ? (Sint32)file->position : 0;
}

static Sint32 adx_mem_req_rd(void* obj, Sint32 sectors, Sint8* buffer)
{
    PcAdxMemFile* file = (PcAdxMemFile*)obj;
    unsigned int available;
    unsigned int count;

    if (file == NULL || buffer == NULL || sectors < 0)
    {
        return 0;
    }

    if (sectors == 0)
    {
        file->stat = CVE_FS_ST_COMPLETE;
        return 0;
    }

    if (file->stat == CVE_FS_ST_TRANS)
    {
        return 0;
    }

    available = file->sectors - file->position;
    count = (unsigned int)sectors;
    if (count > available)
    {
        count = available;
    }

    if (count != 0)
    {
        size_t offset = (size_t)file->position * PC_ADX_SECTOR_SIZE;
        size_t bytes = (size_t)count * PC_ADX_SECTOR_SIZE;

        memcpy(buffer, file->data + offset, bytes);
        file->position += count;
    }

    file->stat = CVE_FS_ST_COMPLETE;
    return (Sint32)count;
}

static void adx_mem_stop_tr(void* obj)
{
    PcAdxMemFile* file = (PcAdxMemFile*)obj;

    if (file != NULL)
    {
        file->stat = CVE_FS_ST_IDLE;
    }
}

static CVE_FS_ST adx_mem_get_stat(void* obj)
{
    PcAdxMemFile* file = (PcAdxMemFile*)obj;
    return file != NULL ? file->stat : CVE_FS_ST_ERR;
}

static Sint32 adx_mem_get_sct_len(void* obj)
{
    (void)obj;
    return PC_ADX_SECTOR_SIZE;
}

static Sint32 adx_mem_get_num_tr(void* obj)
{
    PcAdxMemFile* file = (PcAdxMemFile*)obj;
    return file != NULL ? (Sint32)(file->position * PC_ADX_SECTOR_SIZE) : 0;
}

static Sint32 adx_mem_get_size(const Sint8* path)
{
    int partition_id, file_id;
    int i;
    Sint32 result = 0;

    if (!cache_parse_path(path, &partition_id, &file_id) || !cache_enabled)
    {
        return 0;
    }

    cache_lock();

    i = cache_find_key_locked(partition_id, file_id);
    if (i >= 0 && cache_entries[i].state == PC_ADX_ENTRY_READY)
    {
        result = (Sint32)cache_entries[i].bytes;
    }

    cache_unlock();
    return result;
}

static Sint32 adx_mem_get_file_size_ex(const Sint8* path, Sint32 unused)
{
    (void)unused;
    return adx_mem_get_size(path);
}

static Sint32 adx_mem_is_exist_file(const Sint8* path)
{
    return adx_mem_get_size(path) > 0;
}

static void adx_mem_exec_server(void)
{
}

static void adx_mem_entry_err_func(void* function, void* obj)
{
    (void)function;
    (void)obj;
}

static CVS_FS_IF adx_mem_vtbl =
{
    .ExecServer = adx_mem_exec_server,
    .EntryErrFunc = adx_mem_entry_err_func,
    .GetFileSize = adx_mem_get_size,
    .Open = adx_mem_open,
    .Close = adx_mem_close,
    .Seek = adx_mem_seek,
    .Tell = adx_mem_tell,
    .ReqRd = adx_mem_req_rd,
    .StopTr = adx_mem_stop_tr,
    .GetStat = adx_mem_get_stat,
    .GetSctLen = adx_mem_get_sct_len,
    .GetNumTr = adx_mem_get_num_tr,
    .IsExistFile = adx_mem_is_exist_file,
    .GetFileSizeEx = adx_mem_get_file_size_ex
};

static CVFS_IF adx_mem_get_interface(void)
{
    return &adx_mem_vtbl;
}

/* ---- public API ----------------------------------------------------------------------------- */

void pcAdxCacheInit(int enabled)
{
    Sint8 device_name[] = "ADXMEM";

    if (cache_initialized)
    {
        return;
    }

    cache_initialized = 1;

    if (!enabled || !pcJobsEnabled())
    {
        return;
    }

    cache_mutex = SDL_CreateMutex();
    if (cache_mutex == NULL)
    {
        pcLog("adx_cache: could not create mutex (%s); using normal ADX reads", SDL_GetError());
        return;
    }

    cache_enabled = 1;
    cvFsAddDev(device_name, adx_mem_get_interface, NULL);

    pcLog("adx_cache: compressed ADX prewarm enabled (64 MiB total, 8 MiB per entry)");
}

void pcAdxCachePrewarmPartition(int partition_id)
{
    ADXF_PTINFO* info;
    Sint8 container[ADXF_FNAME_MAX + 1];
    Sint8 current_name[ADXF_FNAME_MAX + 1];
    void* container_dir = NULL;
    void* current_dir = NULL;
    Sint32 first_offset = 0;
    Sint32 first_sectors = 0;
    sceCdlFILE container_file;
    unsigned int container_sectors;
    int file_id;
    int queued = 0;
    int visited = 0;

    if (!cache_enabled || !pcJobsEnabled() ||
        partition_id < 0 || partition_id >= ADXF_PART_MAX)
    {
        return;
    }

    info = adxf_ptinfo[partition_id];
    if (info == NULL || info->nfile <= 0)
    {
        return;
    }

    memset(container, 0, sizeof(container));
    if (ADXF_GetFnameRangeEx(partition_id, 0, (Char8*)container,
                             &container_dir, &first_offset, &first_sectors) < 0 ||
        container[0] == '\0' || container_dir != NULL)
    {
        return;
    }

    memset(&container_file, 0, sizeof(container_file));
    if (!sceCdSearchFile(&container_file, (const char*)container))
    {
        return;
    }

    container_sectors = (container_file.size + PC_ADX_SECTOR_SIZE - 1) /
                        PC_ADX_SECTOR_SIZE;

    for (file_id = 0;
         file_id < info->nfile && queued < PC_ADX_CACHE_MAX_QUEUE;
         file_id++)
    {
        Sint32 offset = 0;
        Sint32 sectors = 0;
        unsigned int lsn;

        memset(current_name, 0, sizeof(current_name));
        current_dir = NULL;

        if (ADXF_GetFnameRangeEx(partition_id, file_id, (Char8*)current_name,
                                 &current_dir, &offset, &sectors) < 0)
        {
            continue;
        }

        visited++;

        if (current_dir != NULL || strcmp((const char*)container,
                                           (const char*)current_name) != 0 ||
            offset < 0 || sectors <= 0)
        {
            continue;
        }

        if ((unsigned int)offset > container_sectors ||
            (unsigned int)sectors > container_sectors - (unsigned int)offset)
        {
            continue;
        }

        if ((unsigned int)sectors >
            (PC_ADX_CACHE_MAX_FILE_BYTES / PC_ADX_SECTOR_SIZE))
        {
            continue;
        }

        lsn = container_file.lsn + (unsigned int)offset;
        if (cache_queue_file(partition_id, file_id, lsn, (unsigned int)sectors))
        {
            queued++;
        }
    }

    {
        size_t reserved;

        cache_lock();
        reserved = cache_reserved_bytes;
        cache_unlock();

        pcLog("adx_cache: partition %d queued %d compressed-file candidates (checked %d, RAM budget %zu MiB reserved)",
              partition_id, queued, visited, reserved / (1024u * 1024u));
    }
}

int pcAdxCacheIsReady(int partition_id, int file_id)
{
    int i;
    int ready = 0;

    if (!cache_enabled || cache_mutex == NULL)
    {
        return 0;
    }

    cache_lock();

    i = cache_find_key_locked(partition_id, file_id);
    if (i >= 0 && cache_entries[i].state == PC_ADX_ENTRY_READY)
    {
        ready = 1;
        cache_play_hits++;
    }
    else
    {
        cache_play_misses++;
    }

    cache_unlock();

    if (pcLogDebug())
    {
        pcLog("adx_cache: %s partition=%d file=%d",
              ready ? "hit" : "miss", partition_id, file_id);
    }

    return ready;
}

void pcAdxCacheDropPartition(int partition_id)
{
    int i;
    int dropped = 0;

    if (!cache_enabled || cache_mutex == NULL)
    {
        return;
    }

    cache_lock();

    for (i = 0; i < PC_ADX_CACHE_MAX_ENTRIES; i++)
    {
        PcAdxCacheEntry* entry = &cache_entries[i];

        if (entry->state == PC_ADX_ENTRY_EMPTY ||
            entry->partition_id != partition_id)
        {
            continue;
        }

        dropped++;

        if ((entry->state == PC_ADX_ENTRY_READY ||
             entry->state == PC_ADX_ENTRY_RETIRED) &&
            entry->refs != 0)
        {
            /* An active ADX stream still owns the old data. Keep its lease
             * tracked even when this partition is dropped more than once. */
            entry->state = PC_ADX_ENTRY_RETIRED;
        }
        else
        {
            /* Also invalidates queued/running jobs by advancing generation. */
            cache_reset_entry_locked(entry);
        }
    }

    cache_unlock();

    if (dropped != 0 && pcLogDebug())
    {
        pcLog("adx_cache: retired %d entries from partition %d", dropped, partition_id);
    }
}

void pcAdxCacheFinish(void)
{
    int i;
    int pinned = 0;

    if (!cache_initialized)
    {
        return;
    }

    if (cache_enabled)
    {
        /* Stop new cache hits and let every queued/active worker job publish or discard. */
        pcJobsWaitIdle();

        cache_lock();

        for (i = 0; i < PC_ADX_CACHE_MAX_ENTRIES; i++)
        {
            PcAdxCacheEntry* entry = &cache_entries[i];

            if (entry->refs != 0)
            {
                /* A surviving ADXSTM handle still points into this allocation.
                 * Retire it and let its eventual CVFS Close release the final lease. */
                pcLog("adx_cache: retaining entry %d for %u open playback reference(s)",
                      i, entry->refs);
                entry->state = PC_ADX_ENTRY_RETIRED;
                pinned = 1;
            }
            else
            {
                cache_reset_entry_locked(entry);
            }
        }

        pcLog("adx_cache: prepared=%u non_adx=%u read_errors=%u alloc_errors=%u playback_hits=%u playback_misses=%u",
              cache_prepared, cache_not_adx, cache_read_failed, cache_alloc_failed,
              cache_play_hits, cache_play_misses);

        cache_enabled = 0;
        cache_unlock();

        /* Keep the small mutex alive while a retired CVFS handle may still call Close.
         * It will free its buffer through cache_release; the process owns the mutex thereafter. */
        if (!pinned)
        {
            SDL_DestroyMutex(cache_mutex);
            cache_mutex = NULL;
        }
    }
}
