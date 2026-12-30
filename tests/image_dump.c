/* Static image regression & benchmark helper for still_image.c.
 *
 * Usage:
 *   image_dump [--size W H] [--dump out.bin] [--bench N] <path> [RRGGBB tol]
 *
 * Prints "w h out_w out_h op_l op_t op_r op_b" on stdout. When --dump is given,
 * writes the raw premultiplied BGRA canvas (out_w * out_h * 4 bytes) to out.bin. */
#include "still_image.h"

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

static uint8_t *read_file(const wchar_t *path, size_t *size)
{
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return NULL;
    LARGE_INTEGER n;
    if (!GetFileSizeEx(f, &n) || n.QuadPart <= 0 || n.QuadPart > 64 * 1024 * 1024) {
        CloseHandle(f);
        return NULL;
    }
    uint8_t *data = (uint8_t *)malloc((size_t)n.QuadPart);
    DWORD got = 0;
    if (!data || !ReadFile(f, data, (DWORD)n.QuadPart, &got, NULL) || got != (DWORD)n.QuadPart) {
        free(data);
        CloseHandle(f);
        return NULL;
    }
    CloseHandle(f);
    *size = got;
    return data;
}

int wmain(int argc, wchar_t **argv)
{
    int req_w = 0, req_h = 0, bench = 0;
    const wchar_t *dump_path = NULL;
    int i = 1;
    while (i < argc) {
        if (wcscmp(argv[i], L"--size") == 0 && i + 2 < argc) {
            req_w = _wtoi(argv[i + 1]);
            req_h = _wtoi(argv[i + 2]);
            i += 3;
        } else if (wcscmp(argv[i], L"--dump") == 0 && i + 1 < argc) {
            dump_path = argv[i + 1];
            i += 2;
        } else if (wcscmp(argv[i], L"--bench") == 0 && i + 1 < argc) {
            bench = _wtoi(argv[i + 1]);
            i += 2;
        } else {
            break;
        }
    }
    if (i >= argc) return 2;
    const wchar_t *path = argv[i++];

    size_t len = 0;
    uint8_t *data = read_file(path, &len);
    if (!data) return 1;
    StillImage img;
    if (still_image_open_memory(&img, data, len) != 0) {
        free(data);
        return 1;
    }
    free(data);

    bool use_key = false;
    uint32_t rgb = 0;
    int tol = 0;
    if (i + 1 < argc) {
        use_key = true;
        rgb = (uint32_t)wcstoul(argv[i], NULL, 16);
        tol = (int)wcstol(argv[i + 1], NULL, 10);
    }

    int out_w = req_w > 0 ? req_w : img.width;
    int out_h = req_h > 0 ? req_h : img.height;

    if (bench > 0) {
        double t0 = now_ms();
        for (int k = 0; k < bench; ++k) {
            still_image_set_color_key(&img, use_key, rgb, tol);
            img.out_w = img.out_h = 0;
            if (still_image_set_output_size(&img, out_w, out_h) != 0) {
                still_image_close(&img);
                return 1;
            }
        }
        double elapsed = now_ms() - t0;
        printf("still_bench %dx%d -> %dx%d key=%d x%d: %.2f ms\n", img.width, img.height, img.out_w, img.out_h,
               use_key ? 1 : 0, bench, elapsed);
        still_image_close(&img);
        return 0;
    }

    if (use_key) still_image_set_color_key(&img, true, rgb, tol);
    if (still_image_set_output_size(&img, out_w, out_h) != 0) {
        still_image_close(&img);
        return 1;
    }
    if (dump_path) {
        FILE *out = _wfopen(dump_path, L"wb");
        if (!out) {
            still_image_close(&img);
            return 4;
        }
        fwrite(img.bgra, 4, (size_t)img.out_w * (size_t)img.out_h, out);
        fclose(out);
    }
    wprintf(L"%d %d %d %d %d %d %d %d\n", img.width, img.height, img.out_w, img.out_h, img.opaque[0], img.opaque[1],
            img.opaque[2], img.opaque[3]);
    still_image_close(&img);
    return 0;
}
