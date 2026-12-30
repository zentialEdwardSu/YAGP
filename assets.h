#pragma once
#include "include/yagp.h"
#include <stdbool.h>

/* File data can be prepared on a worker, then shared by the owner and
 * cache jobs. All bytes remain immutable until the last reference goes. */
typedef struct YagpFile {
    volatile long refs;
    uint64_t modified; /* FILETIME from the same handle that supplied the bytes. */
    wchar_t *origin; /* Full path only for the explicit file adapter. */
    wchar_t *name;
    unsigned char *bytes;
    size_t size;
} Asset;

#define SCRIPT_MAX_BYTES (1024 * 1024)
#define MAX_CLIP_ASSETS 256
YagpResult asset_read_script(const wchar_t *path, YagpAsset *out);
Asset *asset_copy(const YagpAsset *source, const wchar_t *fallback);
Asset *asset_retain(Asset *asset);
void asset_release(Asset *asset);
bool valid_image(const YagpAsset *image);
bool valid_script(const YagpAsset *script);
bool valid_character(const YagpCharacterData *character);
