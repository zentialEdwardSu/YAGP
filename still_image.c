#include "still_image.h"

#include <stdlib.h>
#include <string.h>

#include "stb_image.h"

#define STILL_MAX_SIDE 16384
#define STILL_MAX_PIXELS (64u * 1024u * 1024u)
#define STILL_STACK_XMAP 4096

/* Returns true when an RGBA pixel falls within per-channel tolerance of the
 * colour key. Parameters are hoisted by callers to keep inner loops branch-light. */
static inline bool pixel_keyed(const uint8_t *px, int kr, int kg, int kb, int tol)
{
    return abs((int)px[0] - kr) <= tol && abs((int)px[1] - kg) <= tol && abs((int)px[2] - kb) <= tol;
}

/* Converts straight RGBA to little-endian premultiplied BGRA without hardware
 * division. For every 8-bit pair (v, a), ((v * a) + 1 + ((v * a) >> 8)) >> 8
 * equals (v * a) / 255 identically. */
static inline uint32_t pack_premul_bgra(uint8_t r, uint8_t g, uint8_t b, uint8_t a)
{
    if (a == 0) return 0u;
    if (a == 255) {
        return (uint32_t)b | ((uint32_t)g << 8) | ((uint32_t)r << 16) | 0xFF000000u;
    }
    unsigned pb = (unsigned)b * a;
    unsigned pg = (unsigned)g * a;
    unsigned pr = (unsigned)r * a;
    uint32_t ob = (pb + 1u + (pb >> 8)) >> 8;
    uint32_t og = (pg + 1u + (pg >> 8)) >> 8;
    uint32_t or_ = (pr + 1u + (pr >> 8)) >> 8;
    return ob | (og << 8) | (or_ << 16) | ((uint32_t)a << 24);
}

/* Nearest-centre sample, the same rule gif_stream_set_output_size uses:
 * floor((i + 0.5) * src / dst) in exact integer arithmetic. */
static inline int sample_index(int i, int dst_count, int src)
{
    int v = (int)(((int64_t)(2 * i + 1) * src) / (2 * (int64_t)dst_count));
    return v < src ? v : src - 1;
}

/* Computes the tight bounding box of all non-transparent (and unkeyed) source
 * pixels. Rows inside the already-known vertical span skip interior columns
 * [l, r), scanning only the left and right margins. */
static void compute_opaque(StillImage *s)
{
    int w = s->width, h = s->height;
    int l = w, t = h, r = 0, b = 0;
    bool use_key = s->key_enabled;
    int kr = (int)(s->key_rgb >> 16) & 0xFF;
    int kg = (int)(s->key_rgb >> 8) & 0xFF;
    int kb = (int)s->key_rgb & 0xFF;
    int tol = s->key_tolerance;

    for (int y = 0; y < h; ++y) {
        const uint8_t *row = s->src_rgba + (size_t)y * (size_t)w * 4;
        /* Once the horizontal span already covers the full row, we only need to
         * know whether this row contains any visible pixel to extend `b`. */
        if (l == 0 && r == w && y >= t) {
            bool any = false;
            if (!use_key) {
                const uint32_t *row32 = (const uint32_t *)row;
                for (int x = 0; x < w; ++x) {
                    if (row32[x] & 0xFF000000u) {
                        any = true;
                        break;
                    }
                }
            } else {
                for (int x = 0; x < w; ++x) {
                    const uint8_t *px = row + (size_t)x * 4;
                    if (px[3] && !pixel_keyed(px, kr, kg, kb, tol)) {
                        any = true;
                        break;
                    }
                }
            }
            if (any) b = y + 1;
            continue;
        }

        int x0 = 0;
        if (!use_key) {
            const uint32_t *row32 = (const uint32_t *)row;
            while (x0 < w && !(row32[x0] & 0xFF000000u))
                ++x0;
            if (x0 == w) continue;
            int x1 = w;
            while (x1 > r && x1 > x0 && !(row32[x1 - 1] & 0xFF000000u))
                --x1;
            if (x0 < l) l = x0;
            if (x1 > r) r = x1;
        } else {
            while (x0 < w) {
                const uint8_t *px = row + (size_t)x0 * 4;
                if (px[3] && !pixel_keyed(px, kr, kg, kb, tol)) break;
                ++x0;
            }
            if (x0 == w) continue;
            int x1 = w;
            while (x1 > r && x1 > x0) {
                const uint8_t *px = row + (size_t)(x1 - 1) * 4;
                if (px[3] && !pixel_keyed(px, kr, kg, kb, tol)) break;
                --x1;
            }
            if (x0 < l) l = x0;
            if (x1 > r) r = x1;
        }
        if (y < t) t = y;
        b = y + 1;
    }

    if (r <= l) {
        s->opaque[0] = s->opaque[1] = s->opaque[2] = s->opaque[3] = 0;
    } else {
        s->opaque[0] = l;
        s->opaque[1] = t;
        s->opaque[2] = r;
        s->opaque[3] = b;
    }
}

