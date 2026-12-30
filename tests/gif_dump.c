/* Decoder regression & benchmark helper for gif_stream and frame_cache.
 *
 * Plain mode: gif_dump [--size W H] <in.gif> <out.bin> [#RRGGBB tolerance]
 *   Decodes two full loops into raw premultiplied BGRA frames.
 *   Output: int32 width, height, frame_count, then per frame int32 delay_ms + w*h*4 bytes.
 *
 * Cache mode: gif_dump --cache <in.gif> <out.bin> <cache dir> [#RRGGBB tolerance]
 *   Output: int32 width, height, frame_count, from_disk, then uint16 dirty[n][4],
 *   then uint16 opaque[4], then uint32 {offset, delay_ms, flags}[n].
 *
 * Seek mode: gif_dump --seek <in.gif> <out.bin> <cache dir>
 *   Verifies keyframe seeking and snapshot save/restore for every frame.
 *
 * Still-check mode: gif_dump --still-check <in.png|jpg> <out.bin> [W H] [#RRGGBB tol]
 *   Opens a still image via gif_stream_open, verifies the file handle is no longer
 *   locked (by opening the file for exclusive write), decodes one frame, restarts,
 *   and dumps {int32 w, h, is_still, unlocked} + w*h*4 BGRA bytes.
 *
 * Bench mode: gif_dump --bench <in.gif> <iters>
 *   Decodes the GIF <iters> times and builds a frame cache (no disk write),
 *   printing elapsed milliseconds for both. */
#include "frame_cache.h"
#include "gif_stream.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static double now_ms(void)
{
    LARGE_INTEGER t, f;
    QueryPerformanceCounter(&t);
    QueryPerformanceFrequency(&f);
    return (double)t.QuadPart * 1000.0 / (double)f.QuadPart;
}

static int dump_cache(int argc, wchar_t **argv)
{
    if (argc != 5 && argc != 7) return 2;
    GifStream g;
    if (gif_stream_open(&g, argv[2]) != 0) return 3;
    int w = g.width, h = g.height;
    gif_stream_close(&g);
    uint32_t rgb = 0;
    int tol = 0, key = argc == 7;
    if (key) {
        if (gif_parse_hex_color(argv[5], &rgb) != 0) return 6;
        tol = _wtoi(argv[6]);
    }
    FrameCache c;
    if (!frame_cache_get(argv[2], NULL, key != 0, rgb, tol, w, h, argv[4], &c, NULL)) return 5;
    FILE *out = _wfopen(argv[3], L"wb");
    if (!out) {
        frame_cache_free(&c);
        return 4;
    }
    int header[4] = {c.width, c.height, c.frame_count, c.from_disk ? 1 : 0};
    fwrite(header, sizeof(int), 4, out);
    fwrite(c.dirty, sizeof(*c.dirty), (size_t)c.frame_count, out);
    fwrite(c.opaque, sizeof(c.opaque), 1, out);
    fwrite(c.frames, sizeof(*c.frames), (size_t)c.frame_count, out);
    fclose(out);
    frame_cache_free(&c);
    return 0;
}

static void put_frame(FILE *out, const GifStream *g)
{
    fwrite(&g->delay_ms, sizeof(int), 1, out);
    fwrite(g->bgra, 4, (size_t)g->out_w * (size_t)g->out_h, out);
}

static int dump_seek(int argc, wchar_t **argv)
{
    if (argc != 5) return 2;
    GifStream g;
    if (gif_stream_open(&g, argv[2]) != 0) return 3;
    FrameCache c;
    if (!frame_cache_get(argv[2], NULL, false, 0, 0, g.width, g.height, argv[4], &c, NULL)) {
        gif_stream_close(&g);
        return 5;
    }
    FILE *out = _wfopen(argv[3], L"wb");
    if (!out) {
        frame_cache_free(&c);
        gif_stream_close(&g);
        return 4;
    }
    int n = c.frame_count, header[3] = {g.out_w, g.out_h, 2 * n};
    fwrite(header, sizeof(int), 3, out);
    int rc = 0;
    for (int i = 0; i < n && !rc; ++i) {
        int k = i;
        while (!(c.frames[k].flags & FRAME_KEYFRAME))
            --k;
        if (gif_stream_seek(&g, c.frames[k].offset) != 0) rc = 8;
        for (int j = k; j <= i && !rc; ++j) {
            if (gif_stream_next(&g) != 1) rc = 9;
        }
        if (!rc) put_frame(out, &g);
    }
    for (int i = 0; i < n && !rc; ++i) {
        GifSnapshot snap;
        memset(&snap, 0, sizeof(snap));
        if (gif_stream_restart(&g) != 0) rc = 10;
        for (int j = 0; j < i && !rc; ++j) {
            if (gif_stream_next(&g) != 1) rc = 9;
        }
        if (!rc && i > 0) {
            if (gif_stream_snapshot_save(&g, &snap) != 0) rc = 11;
            while (!rc && gif_stream_next(&g) == 1) {
            }
            if (!rc && gif_stream_snapshot_restore(&g, &snap) != 0) rc = 12;
        }
        if (!rc && gif_stream_next(&g) != 1) rc = 9;
        if (!rc) put_frame(out, &g);
        gif_stream_snapshot_free(&snap);
    }
    fclose(out);
    frame_cache_free(&c);
    gif_stream_close(&g);
    return rc;
}

