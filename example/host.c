/* A finite, manually driven host with no tray, config file or helper process. */
#include "yagp.h"
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>

static void report(void *user, const wchar_t *title, const wchar_t *message)
{
    (void)user;
    fwprintf(stderr, L"%ls - %ls\n", title, message);
}

static YagpResult drive(Yagp *engine, DWORD duration)
{
    HANDLE wake = yagp_wake_handle(engine);
    ULONGLONG end = GetTickCount64() + duration;
    for (;;) {
        MSG msg;
        for (int i = 0; i < 64 && PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE); ++i) {
            if (msg.message == WM_QUIT) return YAGP_OK;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        YagpResult result = yagp_update(engine);
        if (result != YAGP_OK) return result;
        ULONGLONG now = GetTickCount64();
        if (now >= end) break;
        DWORD wait = yagp_next_timeout(engine);
        if (wait > end - now) wait = (DWORD)(end - now);
        if (MsgWaitForMultipleObjectsEx(1, &wake, wait, QS_ALLINPUT, MWMO_INPUTAVAILABLE) == WAIT_FAILED)
            return YAGP_FAILED;
    }
    YagpCharacter pets[256];
    size_t count;
    if (yagp_list(engine, pets, 256, &count) != YAGP_OK || !count) return YAGP_FAILED;
    for (size_t i = 0; i < count; ++i)
        if (pets[i].script_failed) return YAGP_FAILED;
    return YAGP_OK;
}

int wmain(int argc, wchar_t **argv)
{
    if (argc < 2 || argc > 3) {
        fwprintf(stderr, L"Usage: yagp_host file.compose [duration_ms]\n");
        return 2;
    }
    DWORD duration = argc == 3 ? wcstoul(argv[2], NULL, 10) : 30000;
    wchar_t path[4096];
    DWORD n = GetFullPathNameW(argv[1], ARRAYSIZE(path), path, NULL);
    if (!n || n >= ARRAYSIZE(path)) return 2;

    if (yagp_abi_version() != YAGP_ABI_VERSION) return 1;
    YagpOptions options = {0};
    options.notify = report;
    Yagp *engine;
    if (yagp_create(&options, &engine) != YAGP_OK) return 1;
    YagpResult r = yagp_set_state(engine, "build.status", "running");
    if (r == YAGP_OK) r = yagp_load_compose_file(engine, path);
    if (r == YAGP_OK) r = yagp_set_state(engine, "build.status", "finished");
    if (r == YAGP_OK) r = yagp_emit(engine, "build.finished", "ok");
    if (r == YAGP_OK) r = drive(engine, duration);
    if (yagp_destroy(engine) != YAGP_OK) return 1;
    return r == YAGP_OK ? 0 : 1;
}
