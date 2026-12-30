/* Per-character storage is deliberately owned by the CLI. Keys are data,
 * never arbitrary path components. The engine itself writes no preferences. */
#include "cli.h"
#include "cli_state.h"
#include "config.h"
#include <stdio.h>
#include <string.h>

bool cli_legacy_startup(const wchar_t *current, const wchar_t *entry)
{
    const wchar_t *name = wcsrchr(current, L'\\');
    if (!name || *current != L'"' || _wcsicmp(name + 1, L"yagp_cli.exe\"")) return false;
    size_t prefix = (size_t)(name + 1 - current);
    return !_wcsnicmp(current, entry, prefix) && !_wcsicmp(entry + prefix, L"yagp.exe\"");
}

static bool state_path(uint64_t id, const char *key, wchar_t *path)
{
    if (!g_cli.persist || !*key || strlen(key) > 64) return false;
    for (const unsigned char *c = (const unsigned char *)key; *c; ++c) {
        if (!((*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') || (*c >= '0' && *c <= '9') || *c == '_' ||
              *c == '-'))
            return false;
    }
    wchar_t dir[MAX_PATH];
    if (!config_dir(dir, MAX_PATH)) return false;
    return _snwprintf_s(path, MAX_PATH, _TRUNCATE, L"%s\\state-%llu-%hs.txt", dir, id, key) > 0;
}

const char *cli_read_state(void *unused, uint64_t id, const char *key)
{
    (void)unused;
    static char data[4097];
    wchar_t path[MAX_PATH];
    if (!state_path(id, key, path)) return NULL;
    FILE *f = NULL;
    if (_wfopen_s(&f, path, L"rb")) return NULL;
    size_t n = fread(data, 1, sizeof(data), f);
    bool ok = !ferror(f) && n < sizeof(data);
    fclose(f);
    if (!ok) return NULL;
    data[n] = 0;
    return data;
}

int cli_write_state(void *unused, uint64_t id, const char *key, const char *value)
{
    (void)unused;
    wchar_t path[MAX_PATH], dir[MAX_PATH], tmp[MAX_PATH];
    if (!state_path(id, key, path)) return 0;
    if (!value) return DeleteFileW(path) || GetLastError() == ERROR_FILE_NOT_FOUND;
    if (!config_dir(dir, MAX_PATH)) return 0;
    if (!CreateDirectoryW(dir, NULL) && GetLastError() != ERROR_ALREADY_EXISTS) return 0;
    if (_snwprintf_s(tmp, MAX_PATH, _TRUNCATE, L"%s.tmp", path) < 0) return 0;
    FILE *f = NULL;
    if (_wfopen_s(&f, tmp, L"wb")) return 0;
    size_t n = strlen(value);
    bool ok = fwrite(value, 1, n, f) == n;
    if (fclose(f)) ok = false;
    if (ok && MoveFileExW(tmp, path, MOVEFILE_REPLACE_EXISTING)) return 1;
    DeleteFileW(tmp);
    return 0;
}
