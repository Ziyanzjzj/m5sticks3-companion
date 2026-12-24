#!/usr/bin/env python3
"""Rebuild razor-sharp, zero-fringe avatar sprites from tools/avatar/source.jpg.

Design:
  - Masks ONLY the blue label badge in the top-left of each panel (preserves blue
    pillows/blankets in SLEEP, tears in SAD, etc.).
  - Exterior flood-fill removes the cream canvas without punching holes in white fur/skin.
  - Aggressive fringe strip removes ALL low-saturation bright/grey JPEG anti-alias halo
    pixels touching the exterior, leaving a crisp dark pixel-art outline (zero white fringe
    on both dark and light backgrounds).
  - NO Lanczos upscaling and NO UnsharpMask (those caused blur + white ringing halos).
    Device frames store exact crisp 1:1 native pixels (255-color PackBits RLE) and
    avatar.cpp renders them at exact integer scale (2x for standing frames, 1x for wide
    scenes like sleep/coding/pet) for razor-sharp pixels on the 135x240 TFT.

Run from repo root:
    python3 tools/avatar/rebuild.py
"""
import pathlib
import numpy as np
from PIL import Image
from scipy import ndimage as nd

ROOT = pathlib.Path(__file__).resolve().parents[2]
SRC = ROOT / "tools/avatar/source.jpg"
BG = np.array([249.0, 242.0, 236.0])  # exact panel cream background

# Exact panel interiors directly inside the grey divider lines of source.jpg:
#   col1 y-dividers: 10, 105, 187, 273, 405
#   col2 y-dividers: 10, 106, 187, 275, 405
#   col3 y-dividers: 10, 110, 210, 292, 406
PANELS = [
    ("idle",      192,  12,  618, 103),
    ("walk",      192, 107,  618, 185),
    ("happy",     192, 189,  618, 271),
    ("sad",       192, 275,  618, 366),
    ("sleep",     634,  12,  902, 104),
    ("angry",     634, 108,  902, 186),
    ("eat",       634, 189,  902, 273),
    ("wag",       634, 277,  902, 376),
    ("sit",       916,  12, 1202, 108),
    ("headphone", 916, 112, 1202, 208),
    ("coding",    916, 212, 1202, 290),
    ("pet",       916, 294, 1202, 404),
]


def mask_panel_label(sub: np.ndarray) -> np.ndarray:
    """Detect ONLY the blue rounded label badge in the top-left corner of a panel."""
    r = sub[..., 0].astype(int)
    b = sub[..., 2].astype(int)
    blue = (b > r + 30) & (b > 105) & (r < 150)
    # Use 1px dilation only to bridge white letters inside the badge, then tighten back to actual blue bounds
    lab, _ = nd.label(nd.binary_dilation(blue, iterations=1))
    out = np.zeros(sub.shape[:2], dtype=bool)
    lum = sub[..., 0] * 0.299 + sub[..., 1] * 0.587 + sub[..., 2] * 0.114
    for s in nd.find_objects(lab):
        if s is None:
            continue
        # Shrink back 1px to exact blue-pixel bounding box so adjacent ears (SAD/CRY) are NEVER touched
        r0 = min(sub.shape[0] - 1, s[0].start + 1)
        r1 = max(r0, s[0].stop - 1)
        c0 = min(sub.shape[1] - 1, s[1].start + 1)
        c1 = max(c0, s[1].stop - 1)
        if r0 < 12 and c0 < 18 and (r1 - r0) < 24 and (c1 - c0) > 26:
            # Exact interior of the blue badge (+1px bottom to catch bottom border of badge)
            out[r0:min(sub.shape[0], r1 + 1), c0:c1] = True
            # Only remove light/bluish JPEG halo in a 2px ring outside the badge, NEVER dark outline pixels
            ring = np.zeros(sub.shape[:2], dtype=bool)
            ring[max(0, r0 - 2):min(sub.shape[0], r1 + 3),
                 max(0, c0 - 2):min(sub.shape[1], c1 + 2)] = True
            ring &= ~out
            out |= ring & (lum > 110)
    return out


