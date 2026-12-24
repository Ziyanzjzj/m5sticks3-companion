#!/usr/bin/env python3
"""Rebuild crisp, intact avatar sprites from tools/avatar/source.jpg.

Fixes all bugs from the old cut.py / fix2.py pipeline:
  1. Blue label tags are masked ONLY by blue-pixel connected components inside each
     panel's top-left corner — never touching the blue pillow/blanket in SLEEP or
     clipping adjacent ears.
  2. Clean exterior flood-fill removes the cream background without punching holes
     into light skin, white ears, white dog, or tails.
  3. Full native resolution + 255-color palette + 1:1 native TFT display size with
     PackBits RLE keeps flash tiny while eliminating fractional-scale blur.

Run from repo root:
    python3 tools/avatar/rebuild.py
"""
import pathlib
import numpy as np
from PIL import Image, ImageFilter
from scipy import ndimage as nd

ROOT = pathlib.Path(__file__).resolve().parents[2]
SRC = ROOT / "tools/avatar/source.jpg"
BG = np.array([249.0, 242.0, 236.0])  # exact panel cream background

# Tight panel boxes inside the thin grey divider lines (verified visually on source.jpg).
PANELS = [
    ("idle",      192,  16,  618, 100),
    ("walk",      192, 110,  618, 184),
    ("happy",     192, 192,  618, 270),
    ("sad",       192, 278,  618, 358),
    ("sleep",     634,  16,  902, 100),
    ("angry",     634, 110,  902, 184),
    ("eat",       634, 192,  902, 270),
    ("wag",       634, 282,  902, 368),
    ("sit",       916,  16, 1202, 102),
    ("headphone", 916, 114, 1202, 205),
    ("coding",    916, 214, 1202, 289),
    ("pet",       916, 298, 1202, 402),
]


def mask_panel_label(sub: np.ndarray) -> np.ndarray:
    """Detect ONLY the blue rounded label badge in the top-left corner of a panel."""
    r = sub[..., 0].astype(int)
    b = sub[..., 2].astype(int)
    blue = (b > r + 40) & (b > 110) & (r < 145)
    lab, _ = nd.label(nd.binary_dilation(blue, iterations=2))
    out = np.zeros(sub.shape[:2], dtype=bool)
    for s in nd.find_objects(lab):
        if s is None:
            continue
        r0, r1 = s[0].start, s[0].stop
        c0, c1 = s[1].start, s[1].stop
        # Label badge ALWAYS starts near top-left (r0 < 12, c0 < 18) and is short & wide
        if r0 < 12 and c0 < 18 and (r1 - r0) < 26 and (c1 - c0) > 28:
            # Fill exact bounding box of the badge (+3px right/bottom halo) so white text & border are removed
            out[max(0, r0 - 1):min(sub.shape[0], r1 + 3),
                max(0, c0 - 1):min(sub.shape[1], c1 + 4)] = True
    return out


