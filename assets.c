#include <windows.h>
#include "assets.h"
#include "clip_path.h"
#include "gif_stream.h"
#include "presets.h"
#include <stdlib.h>
#include <string.h>

static Asset *allocate_asset(const wchar_t *name, size_t size)
{
    size_t len = (wcslen(name) + 1) * sizeof(wchar_t);
    Asset *a = malloc(sizeof(*a) + len + size);
    if (!a) return NULL;
    a->refs = 1;
    a->modified = 0;
    a->origin = NULL;
    a->name = (wchar_t *)(a + 1);
    memcpy(a->name, name, len);
    a->bytes = (unsigned char *)a->name + len;
    a->size = size;
    return a;
}

Asset *asset_copy(const YagpAsset *source, const wchar_t *fallback)
{
    if (source->file && source->data == source->file->bytes && source->size == source->file->size && source->name &&
        !wcscmp(source->name, source->file->name))
        return asset_retain(source->file);
    const wchar_t *name = source->name && *source->name ? source->name : fallback;
    if (!name) return NULL;
    Asset *a = allocate_asset(name, source->size);
    if (a && source->size) memcpy(a->bytes, source->data, source->size);
    return a;
}

Asset *asset_retain(Asset *a)
{
    if (a) InterlockedIncrement(&a->refs);
    return a;
}

void asset_release(Asset *a)
{
    if (a && !InterlockedDecrement(&a->refs)) {
        free(a->origin);
        free(a);
    }
}

static YagpResult read_asset(const wchar_t *path, YagpAsset *out, long long limit)
{
    if (!out) return YAGP_INVALID;
    memset(out, 0, sizeof(*out));
    if (!path || !*path) return YAGP_INVALID;
    wchar_t full[MAX_PATH * 4];
    DWORD len = GetFullPathNameW(path, ARRAYSIZE(full), full, NULL);
    if (!len || len >= ARRAYSIZE(full)) return YAGP_INVALID;
    HANDLE f = CreateFileW(full, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                           FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    if (f == INVALID_HANDLE_VALUE) {
        DWORD error = GetLastError();
        return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND ? YAGP_NOT_FOUND : YAGP_FAILED;
    }
    LARGE_INTEGER size;
    Asset *a = NULL;
    if (GetFileSizeEx(f, &size) && size.QuadPart >= 0 && size.QuadPart <= limit)
        a = allocate_asset(file_part(full), (size_t)size.QuadPart);
    DWORD got;
    if (a) {
        a->origin = _wcsdup(full);
        FILETIME ft;
        if (GetFileTime(f, NULL, NULL, &ft)) a->modified = ((uint64_t)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
    }
    bool ok = a && a->origin && ReadFile(f, a->bytes, (DWORD)a->size, &got, NULL) && got == a->size;
    CloseHandle(f);
    if (!ok) {
        asset_release(a);
        return YAGP_FAILED;
    }
    out->data = a->bytes;
    out->size = a->size;
    out->name = a->name;
    out->file = a;
    return YAGP_OK;
}

YagpResult yagp_read_file(const wchar_t *path, YagpAsset *out)
{
    return read_asset(path, out, GIF_STREAM_MAX_BYTES);
}

YagpResult asset_read_script(const wchar_t *path, YagpAsset *out)
{
    return read_asset(path, out, SCRIPT_MAX_BYTES);
}

void yagp_free_asset(YagpAsset *asset)
{
    if (!asset) return;
    asset_release(asset->file);
    memset(asset, 0, sizeof(*asset));
}

static bool valid_label(const wchar_t *name)
{
    return !name || (wcslen(name) < MAX_PATH && !wcspbrk(name, L"\\/:"));
}

bool valid_image(const YagpAsset *image)
{
    return image && image->data && image->size && image->size <= GIF_STREAM_MAX_BYTES && valid_label(image->name);
}

bool valid_script(const YagpAsset *script)
{
    if (!script) return true;
    if (!script->data) return !script->size && (!script->name || !*script->name || find_builtin(script->name));
    return script->size <= SCRIPT_MAX_BYTES && valid_label(script->name);
}

bool valid_character(const YagpCharacterData *c)
{
    if (!c || !valid_image(&c->image) || !valid_script(&c->script) || c->clip_count > MAX_CLIP_ASSETS ||
        (c->clip_count && !c->clips))
        return false;
    for (size_t i = 0; i < c->clip_count; ++i) {
        const YagpAsset *clip = &c->clips[i];
        if (!clip->name || !clip->data || !clip->size || clip->size > GIF_STREAM_MAX_BYTES ||
            !clip_valid_name(clip->name))
            return false;
        for (size_t j = 0; j < i; ++j)
            if (clip_name_equal(c->clips[j].name, clip->name)) return false;
    }
    return true;
}
