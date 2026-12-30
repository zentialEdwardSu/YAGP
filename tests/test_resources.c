/* Deterministic renderer, input and cache failure paths, with no system-wide hook. */
#include "cursor_hook.h"
#include "dx11_renderer.h"
#include "frame_cache.h"
#include "gif_stream.h"

#include <stdio.h>
#include <stdlib.h>

#define CHECK(x)                                                                                                       \
    do {                                                                                                               \
        if (!(x)) {                                                                                                    \
            fprintf(stderr, "line %d: %s\n", __LINE__, #x);                                                            \
            exit(1);                                                                                                   \
        }                                                                                                              \
    } while (0)

static void surface(void)
{
    HWND window = CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP, L"STATIC", L"", WS_POPUP, 0, 0, 32, 32, NULL, NULL,
                                  GetModuleHandleW(NULL), NULL);
    CHECK(window);
    uint8_t pixels[32 * 32 * 4] = {0};
    RenderDevice *device = render_device_create();
    CHECK(device);
    RenderSurface *s = render_surface_create(device, window, 16, 16);
    CHECK(s && render_surface_present(s, pixels));
    render_test_fault(true, false);
    CHECK(!render_surface_resize(s, 32, 32));
    CHECK(!render_device_lost(device) && render_surface_present(s, pixels));
    render_test_fault(false, false);
    render_test_drop_buffer(s);
    CHECK(render_surface_resize(s, 16, 16) && render_surface_present(s, pixels));
    CHECK(render_surface_resize(s, 32, 32) && render_surface_present(s, pixels));

    render_test_fault(false, true);
    CHECK(!render_surface_resize(s, 16, 16));
    CHECK(render_device_lost(device) && !render_surface_present(s, pixels));
    CHECK(!render_surface_resize(s, 16, 16));
    render_surface_destroy(s);
    render_device_destroy(device);
    render_test_fault(false, false);
    device = render_device_create();
    CHECK(device);
    s = render_surface_create(device, window, 16, 16);
    CHECK(s && render_surface_present(s, pixels));
    render_surface_destroy(s);
    render_device_destroy(device);
    DestroyWindow(window);
}

static void watch_reset(void)
{
    HookWatch watch = {1, {10, 10, 20, 20}};
    HookEvent events[8];
    for (int shutdown = 0; shutdown < 2; ++shutdown) {
        cursor_hook_set_watch(&watch, 1);
        cursor_test_input(WM_LBUTTONDOWN, 15, 15);
        if (shutdown)
            cursor_hook_shutdown();
        else
            cursor_hook_set_watch(NULL, 0);
        cursor_test_input(WM_LBUTTONUP, 15, 15);
        cursor_hook_set_watch(&watch, 1);
        cursor_test_input(WM_MOUSEMOVE, 30, 30);
        cursor_test_input(WM_LBUTTONDOWN, 30, 30);
        cursor_test_input(WM_LBUTTONUP, 30, 30);
        CHECK(!cursor_hook_take(events, 8));
        cursor_test_input(WM_LBUTTONDOWN, 12, 12);
        cursor_test_input(WM_LBUTTONUP, 12, 12);
        CHECK(cursor_hook_take(events, 8) == 2);
        CHECK(events[0].kind == HOOK_DOWN && events[1].kind == HOOK_UP);
    }
    cursor_hook_shutdown();
}

static bool cancel_cache(void *user)
{
    int *remaining = user;
    return --*remaining == 0;
}

static void cache(void)
{
    const wchar_t *path = L"" YAGP_SOURCE_DIR "/example/legacy-demo/main.gif";
    GifStream g;
    CHECK(gif_stream_open(&g, path) == 0);
    int w = g.width, h = g.height;
    gif_stream_close(&g);
    FrameCache out;
    CHECK(frame_cache_get(path, NULL, false, 0, 0, w, h, NULL, &out, NULL));
    int frames = out.frame_count;
    CHECK(frames > 1);
    frame_cache_free(&out);
    /* Before opening, after decoding the first frame, just before publication. */
    int checkpoints[] = {1, 3, frames + 3};
    for (int i = 0; i < 3; ++i) {
        int remaining = checkpoints[i];
        FrameCacheCancel cancel = {cancel_cache, &remaining};
        CHECK(!frame_cache_get(path, NULL, false, 0, 0, w, h, NULL, &out, &cancel));
        CHECK(!remaining && !out.frames && !out.dirty && !out.frame_count);
        frame_cache_free(&out);
    }
}

int main(void)
{
    watch_reset();
    cache();
    surface();
    return 0;
}