def extract_panel_frames(img_rgb: np.ndarray, name: str, x0: int, y0: int, x1: int, y1: int):
    sub = img_rgb[y0:y1, x0:x1].copy()
    h, w, _ = sub.shape

    # 1. Remove ONLY the top-left blue label badge
    lmask = mask_panel_label(sub)
    sub[lmask] = BG

    # 2. Pure exterior flood-fill of cream background (NEVER punches interior skin/white fur!)
    diff = np.abs(sub.astype(float) - BG)
    is_bg_cand = (diff.sum(axis=2) < 48) & (diff.max(axis=2) < 28)
    padded = np.pad(is_bg_cand, 1, mode="constant", constant_values=True)
    lab, _ = nd.label(padded)
    ext_bg = (lab == lab[0, 0])[1:-1, 1:-1]

    fg = ~ext_bg
    # Clear 2px panel edge margin so thin grey divider lines never leak in
    fg[:2, :] = False
    fg[-2:, :] = False
    fg[:, :2] = False
    fg[:, -2:] = False

    # Remove tiny JPEG speck noise (< 5 pixels)
    flab, fn = nd.label(fg)
    for i in range(1, fn + 1):
        comp = flab == i
        if comp.sum() < 5:
            fg[comp] = False

    # 3. Split horizontally into individual frames
    col = fg.sum(axis=0) > 0
    if name == "pet":
        # Two scenes side by side: find widest vertical gap near middle
        mid = w // 2
        best_x, best_gap = mid, -1
        for gx in range(mid - 35, mid + 35):
            if not col[gx]:
                l = gx
                while l > 0 and not col[l - 1]:
                    l -= 1
                r = gx
                while r < w and not col[r]:
                    r += 1
                if r - l > best_gap:
                    best_gap = r - l
                    best_x = (l + r) // 2
        big = []
        for lo, hi in [(0, best_x), (best_x, w)]:
            cols = np.where(col[lo:hi])[0]
            if len(cols):
                big.append([lo + int(cols[0]), lo + int(cols[-1]) + 1])
    else:
        segs = []
        x = 0
        while x < w:
            if col[x]:
                s = x
                while x < w and col[x:x + 2].any():
                    x += 1
                segs.append([s, x])
            x += 1
        big = [s for s in segs if s[1] - s[0] >= 28]
        small = [s for s in segs if s[1] - s[0] < 28]
        for s in small:
            j = min(range(len(big)), key=lambda k: min(abs(big[k][0] - s[1]), abs(s[0] - big[k][1])))
            big[j] = [min(big[j][0], s[0]), max(big[j][1], s[1])]

    # 4. Crop each frame and trim 1px pale cream JPEG halo on the outer silhouette
    frames_rgba = []
    for s0, s1 in big:
        sub_fg = fg[:, s0:s1]
        rows = np.where(sub_fg.any(axis=1))[0]
        if not len(rows):
            continue
        r0, r1 = int(rows[0]), int(rows[-1]) + 1
        c_rgb = sub[r0:r1, s0:s1].copy()
        c_mask = sub_fg[r0:r1, :].copy()

        # Trim outer-border-only pale cream halo (keeps dark outlines & colored effects 100% intact)
        b_diff = np.abs(c_rgb.astype(float) - BG)
        for th_sum, th_mean in [(95, 185), (70, 205)]:
            border = c_mask & nd.binary_dilation(~c_mask, iterations=1)
            halo = border & (b_diff.sum(axis=2) < th_sum) & (c_rgb.mean(axis=2) > th_mean)
            c_mask[halo] = False

        ys, xs = np.where(c_mask)
        if not len(ys):
            continue
        r0b, r1b = int(ys.min()), int(ys.max()) + 1
        c0b, c1b = int(xs.min()), int(xs.max()) + 1
        rgba = np.zeros((r1b - r0b, c1b - c0b, 4), dtype=np.uint8)
        rgba[..., :3] = c_rgb[r0b:r1b, c0b:c1b]
        rgba[..., 3] = np.where(c_mask[r0b:r1b, c0b:c1b], 255, 0)
        frames_rgba.append(Image.fromarray(rgba, "RGBA"))

    return frames_rgba


def scale_for_device(frames: list[Image.Image], max_w: int = 128, max_h: int = 144) -> list[Image.Image]:
    """Scale all frames of an animation uniformly to exact 1:1 native display pixels."""
    mw = max(f.width for f in frames)
    mh = max(f.height for f in frames)
    s = min(1.85, max_w / mw, max_h / mh)
    out = []
    for f in frames:
        nw = max(1, round(f.width * s))
        nh = max(1, round(f.height * s))
        arr = np.array(f, dtype=np.float32)
        a = arr[..., 3:4] / 255.0
        pm = np.concatenate([arr[..., :3] * a, arr[..., 3:4]], axis=2)
        im_pm = Image.fromarray(np.clip(pm, 0, 255).astype(np.uint8), "RGBA")
        res = np.array(im_pm.resize((nw, nh), Image.LANCZOS), dtype=np.float32)
        alpha = res[..., 3]
        keep = alpha >= 128
        rgb = np.zeros((nh, nw, 3), dtype=np.uint8)
        aa = np.maximum(alpha[keep, None], 1.0) / 255.0
        rgb[keep] = np.clip(res[keep, :3] / aa, 0, 255).astype(np.uint8)

        im_rgb = Image.fromarray(rgb, "RGB").filter(ImageFilter.UnsharpMask(radius=0.8, percent=110, threshold=3))
        rgba = np.zeros((nh, nw, 4), dtype=np.uint8)
        rgba[..., :3] = np.array(im_rgb)
        rgba[..., 3] = np.where(keep, 255, 0)
        out.append(Image.fromarray(rgba, "RGBA"))
    return out


