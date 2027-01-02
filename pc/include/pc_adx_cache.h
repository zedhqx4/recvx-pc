#ifndef PC_ADX_CACHE_H
#define PC_ADX_CACHE_H

#ifdef __cplusplus
extern "C" {
#endif

/* Bounded, compressed-sector prewarm for ADX AFS entries. */
void pcAdxCacheInit(int enabled);
void pcAdxCacheFinish(void);
void pcAdxCachePrewarmPartition(int partition_id);
void pcAdxCacheDropPartition(int partition_id);

/* True only when the complete ADX entry is ready in RAM. */
int pcAdxCacheIsReady(int partition_id, int file_id);

/* Independent read handle used only by the background worker.
 * It must not touch the active sceCdRead/CVFS handle. */
int pcCdReadSectorsBackground(unsigned int lsn, unsigned int sectors, void* buffer);

#ifdef __cplusplus
}
#endif

#endif
