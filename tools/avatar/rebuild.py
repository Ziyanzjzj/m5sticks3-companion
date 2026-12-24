#!/usr/bin/env python3
"""Rebuild ultra-sharp 1:1 HD avatar sprites from tools/avatar/hd/col{1,2,3}.jpg.

Pipeline:
  1. Split each HD column sheet cleanly into its 4 animation rows using horizontal
     blank-space projection, and each row into its exact frames using vertical projection.
  2. Pure exterior flood-fill removes the flat warm-cream background with ZERO holes in
     white ears, white puppies, tails, or skin, then strips pale cream AA bleed and
     darkens outer grey AA edges so there is ZERO white fringe on dark or light themes.
  3. Export Retina-HD full-RGBA PNG strips to web/avatar/*.png (+ avatar_choices/sprites/).
  4. Super-sample down from ~200x240 HD to exact 1:1 native M5StickS3 (135x240 TFT)
     pixels (max 128px wide, ~130px tall), quantize to 255 colors, and PackBits-RLE
     encode into src/buddies/avatar_frames.h.

Run from repo root:
    python3 tools/avatar/rebuild.py
"""
import pathlib
import numpy as np
from PIL import Image
from scipy import ndimage as nd

ROOT = pathlib.Path(__file__).resolve().parents[2]
HD_DIR = ROOT / "tools/avatar/hd"

# (sheet_file, [(anim_name, expected_frames, target_dev_max_w, target_dev_max_h, css_target_h), ...])
SHEETS = [
    ("col1.jpg", [
        ("idle",      3, 122, 136, 52),
        ("walk",      3, 122, 132, 50),
        ("happy",     3, 126, 134, 50),
        ("sad",       3, 122, 134, 50),
    ]),
    ("col2.jpg", [
        ("sleep",     3, 128, 126, 50),
        ("angry",     3, 124, 134, 50),
        ("eat",       3, 124, 134, 50),
        ("wag",       3, 126, 134, 50),
    ]),
    ("col3.jpg", [
        ("sit",       3, 124, 134, 50),
        ("headphone", 3, 128, 134, 50),
        ("coding",    3, 128, 130, 50),
        ("pet",       3, 126, 134, 50),
    ]),
    ("col4.jpg", [
        ("work",      3, 124, 132, 50),
        ("game",      3, 126, 132, 50),
        (None,        3, 128, 134, 50),  # old shower replaced by tired in col6.jpg
        ("movie",     3, 124, 134, 50),
    ]),
    ("col5.jpg", [
        ("workout",   3, 128, 132, 50),
        ("drink",     3, 122, 134, 50),
        ("hug",       3, 128, 132, 50),
    ]),
    ("col6.jpg", [
        ("xmas",      3, 130, 136, 52),
        ("tired",     3, 124, 134, 50),
        ("drive",     3, 126, 134, 50),
        ("hungry",    3, 124, 134, 50),
    ]),
]


def detect_bg(arr: np.ndarray) -> np.ndarray:
    """Estimate flat cream background RGB from the 4 corners of the HD sheet."""
    corners = np.concatenate([
        arr[:20, :20].reshape(-1, 3),
        arr[:20, -20:].reshape(-1, 3),
        arr[-20:, :20].reshape(-1, 3),
        arr[-20:, -20:].reshape(-1, 3),
    ], axis=0)
    return np.median(corners, axis=0).astype(float)


def segment_foreground(arr: np.ndarray, bg: np.ndarray) -> np.ndarray:
    """Exterior flood-fill of the flat cream background with 1px gap sealing for white tails."""
    diff = np.abs(arr.astype(float) - bg)
    is_bg = (diff.sum(axis=2) < 24) & (diff.max(axis=2) < 14)
    raw_fg = ~is_bg
    # 1px closing + fill_holes seals tiny 1px breaks in thin tail outlines without bloating outer silhouette
    sealed = nd.binary_fill_holes(nd.binary_dilation(raw_fg, iterations=1))
    fg = nd.binary_erosion(sealed, iterations=1) | raw_fg
    # Remove tiny isolated specks (< 12 px at HD scale)
    fl, fn = nd.label(fg)
    for i in range(1, fn + 1):
        comp = fl == i
        if comp.sum() < 12:
            fg[comp] = False
    return fg


def split_1d(proj: np.ndarray, bridge: int = 4) -> list[list[int]]:
    segs = []
    n = len(proj)
    i = 0
    while i < n:
        if proj[i]:
            s = i
            while i < n and proj[i:i + bridge].any():
                i += 1
            segs.append([s, i])
        i += 1
    return segs