def packbits_encode(flat: np.ndarray) -> list[int]:
    """PackBits RLE:
       b < 128  -> (b + 1) literal bytes follow
       b >= 128 -> repeat next 1 byte (b - 128 + 2) times (2..129)
    """
    out = []
    n = len(flat)
    i = 0
    while i < n:
        # Check for run of >= 3 identical bytes (worth encoding as run)
        j = i + 1
        lim = min(n, i + 129)
        while j < lim and flat[j] == flat[i]:
            j += 1
        run_len = j - i
        if run_len >= 3:
            out.append(128 + run_len - 2)
            out.append(int(flat[i]))
            i = j
        else:
            # Collect literal run up to 128 bytes until we hit a run of >= 3
            lit_start = i
            i += 1
            while i < n and (i - lit_start) < 128:
                if i + 2 < n and flat[i] == flat[i + 1] == flat[i + 2]:
                    break
                i += 1
            lit_len = i - lit_start
            out.append(lit_len - 1)
            out.extend(int(x) for x in flat[lit_start:i])
    return out


def main():
    im = Image.open(SRC).convert("RGB")
    img_rgb = np.array(im)

    raw_anims = {}
    dev_anims = {}
    for name, x0, y0, x1, y1 in PANELS:
        frames = extract_panel_frames(img_rgb, name, x0, y0, x1, y1)
        raw_anims[name] = frames
        dev_anims[name] = scale_for_device(frames)
        print(f"{name:10s}: {len(frames)} frames | raw {[f.size for f in frames]} -> dev {[f.size for f in dev_anims[name]]}")

    # ---- 1. Export full-RGBA sprites for PWA (web/avatar/) & avatar_choices/ ----
    web_dir = ROOT / "web/avatar"
    web_dir.mkdir(exist_ok=True)
    choices_dir = ROOT / "avatar_choices/sprites"
    choices_dir.mkdir(parents=True, exist_ok=True)

    css = ["/* generated by tools/avatar/rebuild.py — do not edit */"]
    for name, frames in raw_anims.items():
        W = max(f.width for f in frames)
        H = max(f.height for f in frames)
        strip = Image.new("RGBA", (W * len(frames), H), (0, 0, 0, 0))
        for i, f in enumerate(frames):
            f.save(choices_dir / f"{name}_{i}.png", optimize=True)
            strip.paste(f, (i * W + (W - f.width) // 2, H - f.height))
        strip.save(web_dir / f"{name}.png", optimize=True)
        css_w = round(W * 0.70)
        css_h = round(H * 0.70)
        css.append(f".av-{name}{{background-image:url({name}.png);--w:{css_w};--h:{css_h};--n:{len(frames)}}}")

        if name == "idle":
            face = frames[0]
            for size in (192, 512):
                icon = Image.new("RGBA", (size, size), (246, 238, 230, 255))
                s = (size * 0.86) / max(face.width, face.height)
                big = face.resize((round(face.width * s), round(face.height * s)), Image.LANCZOS)
                icon.alpha_composite(big, ((size - big.width) // 2, (size - big.height) // 2))
                icon.convert("RGB").save(ROOT / f"web/icons/icon-{size}.png", optimize=True)

    (web_dir / "avatar.css").write_text("\n".join(css) + "\n")

    # ---- 2. Shared 255-color palette for M5StickS3 device frames ----
    opaque_pixels = []
    for frames in dev_anims.values():
        for f in frames:
            a = np.array(f)
            opaque_pixels.append(a[a[..., 3] > 0, :3])
    all_px = np.concatenate(opaque_pixels, axis=0)
    side = int(np.ceil(np.sqrt(len(all_px))))
    buf = np.zeros((side * side, 3), dtype=np.uint8)
    buf[:len(all_px)] = all_px
    q_img = Image.fromarray(buf.reshape(side, side, 3), "RGB").quantize(colors=255, method=0, dither=0)
    pal_flat = q_img.getpalette()[:255 * 3]
    pal = np.array(pal_flat, dtype=np.uint8).reshape(255, 3)
    rgb565 = [((int(r) >> 3) << 11) | ((int(g) >> 2) << 5) | (int(b) >> 3) for r, g, b in pal]

    pal_f = pal.astype(np.float32)
    lines = [
        "// Generated by tools/avatar/rebuild.py -- do not edit.",
        "#pragma once",
        "#include <stdint.h>",
        "",
        "struct AvatarFrame { uint8_t w, h; uint16_t rle_len; const uint8_t* rle; };  // PackBits RLE; 255 = transparent",
        "struct AvatarAnim  { uint8_t n; const AvatarFrame* f; };",
        "",
        f"static const uint16_t AVATAR_PAL[255] = {{{','.join(f'0x{c:04X}' for c in rgb565)}}};",
        "",
    ]

    total_rle_bytes = 0
    total_raw_bytes = 0
    preview_rows_dark = []
    preview_rows_light = []

    for name, frames in dev_anims.items():
        frame_defs = []
        row_imgs_d = []
        row_imgs_l = []
        for i, f in enumerate(frames):
            arr = np.array(f)
            h, w, _ = arr.shape
            mask = arr[..., 3] > 0
            idx = np.full((h, w), 255, dtype=np.uint8)
            if mask.any():
                pts = arr[mask, :3].astype(np.float32)
                out_i = np.empty(len(pts), dtype=np.uint8)
                for s in range(0, len(pts), 4096):
                    d2 = ((pts[s:s + 4096, None, :] - pal_f[None, :, :]) ** 2).sum(axis=2)
                    out_i[s:s + 4096] = d2.argmin(axis=1).astype(np.uint8)
                idx[mask] = out_i

            rle = packbits_encode(idx.ravel())
            total_rle_bytes += len(rle)
            total_raw_bytes += idx.size
            lines.append(f"static const uint8_t AV_{name}_{i}[] = {{{','.join(map(str, rle))}}};")
            frame_defs.append(f"{{{w},{h},{len(rle)},AV_{name}_{i}}}")

            rec = np.full((h, w, 3), [16, 20, 24], dtype=np.uint8)
            rec_l = np.full((h, w, 3), [246, 238, 230], dtype=np.uint8)
            for py in range(h):
                for px in range(w):
                    c = idx[py, px]
                    if c != 255:
                        v = rgb565[c]
                        rgb = (((v >> 11) & 31) * 255 // 31, ((v >> 5) & 63) * 255 // 63, (v & 31) * 255 // 31)
                        rec[py, px] = rgb
                        rec_l[py, px] = rgb
            row_imgs_d.append(rec)
            row_imgs_l.append(rec_l)

        lines.append(f"static const AvatarFrame AV_{name}_F[] = {{{','.join(frame_defs)}}};")
        lines.append(f"static const AvatarAnim AV_{name.upper()} = {{{len(frames)}, AV_{name}_F}};")
        lines.append("")

        for target, imgs, bgc in [(preview_rows_dark, row_imgs_d, (16, 20, 24)), (preview_rows_light, row_imgs_l, (246, 238, 230))]:
            rh = max(im.shape[0] for im in imgs) + 6
            rw = sum(im.shape[1] + 6 for im in imgs) + 6
            canvas = np.full((rh, rw, 3), bgc, dtype=np.uint8)
            cx = 6
            for im in imgs:
                canvas[rh - 3 - im.shape[0]:rh - 3, cx:cx + im.shape[1]] = im
                cx += im.shape[1] + 6
            target.append(canvas)

    (ROOT / "src/buddies/avatar_frames.h").write_text("\n".join(lines) + "\n")
    print(f"Device frames: raw={total_raw_bytes:,} B -> PackBits={total_rle_bytes:,} B ({100*total_rle_bytes/total_raw_bytes:.1f}%)")

    scratch = pathlib.Path("/home/telephix/.gemini/antigravity/brain/cd1b80c7-7acd-4295-9943-c431196c90b1/scratch")
    scratch.mkdir(parents=True, exist_ok=True)
    for fname, rows, bgc in [("preview_device_dark.png", preview_rows_dark, (16, 20, 24)),
                             ("preview_device_light.png", preview_rows_light, (246, 238, 230))]:
        W = max(r.shape[1] for r in rows)
        H = sum(r.shape[0] + 4 for r in rows)
        sh = np.full((H, W, 3), bgc, dtype=np.uint8)
        y = 0
        for r in rows:
            sh[y:y + r.shape[0], :r.shape[1]] = r
            y += r.shape[0] + 4
        Image.fromarray(sh).save(scratch / fname)
    print("Saved previews to", scratch)


if __name__ == "__main__":
    main()