def extract_panel_frames(img_rgb: np.ndarray, name: str, x0: int, y0: int, x1: int, y1: int):
    sub = img_rgb[y0:y1, x0:x1].copy()
    h, w, _ = sub.shape

    # 1. Remove ONLY the top-left blue label badge
    sub[mask_panel_label(sub)] = BG

    # 2. Pure exterior flood-fill of cream background
    diff = np.abs(sub.astype(float) - BG)
    is_bg_cand = (diff.sum(axis=2) < 48) & (diff.max(axis=2) < 28)
    padded = np.pad(is_bg_cand, 1, mode="constant", constant_values=True)
    lab, _ = nd.label(padded)
    ext_bg = (lab == lab[0, 0])[1:-1, 1:-1]

    fg = ~ext_bg
    # Only 1px edge guard; warn if any sprite still touches panel border!
    fg[:1, :] = False
    fg[-1:, :] = False
    fg[:, :1] = False
    fg[:, -1:] = False
    if fg[1, :].any() or fg[-2, :].any() or fg[:, 1].any() or fg[:, -2].any():
        print(f"  WARNING: {name} touches panel boundary!")

    # Remove tiny JPEG speck noise (< 5 pixels)
    flab, fn = nd.label(fg)
    for i in range(1, fn + 1):
        comp = flab == i
        if comp.sum() < 5:
            fg[comp] = False

    # 3. Split horizontally into individual frames
    col = fg.sum(axis=0) > 0
    if name == "pet":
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

    # 4. Crop each frame: drop tiny non-character slivers (e.g. stray 1px badge lines),
    #    strip ONLY pure cream JPEG bleed (lum > 195), and cleanly darken any remaining
    #    grey anti-alias edge pixel touching a dark outline (ZERO broken ears + ZERO white fringe!).
    frames_rgba = []
    for s0, s1 in big:
        sub_fg = fg[:, s0:s1]
        rows = np.where(sub_fg.any(axis=1))[0]
        if not len(rows) or (rows[-1] - rows[0] + 1) < 20:
            continue
        r0, r1 = int(rows[0]), int(rows[-1]) + 1
        c_rgb = sub[r0:r1, s0:s1].copy()
        c_mask = sub_fg[r0:r1, :].copy()

        rf = c_rgb.astype(float)
        lum = rf[..., 0] * 0.299 + rf[..., 1] * 0.587 + rf[..., 2] * 0.114
        sat = rf.max(axis=2) - rf.min(axis=2)
        b_diff = np.abs(rf - BG).sum(axis=2)

        # Pass 1: strip ONLY unmistakable pale cream bleed (very close to BG, lum > 190).
        # Never eats thin dark/grey outlines or white inner ears (which are behind dark outlines).
        border = c_mask & nd.binary_dilation(~c_mask, iterations=1)
        pale_bleed = border & (b_diff < 75) & (lum > 190) & (sat < 30)
        c_mask[pale_bleed] = False

        # Pass 2: any remaining 1px outer-border pixel that is grey/pale cream AA (lum > 115, low sat)
        # sitting next to a dark outline pixel gets darkened to crisp dark outline instead of deleted!
        # That keeps every ear outline 100% closed while guaranteeing ZERO white fringe on dark screens.
        border2 = c_mask & nd.binary_dilation(~c_mask, iterations=1)
        dark_px = c_mask & (lum < 95)
        near_dark = nd.binary_dilation(dark_px, iterations=1)
        aa_edge = border2 & (lum > 115) & (sat < 32) & near_dark
        c_rgb[aa_edge] = [34, 28, 25]

        # Drop any tiny detached 1-3px specs
        fl2, fn2 = nd.label(c_mask)
        for i in range(1, fn2 + 1):
            comp = fl2 == i
            if comp.sum() < 4:
                c_mask[comp] = False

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


