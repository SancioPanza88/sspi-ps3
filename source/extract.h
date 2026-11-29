/* Estrazione archivi ZIP, RAR (anche multiparte e con password) e 7z */
#ifndef SSPI_EXTRACT_H
#define SSPI_EXTRACT_H

#include <stdint.h>
#include <stddef.h>

enum { ARC_NONE = 0, ARC_ZIP, ARC_RAR, ARC_7Z };

typedef void (*extract_progress_cb)(uint64_t done, uint64_t total, const char *current, void *ctx);

int archive_type(const char *name);
/* Per i RAR multiparte: 1 se il file è una parte successiva alla prima (part2.rar, .r00...) */
int archive_is_secondary_volume(const char *name);
int extract_archive(const char *archive, const char *dest_dir, const char *password,
                    volatile int *cancel, extract_progress_cb cb, void *ctx, char *err, size_t err_size);

#endif