static int dump_still_check(int argc, wchar_t **argv)
{
    if (argc < 4) return 2;
    GifStream g;
    if (gif_stream_open(&g, argv[2]) != 0) return 3;
    /* Verify the source file is not locked while GifStream stays open. */
    HANDLE exclusive = CreateFileW(argv[2], GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
    int unlocked = exclusive != INVALID_HANDLE_VALUE ? 1 : 0;
    if (exclusive != INVALID_HANDLE_VALUE) CloseHandle(exclusive);

    int out_w = g.width, out_h = g.height;
    int argi = 4;
    if (argi + 1 < argc && argv[argi][0] != L'#') {
        out_w = _wtoi(argv[argi]);
        out_h = _wtoi(argv[argi + 1]);
        argi += 2;
    }
    if (argi + 1 < argc) {
        uint32_t rgb = 0;
        if (gif_parse_hex_color(argv[argi], &rgb) != 0) {
            gif_stream_close(&g);
            return 6;
        }
        gif_stream_set_color_key(&g, 1, rgb, _wtoi(argv[argi + 1]));
    }
    if (gif_stream_set_output_size(&g, out_w, out_h) != 0) {
        gif_stream_close(&g);
        return 7;
    }
    int r1 = gif_stream_next(&g);
    int r2 = gif_stream_next(&g);
    int r3 = gif_stream_restart(&g);
    int r4 = gif_stream_next(&g);
    if (r1 != 1 || r2 != 0 || r3 != 0 || r4 != 1) {
        gif_stream_close(&g);
        return 8;
    }
    FILE *out = _wfopen(argv[3], L"wb");
    if (!out) {
        gif_stream_close(&g);
        return 4;
    }
    int header[4] = {g.out_w, g.out_h, g.is_still ? 1 : 0, unlocked};
    fwrite(header, sizeof(int), 4, out);
    fwrite(g.bgra, 4, (size_t)g.out_w * (size_t)g.out_h, out);
    fclose(out);
    gif_stream_close(&g);
    return 0;
}

static int run_bench(int argc, wchar_t **argv)
{
    if (argc != 4) return 2;
    int iters = _wtoi(argv[3]);
    if (iters < 1) iters = 1;
    GifStream g;
    if (gif_stream_open(&g, argv[2]) != 0) return 3;
    int w = g.width, h = g.height, frames = 0;
    double t0 = now_ms();
    for (int i = 0; i < iters; ++i) {
        if (i > 0 && gif_stream_restart(&g) != 0) return 5;
        int n = 0;
        while (gif_stream_next(&g) == 1)
            ++n;
        frames = n;
    }
    double decode_ms = now_ms() - t0;
    gif_stream_close(&g);

    double t1 = now_ms();
    for (int i = 0; i < iters; ++i) {
        FrameCache c;
        if (!frame_cache_get(argv[2], NULL, false, 0, 0, w, h, L"", &c, NULL)) return 6;
        frame_cache_free(&c);
    }
    double cache_ms = now_ms() - t1;
    printf("gif_bench %dx%d %d frames x%d: decode=%.2f ms, frame_cache=%.2f ms\n", w, h, frames, iters, decode_ms,
           cache_ms);
    return 0;
}

int wmain(int argc, wchar_t **argv)
{
    if (argc >= 2 && wcscmp(argv[1], L"--cache") == 0) return dump_cache(argc, argv);
    if (argc >= 2 && wcscmp(argv[1], L"--seek") == 0) return dump_seek(argc, argv);
    if (argc >= 2 && wcscmp(argv[1], L"--still-check") == 0) return dump_still_check(argc, argv);
    if (argc >= 2 && wcscmp(argv[1], L"--bench") == 0) return run_bench(argc, argv);

    int out_w = 0, out_h = 0;
    if (argc >= 4 && wcscmp(argv[1], L"--size") == 0) {
        out_w = _wtoi(argv[2]);
        out_h = _wtoi(argv[3]);
        argv += 3;
        argc -= 3;
    }
    if (argc != 3 && argc != 5) return 2;
    GifStream g;
    if (gif_stream_open(&g, argv[1]) != 0) return 3;
    if (out_w > 0 && gif_stream_set_output_size(&g, out_w, out_h) != 0) {
        gif_stream_close(&g);
        return 7;
    }
    if (argc == 5) {
        uint32_t rgb;
        if (gif_parse_hex_color(argv[3], &rgb) != 0) {
            gif_stream_close(&g);
            return 6;
        }
        gif_stream_set_color_key(&g, 1, rgb, _wtoi(argv[4]));
    }
    FILE *out = _wfopen(argv[2], L"wb");
    if (!out) {
        gif_stream_close(&g);
        return 4;
    }
    int header[3] = {g.out_w, g.out_h, 0};
    fwrite(header, sizeof(int), 3, out);
    int frames = 0, status = 0;
    for (int loop = 0; loop < 2; ++loop) {
        while ((status = gif_stream_next(&g)) == 1) {
            fwrite(&g.delay_ms, sizeof(int), 1, out);
            fwrite(g.bgra, 4, (size_t)g.out_w * (size_t)g.out_h, out);
            ++frames;
        }
        if (status < 0) break;
        if (loop == 0 && gif_stream_restart(&g) != 0) {
            status = -1;
            break;
        }
    }
    header[2] = frames;
    fseek(out, 0, SEEK_SET);
    fwrite(header, sizeof(int), 3, out);
    fclose(out);
    gif_stream_close(&g);
    return status < 0 ? 5 : 0;
}
