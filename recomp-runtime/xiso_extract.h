/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Native on-the-fly Xbox XISO / Redump XDVDFS extractor (zero external tools). */
#ifndef RECOMP_XISO_EXTRACT_H
#define RECOMP_XISO_EXTRACT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*RecompXisoProgressFn)(
    size_t files_done,
    size_t files_total,
    uint64_t bytes_done,
    uint64_t bytes_total,
    const char *current_file,
    void *user_data);

typedef struct RecompXisoResult {
    bool ok;
    size_t files_extracted;
    uint64_t bytes_extracted;
    uint64_t partition_offset;
    char error[256];
} RecompXisoResult;

/* Returns true if iso_path contains a valid Xbox XDVDFS header (either raw XISO
 * at offset 0 or Redump/retail DVD image with the game partition at 0x18300000). */
bool recomp_xiso_probe(const char *iso_path, uint64_t *out_partition_offset);

/* Extracts all files from an Xbox XISO or Redump ISO directly into dest_dir.
 * Creates directories as needed and rejects path traversal entries. */
RecompXisoResult recomp_xiso_extract(
    const char *iso_path,
    const char *dest_dir,
    RecompXisoProgressFn progress_cb,
    void *user_data);

#ifdef __cplusplus
}
#endif

#endif /* RECOMP_XISO_EXTRACT_H */