def packbits_encode(flat: np.ndarray) -> list[int]:
    """PackBits RLE:
       b < 128  -> (b + 1) literal bytes follow
       b >= 128 -> repeat next 1 byte (b - 128 + 2) times (2..129)
    """
    out = []
    n = len(flat)
    i = 0
    while i < n:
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

    anims = {}
    for name, x0, y0, x1, y1 in PANELS:
        frames = extract_panel_frames(img_rgb, name, x0, y0, x1, y1)
        anims[name] = frames
        mw = max(f.width for f in frames)
        sc = 2 if mw <= 72 else 1
        print(f"{name:10s}: {len(frames)} frames | native {[f.size for f in frames]} -> TFT {sc}x ({mw*sc}px wide)")

    # ---- 1. Export crisp zero-fringe RGBA sprites for PWA (web/avatar/) & avatar_choices/ ----
    web_dir = ROOT / "web/avatar"
    web_dir.mkdir(exist_ok=True)
    choices_dir = ROOT / "avatar_choices/sprites"
    choices_dir.mkdir(parents=True, exist_ok=True)

    css = ["/* generated by tools/avatar/rebuild.py — do not edit */"]
    for name, frames in anims.items():
        W = max(f.width for f in frames)
        H = max(f.height for f in frames)
        strip = Image.new("RGBA", (W * len(frames), H), (0, 0, 0, 0))
        for i, f in enumerate(frames):
            f.save(choices_dir / f"{name}_{i}.png", optimize=True)
            strip.paste(f, (i * W + (W - f.width) // 2, H - f.height))
        strip.save(web_dir / f"{name}.png", optimize=True)
        css_w = round(W * 0.72)
        css_h = round(H * 0.72)
        css.append(f".av-{name}{{background-image:url({name}.png);--w:{css_w};--h:{css_h};--n:{len(frames)}}}")

        if name == "idle":
            face = frames[0]
            for size in (192, 512):
                icon = Image.new("RGBA", (size, size), (246, 238, 230, 255))
                k = max(1, int(size * 0.85) // max(face.width, face.height))
                big = face.resize((face.width * k, face.height * k), Image.NEAREST)
                icon.alpha_composite(big, ((size - big.width) // 2, (size - big.height) // 2))
                icon.convert("RGB").save(ROOT / f"web/icons/icon-{size}.png", optimize=True)

    (web_dir / "avatar.css").write_text("\n".join(css) + "\n")

    # ---- 2. Shared 255-color palette on exact 1:1 native pixels for M5StickS3 ----
    opaque_pixels = []
    for frames in anims.values():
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

    total_rle = 0
    total_raw = 0
    screen_tiles = []

    for name, frames in anims.items():
        frame_defs = []
        mw = max(f.width for f in frames)
        sc = 2 if mw <= 72 else 1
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
            total_rle += len(rle)
            total_raw += idx.size
            lines.append(f"static const uint8_t AV_{name}_{i}[] = {{{','.join(map(str, rle))}}};")
            frame_defs.append(f"{{{w},{h},{len(rle)},AV_{name}_{i}}}")

            # Simulate exact 135x240 M5StickS3 PET screen for frame 0 (and frame 1 of sleep/pet)
            if i == 0 or (name in ("sleep", "pet") and i == 1):
                bgc = (20, 26, 36) if name == "sleep" else (246, 238, 230)
                scr = np.full((240, 135, 3), bgc, dtype=np.uint8)
                x0 = 67 - (w * sc) // 2
                y0 = 196 - h * sc
                for py in range(h):
                    for px in range(w):
                        c = idx[py, px]
                        if c != 255:
                            v = rgb565[c]
                            rgb = (((v >> 11) & 31) * 255 // 31, ((v >> 5) & 63) * 255 // 63, (v & 31) * 255 // 31)
                            ya, yb = max(0, y0 + py * sc), min(240, y0 + (py + 1) * sc)
                            xa, xb = max(0, x0 + px * sc), min(135, x0 + (px + 1) * sc)
                            if xa < xb and ya < yb:
                                scr[ya:yb, xa:xb] = rgb
                screen_tiles.append(scr)

        lines.append(f"static const AvatarFrame AV_{name}_F[] = {{{','.join(frame_defs)}}};")
        lines.append(f"static const AvatarAnim AV_{name.upper()} = {{{len(frames)}, AV_{name}_F}};")
        lines.append("")

    (ROOT / "src/buddies/avatar_frames.h").write_text("\n".join(lines) + "\n")
    print(f"Device frames: raw={total_raw:,} B -> PackBits={total_rle:,} B ({100*total_rle/total_raw:.1f}%)")

    # Save 135x240 simulated screen grid (7 cols x 2 rows)
    scratch = pathlib.Path("/home/telephix/.gemini/antigravity/brain/cd1b80c7-7acd-4295-9943-c431196c90b1/scratch")
    scratch.mkdir(parents=True, exist_ok=True)
    cols = 7
    rows = (len(screen_tiles) + cols - 1) // cols
    grid = np.full((rows * 246 + 6, cols * 141 + 6, 3), 60, dtype=np.uint8)
    for idx_t, tile in enumerate(screen_tiles):
        r, c = divmod(idx_t, cols)
        grid[r * 246 + 6:r * 246 + 246, c * 141 + 6:c * 141 + 141] = tile
    Image.fromarray(grid).save(scratch / "preview_screen_grid.png")
    print("Saved preview_screen_grid.png")


if __name__ == "__main__":
    main()