def split_row_frames(row_fg: np.ndarray, name: str, expected: int) -> list[list[int]]:
    w = row_fg.shape[1]
    col = row_fg.sum(axis=0) > 0
    segs = split_1d(col, bridge=4)
    # Character bodies are much wider than sparkles/notes/hearts/speech bubbles
    min_body = max(60, w // (expected * 3))
    big = [s for s in segs if s[1] - s[0] >= min_body]
    small = [s for s in segs if s[1] - s[0] < min_body]
    # If somehow more than expected big segments (e.g. wide speech bubble), keep widest `expected`
    if len(big) > expected:
        big_sorted = sorted(big, key=lambda s: s[1] - s[0], reverse=True)
        extra = big_sorted[expected:]
        big = sorted(big_sorted[:expected], key=lambda s: s[0])
        small.extend(extra)
    for s in small:
        j = min(range(len(big)), key=lambda k: min(abs(big[k][0] - s[1]), abs(s[0] - big[k][1])))
        big[j] = [min(big[j][0], s[0]), max(big[j][1], s[1])]
    return big


def clean_hd_frame(sub_rgb: np.ndarray, sub_fg: np.ndarray, bg: np.ndarray) -> Image.Image:
    """Clean outer cream bleed while preserving 100% of dark outlines & bright effects."""
    c_rgb = sub_rgb.copy()
    c_mask = sub_fg.copy()

    rf = c_rgb.astype(float)
    lum = rf[..., 0] * 0.299 + rf[..., 1] * 0.587 + rf[..., 2] * 0.114
    sat = rf.max(axis=2) - rf.min(axis=2)
    b_diff = np.abs(rf - bg).sum(axis=2)

    # Strip ONLY unmistakable pale cream JPEG bleed (2px max at HD scale)
    for _ in range(2):
        border = c_mask & nd.binary_dilation(~c_mask, iterations=1)
        bleed = border & (b_diff < 85) & (lum > 188) & (sat < 30)
        if not bleed.any():
            break
        c_mask[bleed] = False

    # Darken any remaining 1px grey AA edge adjacent to a dark outline -> crisp dark edge, ZERO white fringe
    border2 = c_mask & nd.binary_dilation(~c_mask, iterations=1)
    dark_px = c_mask & (lum < 95)
    near_dark = nd.binary_dilation(dark_px, iterations=2)
    aa_edge = border2 & (lum > 110) & (sat < 32) & near_dark
    c_rgb[aa_edge] = [28, 22, 20]

    # Drop stray tiny specks (< 10 px at HD scale)
    fl, fn = nd.label(c_mask)
    for i in range(1, fn + 1):
        comp = fl == i
        if comp.sum() < 10:
            c_mask[comp] = False

    ys, xs = np.where(c_mask)
    r0, r1 = int(ys.min()), int(ys.max()) + 1
    c0, c1 = int(xs.min()), int(xs.max()) + 1
    rgba = np.zeros((r1 - r0, c1 - c0, 4), dtype=np.uint8)
    rgba[..., :3] = c_rgb[r0:r1, c0:c1]
    rgba[..., 3] = np.where(c_mask[r0:r1, c0:c1], 255, 0)
    return Image.fromarray(rgba, "RGBA")


def downsample_crisp(f: Image.Image, scale: float, hard_alpha: bool = True) -> Image.Image:
    """Premultiplied-alpha Lanczos downsample from HD -> target size (super-sampled, zero halo!)."""
    nw = max(1, round(f.width * scale))
    nh = max(1, round(f.height * scale))
    arr = np.array(f, dtype=np.float32)
    a = arr[..., 3:4] / 255.0
    pm = np.concatenate([arr[..., :3] * a, arr[..., 3:4]], axis=2)
    im_pm = Image.fromarray(np.clip(pm, 0, 255).astype(np.uint8), "RGBA")
    res = np.array(im_pm.resize((nw, nh), Image.LANCZOS), dtype=np.float32)
    alpha = res[..., 3]
    if hard_alpha:
        keep = alpha >= 120
        rgba = np.zeros((nh, nw, 4), dtype=np.uint8)
        aa = np.maximum(alpha[keep, None], 1.0) / 255.0
        rgba[keep, :3] = np.clip(res[keep, :3] / aa, 0, 255).astype(np.uint8)
        rgba[keep, 3] = 255
        # Guarantee zero light-grey AA pixel on outer edge after downsample
        rf = rgba[..., :3].astype(float)
        lum = rf[..., 0] * 0.299 + rf[..., 1] * 0.587 + rf[..., 2] * 0.114
        sat = rf.max(axis=2) - rf.min(axis=2)
        border = keep & nd.binary_dilation(~keep, iterations=1)
        dark_px = keep & (lum < 95)
        aa_out = border & (lum > 115) & (sat < 30) & nd.binary_dilation(dark_px, iterations=1)
        rgba[aa_out, :3] = [28, 22, 20]
    else:
        rgba = np.zeros((nh, nw, 4), dtype=np.uint8)
        keep = alpha > 8
        aa = np.maximum(alpha[keep, None], 1.0) / 255.0
        rgba[keep, :3] = np.clip(res[keep, :3] / aa, 0, 255).astype(np.uint8)
        rgba[keep, 3] = np.clip(alpha[keep], 0, 255).astype(np.uint8)
    return Image.fromarray(rgba, "RGBA")


def packbits_encode(flat: np.ndarray) -> list[int]:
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
    hd_anims = {}
    dev_anims = {}
    web_anims = {}
    css_meta = {}

    for sheet_name, specs in SHEETS:
        arr = np.array(Image.open(HD_DIR / sheet_name).convert("RGB"))
        bg = detect_bg(arr)
        fg = segment_foreground(arr, bg)

        # Split sheet vertically into 4 animation rows
        row_proj = fg.sum(axis=1) > 0
        row_segs = [s for s in split_1d(row_proj, bridge=12) if s[1] - s[0] > 60]
        assert len(row_segs) == len(specs), f"{sheet_name}: expected {len(specs)} rows, got {len(row_segs)} ({row_segs})"

        for (ry0, ry1), (name, expected, max_w, max_h, css_h) in zip(row_segs, specs):
            if name is None:
                continue
            row_fg = fg[ry0:ry1, :]
            col_segs = split_row_frames(row_fg, name, expected)
            assert len(col_segs) == expected, f"{name}: expected {expected} frames, got {len(col_segs)} ({col_segs})"

            frames_hd = []
            for cx0, cx1 in col_segs:
                sub_fg = row_fg[:, cx0:cx1]
                ys = np.where(sub_fg.any(axis=1))[0]
                r0, r1 = int(ys[0]), int(ys[-1]) + 1
                frames_hd.append(clean_hd_frame(arr[ry0 + r0:ry0 + r1, cx0:cx1], sub_fg[r0:r1, :], bg))

            hd_anims[name] = frames_hd
            mw = max(f.width for f in frames_hd)
            mh = max(f.height for f in frames_hd)

            # Uniform super-sampled scale for M5StickS3 (1:1 native TFT pixels)
            s_dev = min(max_w / mw, max_h / mh)
            dev_anims[name] = [downsample_crisp(f, s_dev, hard_alpha=True) for f in frames_hd]

            # Uniform Retina-HD scale for PWA (~3x CSS height for ultra-sharp Retina phones)
            s_web = min(1.0, (css_h * 3.0) / mh)
            web_anims[name] = [downsample_crisp(f, s_web, hard_alpha=False) for f in frames_hd]
            css_w = round(mw * (css_h / mh))
            css_meta[name] = (css_w, css_h, len(frames_hd))

            print(f"{name:10s}: {len(frames_hd)} frames | HD {mw}x{mh} -> dev {[f.size for f in dev_anims[name]]} | web {web_anims[name][0].size}")

    # ---- 1. Export single Retina-HD WebP sprite sheet for PWA (1 HTTP request!) & avatar_choices/ ----
    web_dir = ROOT / "web/avatar"
    web_dir.mkdir(exist_ok=True)
    choices_dir = ROOT / "avatar_choices/sprites"
    choices_dir.mkdir(parents=True, exist_ok=True)

    # Uniform 3x Retina cell size: 52x50 CSS px -> 156x150 px per frame, 3 cols x 19 rows
    CELL_W, CELL_H = 156, 150
    CSS_CW, CSS_CH = 52, 50
    names = list(web_anims.keys())
    max_n = max(len(web_anims[n]) for n in names)
    sheet = Image.new("RGBA", (CELL_W * max_n, CELL_H * len(names)), (0, 0, 0, 0))

    css = [
        "/* generated by tools/avatar/rebuild.py (HD single WebP sheet) — do not edit */",
        f".av{{background-image:url(sheet.webp?v=17);background-size:{max_n*100}% {len(names)*100}%;--cw:{CSS_CW};--ch:{CSS_CH};--rows:{len(names)};--n:{max_n}}}",
    ]
    for row_idx, name in enumerate(names):
        frames = web_anims[name]
        for i, f in enumerate(frames):
            f.save(choices_dir / f"{name}_{i}.png", optimize=True)
            # Fit inside CELL_W x CELL_H bottom-centered
            if f.width > CELL_W or f.height > CELL_H:
                sc = min(CELL_W / f.width, CELL_H / f.height)
                f = downsample_crisp(f, sc, hard_alpha=False)
            sheet.paste(f, (i * CELL_W + (CELL_W - f.width) // 2, row_idx * CELL_H + (CELL_H - f.height)))
        css.append(f".av-{name}{{--row:{row_idx}}}")

        if name == "idle":
            face = hd_anims["idle"][0]
            for size in (192, 512):
                icon = Image.new("RGBA", (size, size), (246, 238, 230, 255))
                s = (size * 0.86) / max(face.width, face.height)
                big = downsample_crisp(face, s, hard_alpha=False) if s < 1.0 else face.resize(
                    (round(face.width * s), round(face.height * s)), Image.LANCZOS)
                icon.alpha_composite(big, ((size - big.width) // 2, (size - big.height) // 2))
                icon.convert("RGB").save(ROOT / f"web/icons/icon-{size}.png", optimize=True)

    sheet.save(web_dir / "sheet.webp", "WEBP", quality=88, method=6)
    (web_dir / "avatar.css").write_text("\n".join(css) + "\n")

    # ---- 2. Shared 255-color palette on 1:1 native TFT device frames ----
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
        "// Generated by tools/avatar/rebuild.py (HD 1:1 TFT) -- do not edit.",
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
    audit_rows_l = []
    audit_rows_d = []

    for name, frames in dev_anims.items():
        frame_defs = []
        row_l = []
        row_d = []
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

            # Reconstruct exact RGB565 output for audit & simulated 135x240 screen
            rec_l = np.full((h, w, 3), [246, 238, 230], dtype=np.uint8)
            rec_d = np.full((h, w, 3), [20, 26, 36], dtype=np.uint8)
            for py in range(h):
                for px in range(w):
                    c = idx[py, px]
                    if c != 255:
                        v = rgb565[c]
                        rgb = (((v >> 11) & 31) * 255 // 31, ((v >> 5) & 63) * 255 // 63, (v & 31) * 255 // 31)
                        rec_l[py, px] = rgb
                        rec_d[py, px] = rgb
            row_l.append(rec_l)
            row_d.append(rec_d)

            if i == 0 or (name in ("sleep", "pet") and i == 1):
                bgc = (20, 26, 36) if name == "sleep" else (246, 238, 230)
                scr = np.full((240, 135, 3), bgc, dtype=np.uint8)
                x0 = 67 - w // 2
                y0 = 196 - h
                xa, xb = max(0, x0), min(135, x0 + w)
                ya, yb = max(0, y0), min(240, y0 + h)
                src_rec = rec_d if name == "sleep" else rec_l
                scr[ya:yb, xa:xb] = src_rec[ya - y0:yb - y0, xa - x0:xb - x0]
                screen_tiles.append(scr)

        lines.append(f"static const AvatarFrame AV_{name}_F[] = {{{','.join(frame_defs)}}};")
        lines.append(f"static const AvatarAnim AV_{name.upper()} = {{{len(frames)}, AV_{name}_F}};")
        lines.append("")

        for target, imgs, bgc in [(audit_rows_l, row_l, (246, 238, 230)), (audit_rows_d, row_d, (20, 26, 36))]:
            rh = max(im.shape[0] for im in imgs) + 6
            rw = sum(im.shape[1] + 6 for im in imgs) + 6
            cv = np.full((rh, rw, 3), bgc, dtype=np.uint8)
            cx = 6
            for im in imgs:
                cv[rh - 3 - im.shape[0]:rh - 3, cx:cx + im.shape[1]] = im
                cx += im.shape[1] + 6
            target.append(cv)

    (ROOT / "src/buddies/avatar_frames.h").write_text("\n".join(lines) + "\n")
    print(f"Device frames (1:1 HD TFT): raw={total_raw:,} B -> PackBits={total_rle:,} B ({100*total_rle/total_raw:.1f}%)")

    scratch = pathlib.Path("/home/telephix/.gemini/antigravity/brain/833307c2-45bd-49a6-9872-ff4211c4681c/scratch")
    scratch.mkdir(parents=True, exist_ok=True)
    cols = 7
    rows = (len(screen_tiles) + cols - 1) // cols
    grid = np.full((rows * 246 + 6, cols * 141 + 6, 3), 60, dtype=np.uint8)
    for idx_t, tile in enumerate(screen_tiles):
        r, c = divmod(idx_t, cols)
        grid[r * 246 + 6:r * 246 + 246, c * 141 + 6:c * 141 + 141] = tile
    Image.fromarray(grid).save(scratch / "hd_screen_grid.png")

    for fname, rlist, bgc in [("hd_audit_light.png", audit_rows_l, (246, 238, 230)),
                              ("hd_audit_dark.png", audit_rows_d, (20, 26, 36))]:
        W = max(r.shape[1] for r in rlist)
        H = sum(r.shape[0] + 4 for r in rlist)
        sh = np.full((H, W, 3), bgc, dtype=np.uint8)
        y = 0
        for r in rlist:
            sh[y:y + r.shape[0], :r.shape[1]] = r
            y += r.shape[0] + 4
        Image.fromarray(sh).save(scratch / fname)
    print("Saved HD screen grid & audit sheets")


if __name__ == "__main__":
    main()
