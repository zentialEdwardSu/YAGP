"""Pixel-exact regression tests and benchmarks for gif_stream, frame_cache, and still_image.

Usage:
  python tests/test_media.py <gif_dump.exe> <image_dump.exe>
  python tests/test_media.py --bench <gif_dump.exe> <image_dump.exe>
"""

import os
import struct
import subprocess
import sys
import tempfile
import unittest

from PIL import Image, ImageDraw

W, H = 64, 48
GIF_DUMP = ""
IMAGE_DUMP = ""


def _palette_image(bg=0):
    im = Image.new("P", (W, H), bg)
    im.putpalette([0, 0, 0, 230, 90, 40, 40, 160, 230, 0, 255, 0] + [0] * 756)
    return im


def _sample_nearest(px, w, h, ow, oh):
    """Exact nearest-centre resampling matching gif_stream and still_image."""
    xs = [min((2 * i + 1) * w // (2 * ow), w - 1) for i in range(ow)]
    ys = [min((2 * i + 1) * h // (2 * oh), h - 1) for i in range(oh)]
    out = bytearray()
    for y in ys:
        row = y * w * 4
        for x in xs:
            out += px[row + x * 4 : row + x * 4 + 4]
    return bytes(out)


def _ref_gif_frames(path, key=None):
    im = Image.open(path)
    out = []
    for i in range(getattr(im, "n_frames", 1)):
        im.seek(i)
        px = bytearray(im.convert("RGBA").tobytes())
        for p in range(0, len(px), 4):
            keyed = False
            if key and px[p + 3]:
                (kr, kg, kb), tol = key
                keyed = (
                    abs(px[p] - kr) <= tol
                    and abs(px[p + 1] - kg) <= tol
                    and abs(px[p + 2] - kb) <= tol
                )
            if keyed or px[p + 3] == 0:
                px[p : p + 4] = bytes(4)
        out.append(bytes(px))
    return out


def _compare_bgra_vs_rgba(ours_bgra, ref_rgba, w, h, premul=False):
    for idx in range(w * h):
        o = idx * 4
        b, g, r, a = ours_bgra[o : o + 4]
        rr, rg, rb, ra = ref_rgba[o : o + 4]
        if premul:
            er = (rr * ra) // 255 if ra else 0
            eg = (rg * ra) // 255 if ra else 0
            eb = (rb * ra) // 255 if ra else 0
            if (b, g, r, a) != (eb, eg, er, ra):
                return (
                    f"pixel ({idx % w},{idx // w}) ours BGRA={(b, g, r, a)} "
                    f"expected BGRA={(eb, eg, er, ra)} (src RGBA={(rr, rg, rb, ra)})"
                )
        else:
            if a != ra or (a and (r, g, b) != (rr, rg, rb)) or (not a and (r, g, b) != (0, 0, 0)):
                return f"pixel ({idx % w},{idx // w}) ours BGRA={(b, g, r, a)} ref RGBA={(rr, rg, rb, ra)}"
    return None


def _diff_box(a, b, w=W, h=H):
    l, t, r, btm = w, h, 0, 0
    for y in range(h):
        for x in range(w):
            o = (y * w + x) * 4
            if a[o : o + 4] != b[o : o + 4]:
                l, t, r, btm = min(l, x), min(t, y), max(r, x + 1), max(btm, y + 1)
    return (0, 0, 0, 0) if r <= l else (l, t, r, btm)


def _opaque_box(frames, w=W, h=H):
    l, t, r, b = w, h, 0, 0
    for px in frames:
        bb = Image.frombytes("RGBA", (w, h), px).getchannel("A").getbbox()
        if bb:
            l, t, r, b = min(l, bb[0]), min(t, bb[1]), max(r, bb[2]), max(b, bb[3])
    return (0, 0, 0, 0) if r <= l else (l, t, r, b)


class TestGifStream(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(prefix="yagp-gif-")
        self.d = self.tmp.name

    def tearDown(self):
        self.tmp.cleanup()

    def _make_disposal_cases(self):
        cases = {}
        boxes = [(4, 4, 20, 20), (24, 10, 40, 30), (44, 20, 60, 44)]
        colors = [(255, 0, 0), (0, 200, 0), (0, 0, 255)]
        for disposal in (1, 2, 3):
            path = os.path.join(self.d, f"disposal{disposal}.gif")
            frames = []
            for color, box in zip(colors, boxes):
                im = Image.new("P", (W, H), 0)
                im.putpalette([0, 0, 0] + list(color) + [0, 0, 0] * 254)
                ImageDraw.Draw(im).rectangle(box, fill=1)
                frames.append(im)
            frames[0].save(
                path,
                save_all=True,
                append_images=frames[1:],
                duration=[30, 70, 0],
                loop=0,
                transparency=0,
                disposal=disposal,
                optimize=False,
            )
            cases[path] = [30, 70, 100]

        interlaced = os.path.join(self.d, "interlaced.gif")
        im = Image.new("P", (W, H))
        im.putpalette([(i * 7) % 256 for i in range(768)])
        im.putdata([(x * 3 + y * 5) % 256 for y in range(H) for x in range(W)])
        im.save(interlaced, interlace=True)
        cases[interlaced] = [100]
        return cases

    def _decode(self, gif, extra_args=()):
        out = os.path.join(self.d, "out.bin")
        subprocess.run([GIF_DUMP, *extra_args, gif, out], check=True)
        with open(out, "rb") as f:
            w, h, n = struct.unpack("<3i", f.read(12))
            frames = []
            for _ in range(n):
                (delay,) = struct.unpack("<i", f.read(4))
                frames.append((delay, f.read(w * h * 4)))
        return w, h, frames

    def test_disposal_interlacing_and_restart(self):
        for gif, delays in self._make_disposal_cases().items():
            w, h, frames = self._decode(gif)
            ref = _ref_gif_frames(gif)
            self.assertEqual((w, h), (W, H))
            self.assertEqual(len(frames), 2 * len(ref))
            for i, (delay, px) in enumerate(frames):
                self.assertEqual(delay, delays[i % len(ref)])
                self.assertIsNone(_compare_bgra_vs_rgba(px, ref[i % len(ref)], w, h))

    def test_downscaled_canvas_exact_match(self):
        for gif in self._make_disposal_cases():
            ref_full = _ref_gif_frames(gif)
            for size in ((W // 2, H // 2), (W // 5, H // 5), (37, 29), (1, 1), (W, H)):
                w, h, frames = self._decode(gif, ("--size", str(size[0]), str(size[1])))
                self.assertEqual((w, h), size)
                ref = [_sample_nearest(px, W, H, size[0], size[1]) for px in ref_full]
                self.assertEqual(len(frames), 2 * len(ref))
                for i, (_, px) in enumerate(frames):
                    self.assertIsNone(_compare_bgra_vs_rgba(px, ref[i % len(ref)], w, h))

    def test_color_key_and_hex_validation(self):
        path = os.path.join(self.d, "greenscreen.gif")
        frames = []
        for i in range(3):
            im = Image.new("P", (W, H), 0)
            im.putpalette([0, 255, 0, 10, 240, 12, 255, 0, 0, 40, 200, 40] + [0, 0, 0] * 252)
            dr = ImageDraw.Draw(im)
            dr.rectangle((8 + i * 10, 8, 30 + i * 10, 30), fill=1)
            dr.rectangle((12 + i * 10, 12, 26 + i * 10, 26), fill=2)
            dr.rectangle((40, 30, 60, 44), fill=3)
            frames.append(im)
        frames[0].save(path, save_all=True, append_images=frames[1:], duration=50, loop=0, optimize=False)

        ref = _ref_gif_frames(path, ((0, 255, 0), 16))
        out = os.path.join(self.d, "out.bin")
        for arg in ("#00FF00", "0f0", "#00ff00"):
            subprocess.run([GIF_DUMP, path, out, arg, "16"], check=True)
            with open(out, "rb") as f:
                w, h, n = struct.unpack("<3i", f.read(12))
                decoded = [(struct.unpack("<i", f.read(4))[0], f.read(w * h * 4)) for _ in range(n)]
            self.assertEqual(n, 2 * len(ref))
            for i in range(len(ref)):
                self.assertIsNone(_compare_bgra_vs_rgba(decoded[i][1], ref[i], w, h))

        for bad in ("#12345", "zzzzzz", "#1234567", ""):
            r = subprocess.run([GIF_DUMP, path, out, bad, "16"])
            self.assertEqual(r.returncode, 6, f"hex {bad!r} should be rejected")

    def test_seek_and_snapshot_restore(self):
        # Mixed disposal-1, disposal-2, disposal-3, and opaque keyframes.
        mixed = os.path.join(self.d, "mixed.gif")
        frames, disposal = [], []
        for i in range(8):
            im = Image.new("P", (W, H), 2 if i % 3 == 0 else 0)
            im.putpalette([0, 0, 0, 255, 0, 0, 30, 60, 90, 200, 200, 0] + [0, 0, 0] * 252)
            ImageDraw.Draw(im).rectangle((4 + i * 6, 4 + i * 3, 14 + i * 6, 14 + i * 3), fill=1 + (i % 2) * 2)
            frames.append(im)
            disposal.append(3 if i % 3 == 1 else 1)
        frames[0].save(
            mixed,
            save_all=True,
            append_images=frames[1:],
            duration=40,
            loop=0,
            transparency=0,
            disposal=disposal,
            optimize=False,
        )
        cache = os.path.join(self.d, "cache")
        out = os.path.join(self.d, "out.bin")
        for gif in list(self._make_disposal_cases()) + [mixed]:
            subprocess.run([GIF_DUMP, "--seek", gif, out, cache], check=True)
            with open(out, "rb") as f:
                w, h, n = struct.unpack("<3i", f.read(12))
                decoded = [(struct.unpack("<i", f.read(4))[0], f.read(w * h * 4)) for _ in range(n)]
            ref = _ref_gif_frames(gif)
            self.assertEqual(n, 2 * len(ref))
            for i, (_, px) in enumerate(decoded):
                self.assertIsNone(_compare_bgra_vs_rgba(px, ref[i % len(ref)], w, h))

    def test_still_image_via_gif_stream_releases_file_handle(self):
        """Regression: gif_stream_open on PNG/JPEG must unmap and close the file handle."""
        png = os.path.join(self.d, "still.png")
        im = Image.new("RGBA", (24, 16), (0, 0, 0, 0))
        ImageDraw.Draw(im).rectangle((4, 2, 18, 12), fill=(200, 100, 50, 128))
        im.save(png)
        out = os.path.join(self.d, "still.bin")
        subprocess.run([GIF_DUMP, "--still-check", png, out, "12", "8"], check=True)
        with open(out, "rb") as f:
            w, h, is_still, unlocked = struct.unpack("<4i", f.read(16))
            px = f.read(w * h * 4)
        self.assertEqual((w, h, is_still, unlocked), (12, 8, 1, 1))
        ref = _sample_nearest(im.tobytes(), 24, 16, 12, 8)
        self.assertIsNone(_compare_bgra_vs_rgba(px, ref, 12, 8, premul=True))

    def test_corrupt_gif_rejected(self):
        bad = os.path.join(self.d, "bad.gif")
        with open(bad, "wb") as f:
            f.write(b"GIF89a\x00\x00\x00\x00not_a_gif")
        r = subprocess.run([GIF_DUMP, bad, os.path.join(self.d, "out.bin")])
        self.assertNotEqual(r.returncode, 0)


class TestFrameCache(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(prefix="yagp-cache-")
        self.d = self.tmp.name
        self.cache = os.path.join(self.d, "cache")
        self.out = os.path.join(self.d, "out.bin")

    def tearDown(self):
        self.tmp.cleanup()

    def _run_cache(self, gif, key=None):
        args = [GIF_DUMP, "--cache", gif, self.out, self.cache]
        if key:
            (r, g, b), tol = key
            args += [f"#{r:02X}{g:02X}{b:02X}", str(tol)]
        subprocess.run(args, check=True)
        with open(self.out, "rb") as f:
            w, h, n, disk = struct.unpack("<4i", f.read(16))
            dirty = [struct.unpack("<4H", f.read(8)) for _ in range(n)]
            opaque = struct.unpack("<4H", f.read(8))
            frames = [struct.unpack("<3I", f.read(12)) for _ in range(n)]
        return w, h, n, disk, dirty, opaque, frames

    def test_dirty_boxes_opaque_and_disk_invalidation(self):
        fr = []
        for x in (4, 14, 24, 24, 34):
            im = _palette_image(0)
            dr = ImageDraw.Draw(im)
            dr.ellipse((40, 4, 60, 24), fill=1)
            dr.rectangle((x, 28, x + 10, 40), fill=2)
            fr.append(im)
        fr[3].putpixel((0, 0), 1)
        moving = os.path.join(self.d, "moving.gif")
        fr[0].save(
            moving,
            save_all=True,
            append_images=fr[1:],
            duration=40,
            loop=0,
            transparency=0,
            disposal=2,
            optimize=False,
        )

        # Green-screen animation with and without colour key.
        gfr = []
        for i in range(3):
            im = _palette_image(3)
            ImageDraw.Draw(im).rectangle((5 + i * 15, 10, 20 + i * 15, 30), fill=1)
            gfr.append(im)
        green = os.path.join(self.d, "green.gif")
        gfr[0].save(green, save_all=True, append_images=gfr[1:], duration=40, loop=0, optimize=False)

        # Fully transparent GIF.
        empty = os.path.join(self.d, "empty.gif")
        efr = [_palette_image(0) for _ in range(2)]
        efr[0].save(empty, save_all=True, append_images=efr[1:], duration=40, loop=0, transparency=0, disposal=2, optimize=False)

        for gif, key in ((moving, None), (green, ((0, 255, 0), 16)), (green, None), (empty, None)):
            ref = _ref_gif_frames(gif, key)
            n = len(ref)
            want_dirty = [_diff_box(ref[-1], ref[0])] + [_diff_box(ref[i - 1], ref[i]) for i in range(1, n)]
            want_opaque = _opaque_box(ref)
            for want_disk in (0, 1):
                w, h, cn, disk, dirty, opaque, index = self._run_cache(gif, key)
                self.assertEqual((w, h, cn, disk), (W, H, n, want_disk))
                self.assertEqual([tuple(x) for x in dirty], want_dirty)
                self.assertEqual(tuple(opaque), want_opaque)
                offsets = [o for o, _, _ in index]
                self.assertEqual(offsets, sorted(set(offsets)))
                self.assertTrue(index[0][2] & 1)

        # All frames of disposal-2 GIF with blank start are keyframes.
        flags = [fl & 1 for _, _, fl in self._run_cache(moving)[6]]
        self.assertEqual(flags, [1] * len(flags))

        # mtime change forces rebuild.
        st = os.stat(moving)
        os.utime(moving, (st.st_atime, st.st_mtime + 5))
        self.assertEqual(self._run_cache(moving)[3], 0)
        self.assertEqual(self._run_cache(moving)[3], 1)

        # Older cache version and truncated cache files are rebuilt cleanly.
        for name in os.listdir(self.cache):
            with open(os.path.join(self.cache, name), "r+b") as fh:
                fh.seek(4)
                fh.write(struct.pack("<I", 2))
        self.assertEqual(self._run_cache(moving)[3], 0)
        self.assertEqual(self._run_cache(moving)[3], 1)

        for name in os.listdir(self.cache):
            with open(os.path.join(self.cache, name), "r+b") as fh:
                fh.seek(-3, 2)
                fh.truncate()
        self.assertEqual(self._run_cache(moving)[3], 0)
        self.assertFalse([f for f in os.listdir(self.cache) if f.endswith(".tmp")])


class TestStillImage(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(prefix="yagp-still-")
        self.d = self.tmp.name

    def tearDown(self):
        self.tmp.cleanup()

    def _run_image(self, path, extra=()):
        p = subprocess.run([IMAGE_DUMP, *extra, path], capture_output=True, text=True)
        return p.returncode, p.stdout.strip()

    def test_png_premul_alpha_downscale_and_key(self):
        png = os.path.join(self.d, "alpha.png")
        im = Image.new("RGBA", (30, 20), (0, 0, 0, 0))
        # Cover every alpha regime: 0, semi-transparent, and 255.
        for y in range(4, 16):
            for x in range(5, 25):
                im.putpixel((x, y), ((x * 11) % 256, (y * 17) % 256, ((x + y) * 7) % 256, (x * 10) % 256))
        im.putpixel((24, 15), (255, 128, 64, 255))
        im.save(png)

        dump = os.path.join(self.d, "raw.bin")
        # 1:1 exact premultiplied pixel match
        rc, out = self._run_image(png, ("--dump", dump))
        self.assertEqual(rc, 0)
        self.assertEqual(out.split()[:4], ["30", "20", "30", "20"])
        with open(dump, "rb") as f:
            ours = f.read()
        self.assertIsNone(_compare_bgra_vs_rgba(ours, im.tobytes(), 30, 20, premul=True))

        # Downscaled sizes including odd dimensions and 1x1
        for ow, oh in ((15, 10), (13, 7), (1, 1)):
            rc, out = self._run_image(png, ("--size", str(ow), str(oh), "--dump", dump))
            self.assertEqual(rc, 0)
            self.assertEqual(out.split()[:4], ["30", "20", str(ow), str(oh)])
            with open(dump, "rb") as f:
                ours = f.read()
            ref = _sample_nearest(im.tobytes(), 30, 20, ow, oh)
            self.assertIsNone(_compare_bgra_vs_rgba(ours, ref, ow, oh, premul=True))

        # Colour key + hitbox accuracy
        keyed_png = os.path.join(self.d, "key.png")
        kim = Image.new("RGBA", (20, 10), (255, 0, 0, 255))
        ImageDraw.Draw(kim).rectangle((6, 2, 10, 5), fill=(0, 0, 255, 255))
        kim.save(keyed_png)
        p = subprocess.run([IMAGE_DUMP, keyed_png, "FF0000", "0"], capture_output=True, text=True)
        self.assertEqual(p.returncode, 0)
        self.assertEqual(p.stdout.strip().split(), ["20", "10", "20", "10", "6", "2", "11", "6"])

        # Fully transparent PNG -> empty opaque box
        trans = os.path.join(self.d, "empty.png")
        Image.new("RGBA", (12, 8), (10, 20, 30, 0)).save(trans)
        rc, out = self._run_image(trans)
        self.assertEqual(rc, 0)
        self.assertEqual(out.split(), ["12", "8", "12", "8", "0", "0", "0", "0"])

    def test_jpeg_corrupt_and_oversized(self):
        jpg = os.path.join(self.d, "photo.jpg")
        Image.new("RGB", (20, 10), (10, 20, 30)).save(jpg, quality=90)
        rc, out = self._run_image(jpg)
        self.assertEqual(rc, 0)
        self.assertEqual(out.split()[:4], ["20", "10", "20", "10"])

        bad = os.path.join(self.d, "bad.png")
        with open(bad, "wb") as f:
            f.write(b"not an image")
        self.assertNotEqual(self._run_image(bad)[0], 0)

        huge = os.path.join(self.d, "huge.png")
        Image.new("RGB", (1, 16385), (0, 0, 0)).save(huge)
        self.assertNotEqual(self._run_image(huge)[0], 0)


def run_benchmark():
    with tempfile.TemporaryDirectory(prefix="yagp-bench-") as d:
        # 512x512 x 20 frames animated GIF
        bw, bh = 512, 512
        frames = []
        for i in range(20):
            im = Image.new("P", (bw, bh), 0)
            im.putpalette([0, 255, 0, 255, 60, 40, 40, 120, 255] + [0] * 759)
            dr = ImageDraw.Draw(im)
            dr.rectangle((40 + i * 12, 60, 220 + i * 12, 340), fill=1)
            dr.ellipse((120, 100 + i * 8, 360, 320 + i * 8), fill=2)
            frames.append(im)
        gif = os.path.join(d, "bench.gif")
        frames[0].save(gif, save_all=True, append_images=frames[1:], duration=40, loop=0, transparency=0, disposal=2, optimize=False)
        subprocess.run([GIF_DUMP, "--bench", gif, "10"], check=True)

        # 2048x2048 semi-transparent PNG scaled & colour-keyed
        png = os.path.join(d, "bench.png")
        im = Image.new("RGBA", (2048, 2048), (0, 255, 0, 255))
        ImageDraw.Draw(im).rectangle((200, 200, 1800, 1800), fill=(120, 80, 200, 180))
        im.save(png)
        subprocess.run([IMAGE_DUMP, "--bench", "10", "--size", "1024", "1024", png, "00FF00", "16"], check=True)
        subprocess.run([IMAGE_DUMP, "--bench", "10", png], check=True)


def main():
    global GIF_DUMP, IMAGE_DUMP
    args = sys.argv[1:]
    bench = False
    if args and args[0] == "--bench":
        bench = True
        args = args[1:]
    if len(args) < 2:
        print("usage: test_media.py [--bench] <gif_dump.exe> <image_dump.exe> [unittest args...]", file=sys.stderr)
        sys.exit(2)
    GIF_DUMP, IMAGE_DUMP = args[0], args[1]
    if bench:
        run_benchmark()
        return
    suite = unittest.defaultTestLoader.loadTestsFromModule(sys.modules[__name__])
    result = unittest.TextTestRunner(verbosity=2).run(suite)
    sys.exit(0 if result.wasSuccessful() else 1)


if __name__ == "__main__":
    main()