int still_image_set_output_size(StillImage *s, int out_w, int out_h)
{
    if (!s || !s->src_rgba || s->width <= 0 || s->height <= 0) return -1;
    if (out_w < 1) out_w = 1;
    if (out_h < 1) out_h = 1;
    if (out_w > s->width) out_w = s->width;
    if (out_h > s->height) out_h = s->height;
    if (s->bgra && out_w == s->out_w && out_h == s->out_h) return 0;

    uint8_t *dst = (uint8_t *)malloc((size_t)out_w * (size_t)out_h * 4);
    if (!dst) return -1;

    bool use_key = s->key_enabled;
    int kr = (int)(s->key_rgb >> 16) & 0xFF;
    int kg = (int)(s->key_rgb >> 8) & 0xFF;
    int kb = (int)s->key_rgb & 0xFF;
    int tol = s->key_tolerance;

    if (out_w == s->width && out_h == s->height) {
        /* 1:1 fast path: no coordinate resampling, linear scan over pixels. */
        size_t total = (size_t)out_w * (size_t)out_h;
        const uint8_t *src = s->src_rgba;
        uint32_t *out32 = (uint32_t *)dst;
        if (!use_key) {
            for (size_t i = 0; i < total; ++i, src += 4) {
                out32[i] = pack_premul_bgra(src[0], src[1], src[2], src[3]);
            }
        } else {
            for (size_t i = 0; i < total; ++i, src += 4) {
                out32[i] = (src[3] == 0 || pixel_keyed(src, kr, kg, kb, tol))
                               ? 0u
                               : pack_premul_bgra(src[0], src[1], src[2], src[3]);
            }
        }
    } else {
        /* Precompute source column indices once instead of dividing per pixel. */
        int stack_xmap[STILL_STACK_XMAP];
        int *xmap = out_w <= STILL_STACK_XMAP ? stack_xmap : (int *)malloc((size_t)out_w * sizeof(int));
        if (!xmap) {
            free(dst);
            return -1;
        }
        for (int x = 0; x < out_w; ++x)
            xmap[x] = sample_index(x, out_w, s->width);

        for (int y = 0; y < out_h; ++y) {
            int sy = sample_index(y, out_h, s->height);
            const uint8_t *row = s->src_rgba + (size_t)sy * (size_t)s->width * 4;
            uint32_t *drow = (uint32_t *)dst + (size_t)y * (size_t)out_w;
            if (!use_key) {
                for (int x = 0; x < out_w; ++x) {
                    const uint8_t *px = row + (size_t)xmap[x] * 4;
                    drow[x] = pack_premul_bgra(px[0], px[1], px[2], px[3]);
                }
            } else {
                for (int x = 0; x < out_w; ++x) {
                    const uint8_t *px = row + (size_t)xmap[x] * 4;
                    drow[x] = (px[3] == 0 || pixel_keyed(px, kr, kg, kb, tol))
                                  ? 0u
                                  : pack_premul_bgra(px[0], px[1], px[2], px[3]);
                }
            }
        }
        if (xmap != stack_xmap) free(xmap);
    }

    free(s->bgra);
    s->bgra = dst;
    s->out_w = out_w;
    s->out_h = out_h;
    return 0;
}

void still_image_set_color_key(StillImage *s, bool enabled, uint32_t rgb, int tolerance)
{
    if (!s) return;
    s->key_enabled = enabled;
    s->key_rgb = rgb & 0xFFFFFFu;
    s->key_tolerance = tolerance < 0 ? 0 : tolerance > 255 ? 255 : tolerance;
    if (!s->src_rgba) return;
    compute_opaque(s);
    if (s->bgra) {
        int w = s->out_w, h = s->out_h;
        s->out_w = s->out_h = 0; /* Force a rebuild, including when dimensions are unchanged. */
        if (still_image_set_output_size(s, w, h) != 0) {
            free(s->bgra);
            s->bgra = NULL;
            s->out_w = s->out_h = 0;
        }
    }
}

int still_image_open_memory(StillImage *s, const uint8_t *data, size_t len)
{
    if (!s) return -1;
    memset(s, 0, sizeof(*s));
    int w = 0, h = 0, comp = 0;
    if (!data || len == 0 || len > (size_t)512 * 1024 * 1024) return -1;
    if (!stbi_info_from_memory(data, (int)len, &w, &h, &comp)) return -1;
    if (w < 1 || h < 1 || w > STILL_MAX_SIDE || h > STILL_MAX_SIDE || (size_t)w * (size_t)h > STILL_MAX_PIXELS)
        return -1;
    int src_comp = 0;
    stbi_uc *rgba = stbi_load_from_memory(data, (int)len, &w, &h, &src_comp, 4);
    if (!rgba) return -1;
    s->width = w;
    s->height = h;
    s->src_rgba = rgba;
    s->key_tolerance = 0;
    compute_opaque(s);
    return 0;
}

void still_image_close(StillImage *s)
{
    if (!s) return;
    stbi_image_free(s->src_rgba);
    free(s->bgra);
    memset(s, 0, sizeof(*s));
}

size_t still_image_pixels(const StillImage *s)
{
    return s ? (size_t)s->width * (size_t)s->height : 0;
}
