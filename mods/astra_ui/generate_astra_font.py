#!/usr/bin/env python3
"""Rasterize three native 1:1 SF Compact sans-serif fonts for 3-inch camera LCD legibility.

Uses macOS CoreText/CoreGraphics directly via ctypes (no third-party packages required).
Generates:
  - XS (Micro Bold, ~11px cap height): HUD micro-labels, card headers, Fn cell titles
  - MD (UI Semibold, ~14px cap height): Tabs, menu list rows, values, Fn cell readouts
  - LG (Display Bold, ~20px cap height): Live View exposure readouts, timecode, hero card values
Each glyph is converted to an exact pixel-identical maximal rectangle cover
(valid for opaque text colors) to minimize per-frame fillRect calls.
"""
import ctypes
from ctypes import (
    Structure, byref, c_char_p, c_double, c_int, c_size_t, c_uint16, c_uint32, c_void_p,
)
from pathlib import Path

HERE = Path(__file__).resolve().parent
FIRST_CHAR = 33   # '!'
LAST_CHAR = 126   # '~'
CHARS = [chr(c) for c in range(FIRST_CHAR, LAST_CHAR + 1)]

cf = ctypes.CDLL('/System/Library/Frameworks/CoreFoundation.framework/CoreFoundation')
cg = ctypes.CDLL('/System/Library/Frameworks/CoreGraphics.framework/CoreGraphics')
ct = ctypes.CDLL('/System/Library/Frameworks/CoreText.framework/CoreText')


class CGPoint(Structure):
    _fields_ = [('x', c_double), ('y', c_double)]


class CGSize(Structure):
    _fields_ = [('width', c_double), ('height', c_double)]


class CGRect(Structure):
    _fields_ = [('origin', CGPoint), ('size', CGSize)]


cf.CFURLCreateFromFileSystemRepresentation.argtypes = [c_void_p, c_char_p, c_size_t, c_int]
cf.CFURLCreateFromFileSystemRepresentation.restype = c_void_p
cf.CFArrayGetCount.argtypes = [c_void_p]
cf.CFArrayGetCount.restype = c_size_t
cf.CFArrayGetValueAtIndex.argtypes = [c_void_p, c_size_t]
cf.CFArrayGetValueAtIndex.restype = c_void_p
cf.CFStringGetCString.argtypes = [c_void_p, c_char_p, c_size_t, c_uint32]
cf.CFStringGetCString.restype = c_int
cf.CFRelease.argtypes = [c_void_p]

ct.CTFontManagerCreateFontDescriptorsFromURL.argtypes = [c_void_p]
ct.CTFontManagerCreateFontDescriptorsFromURL.restype = c_void_p
ct.CTFontCreateWithFontDescriptor.argtypes = [c_void_p, c_double, c_void_p]
ct.CTFontCreateWithFontDescriptor.restype = c_void_p
ct.CTFontCopyPostScriptName.argtypes = [c_void_p]
ct.CTFontCopyPostScriptName.restype = c_void_p
ct.CTFontGetGlyphsForCharacters.argtypes = [
    c_void_p, ctypes.POINTER(c_uint16), ctypes.POINTER(c_uint16), c_size_t,
]
ct.CTFontGetGlyphsForCharacters.restype = c_int
ct.CTFontGetAdvancesForGlyphs.argtypes = [
    c_void_p, c_int, ctypes.POINTER(c_uint16), ctypes.POINTER(CGSize), c_size_t,
]
ct.CTFontGetAdvancesForGlyphs.restype = c_double
ct.CTFontDrawGlyphs.argtypes = [
    c_void_p, ctypes.POINTER(c_uint16), ctypes.POINTER(CGPoint), c_size_t, c_void_p,
]
ct.CTFontGetCapHeight.argtypes = [c_void_p]
ct.CTFontGetCapHeight.restype = c_double

cg.CGColorSpaceCreateDeviceGray.restype = c_void_p
cg.CGBitmapContextCreate.argtypes = [
    c_void_p, c_size_t, c_size_t, c_size_t, c_size_t, c_void_p, c_uint32,
]
cg.CGBitmapContextCreate.restype = c_void_p
cg.CGContextSetGrayFillColor.argtypes = [c_void_p, c_double, c_double]
cg.CGContextSetAllowsAntialiasing.argtypes = [c_void_p, c_int]
cg.CGContextSetShouldAntialias.argtypes = [c_void_p, c_int]
cg.CGContextSetAllowsFontSmoothing.argtypes = [c_void_p, c_int]
cg.CGContextSetShouldSmoothFonts.argtypes = [c_void_p, c_int]
cg.CGContextFillRect.argtypes = [c_void_p, CGRect]
cg.CGContextRelease.argtypes = [c_void_p]
cg.CGColorSpaceRelease.argtypes = [c_void_p]


def load_font(candidates, size):
    for path, target_ps in candidates:
        if not Path(path).exists():
            continue
        raw = path.encode('utf-8')
        url = cf.CFURLCreateFromFileSystemRepresentation(None, raw, len(raw), 0)
        if not url:
            continue
        arr = ct.CTFontManagerCreateFontDescriptorsFromURL(url)
        cf.CFRelease(url)
        if not arr:
            continue
        n = cf.CFArrayGetCount(arr)
        found = None
        for i in range(n):
            desc = cf.CFArrayGetValueAtIndex(arr, i)
            f = ct.CTFontCreateWithFontDescriptor(desc, size, None)
            ps = ct.CTFontCopyPostScriptName(f)
            buf = ctypes.create_string_buffer(128)
            cf.CFStringGetCString(ps, buf, 128, 0x08000100)
            cf.CFRelease(ps)
            if buf.value.decode() == target_ps:
                found = f
                break
            cf.CFRelease(f)
        cf.CFRelease(arr)
        if found:
            return found, target_ps
    raise RuntimeError(f'No matching system font found among {candidates}')


def raster_char(font, ch, canvas_w, canvas_h, origin_x, baseline_y, thresh, aa_lo=None):
    buf = (ctypes.c_uint8 * (canvas_w * canvas_h))()
    cs = cg.CGColorSpaceCreateDeviceGray()
    ctx = cg.CGBitmapContextCreate(buf, canvas_w, canvas_h, 8, canvas_w, cs, 0)
    cg.CGContextSetGrayFillColor(ctx, 0.0, 1.0)
    cg.CGContextFillRect(ctx, CGRect(CGPoint(0, 0), CGSize(canvas_w, canvas_h)))
    cg.CGContextSetAllowsAntialiasing(ctx, 1)
    cg.CGContextSetShouldAntialias(ctx, 1)
    cg.CGContextSetAllowsFontSmoothing(ctx, 0)
    cg.CGContextSetShouldSmoothFonts(ctx, 0)
    cg.CGContextSetGrayFillColor(ctx, 1.0, 1.0)
    u = c_uint16(ord(ch))
    g = c_uint16(0)
    ct.CTFontGetGlyphsForCharacters(font, byref(u), byref(g), 1)
    adv = CGSize()
    ct.CTFontGetAdvancesForGlyphs(font, 0, byref(g), byref(adv), 1)
    pt = CGPoint(float(origin_x), float(baseline_y))
    ct.CTFontDrawGlyphs(font, byref(g), byref(pt), 1, ctx)
    cg.CGContextRelease(ctx)
    cg.CGColorSpaceRelease(cs)
    grid = [[1 if buf[y * canvas_w + x] >= thresh else 0 for x in range(canvas_w)]
            for y in range(canvas_h)]
    if aa_lo is None:
        aa_grid = [[0] * canvas_w for _ in range(canvas_h)]
    else:
        aa_grid = [[1 if aa_lo <= buf[y * canvas_w + x] < thresh else 0 for x in range(canvas_w)]
                   for y in range(canvas_h)]
    return grid, aa_grid, adv.width


def maximal_rect_cover(grid):
    """Find a compact, exact pixel-identical cover of 1-pixels by rectangles."""
    h, w = len(grid), len(grid[0])
    uncovered = [row[:] for row in grid]
    rects = []
    while True:
        best = None
        best_score = (0, 0)
        heights = [0] * w
        for y in range(h):
            row_g = grid[y]
            for x in range(w):
                heights[x] = heights[x] + 1 if row_g[x] else 0
            for x0 in range(w):
                if heights[x0] == 0:
                    continue
                min_h = heights[x0]
                for x1 in range(x0, w):
                    if heights[x1] == 0:
                        break
                    if heights[x1] < min_h:
                        min_h = heights[x1]
                    y0 = y - min_h + 1
                    cov = 0
                    for yy in range(y0, y + 1):
                        ru = uncovered[yy]
                        for xx in range(x0, x1 + 1):
                            cov += ru[xx]
                    if cov > 0:
                        area = (x1 - x0 + 1) * min_h
                        score = (cov, area)
                        if score > best_score:
                            best_score = score
                            best = (x0, y0, x1 - x0 + 1, min_h)
        if best is None:
            break
        rects.append(best)
        rx, ry, rw, rh = best
        for yy in range(ry, ry + rh):
            ru = uncovered[yy]
            for xx in range(rx, rx + rw):
                ru[xx] = 0
    check = [[0] * w for _ in range(h)]
    for rx, ry, rw, rh in rects:
        for yy in range(ry, ry + rh):
            for xx in range(rx, rx + rw):
                check[yy][xx] = 1
    assert check == grid, 'Rectangle cover mismatch'
    return rects


def build_font(name, candidates, size, thresh, aa_lo=None):
    font, ps_name = load_font(candidates, size)
    canvas_w, canvas_h = 44, 44
    origin_x, baseline_y = 4, 10

    h_grid, _, _ = raster_char(font, 'H', canvas_w, canvas_h, origin_x, baseline_y, thresh, aa_lo)
    h_ys = [y for y in range(canvas_h) if any(h_grid[y])]
    cap_top = min(h_ys)
    cap_bot = max(h_ys)
    cap_height = cap_bot - cap_top + 1

    _, _, space_adv = raster_char(font, ' ', canvas_w, canvas_h, origin_x, baseline_y, thresh, aa_lo)
    digit_advs = []
    digit_ink_widths = []
    for d in '0123456789':
        grid, _, da = raster_char(font, d, canvas_w, canvas_h, origin_x, baseline_y, thresh, aa_lo)
        digit_advs.append(da)
        xs = [x for x in range(canvas_w) if any(grid[y][x] for y in range(canvas_h))]
        digit_ink_widths.append(max(xs)-min(xs)+1 if xs else 0)
    tab_digit_adv = max(int(round(max(digit_advs))), max(digit_ink_widths)+2)

    raw_glyphs = {}
    min_y = cap_top
    for ch in CHARS:
        grid, aa_grid, adv = raster_char(font, ch, canvas_w, canvas_h, origin_x, baseline_y, thresh, aa_lo)
        ys = [y for y in range(canvas_h) if any(grid[y]) or any(aa_grid[y])]
        if ys:
            min_y = min(min_y, min(ys))
        raw_glyphs[ch] = (grid, aa_grid, adv)

    y_origin = min(cap_top, min_y)
    cap_offset = cap_top - y_origin

    widths = []
    offsets = [0]
    rects_packed = []
    max_h = 0

    for ch in CHARS:
        grid, aa_grid, adv = raw_glyphs[ch]
        is_digit = '0' <= ch <= '9'
        int_adv = tab_digit_adv if is_digit else max(3, int(round(adv)))
        if is_digit:
            xs = [x for x in range(canvas_w) if any(grid[y][x] for y in range(canvas_h))]
            if xs:
                gw = max(xs) - min(xs) + 1
                target_left = (int_adv - gw) // 2
                x_shift = min(xs) - target_left
            else:
                x_shift = origin_x
        else:
            x_shift = origin_x
            xs = [x for x in range(canvas_w) if any(grid[y][x] or aa_grid[y][x] for y in range(canvas_h))]
            if xs and min(xs) < x_shift:
                x_shift = min(xs)

        cropped = []
        cropped_aa = []
        for y in range(y_origin, canvas_h):
            row = [grid[y][x] if 0 <= x < canvas_w else 0 for x in range(x_shift, canvas_w)]
            row_aa = [aa_grid[y][x] if 0 <= x < canvas_w else 0 for x in range(x_shift, canvas_w)]
            cropped.append(row)
            cropped_aa.append(row_aa)

        rects = maximal_rect_cover(cropped)
        if aa_lo is not None:
            # Keep every multi-pixel AA run PLUS every 1x1 pixel tucked into a core
            # staircase corner (adjacent to >=2 orthogonal core pixels), eliminating
            # stray edge fuzz while smoothing every diagonal and curve at ~half the rect cost.
            ah, aw = len(cropped_aa), len(cropped_aa[0])
            raw_aa = maximal_rect_cover(cropped_aa)
            aa_rects = []
            for rx, ry, rw, rh in raw_aa:
                if rw * rh >= 2:
                    aa_rects.append((rx, ry, rw, rh))
                else:
                    v_nb = (ry > 0 and cropped[ry - 1][rx]) or (ry + 1 < ah and cropped[ry + 1][rx])
                    h_nb = (rx > 0 and cropped[ry][rx - 1]) or (rx + 1 < aw and cropped[ry][rx + 1])
                    if v_nb and h_nb:
                        aa_rects.append((rx, ry, rw, rh))
            aa_rects.sort(key=lambda r: (r[2] * r[3], r[2] + r[3]), reverse=True)
            aa_rects = aa_rects[:6]
        else:
            aa_rects = []
        for is_aa, rlist in ((0, rects), (1, aa_rects)):
            for rx, ry, rw, rh in rlist:
                if not is_aa and not is_digit and rx + rw > int_adv and ch not in ('/', 'f', 'j', 'y'):
                    int_adv = rx + rw + 1
                if ry + rh > max_h:
                    max_h = ry + rh
                assert 0 <= rx < 64 and 0 <= ry < 64 and 1 <= rw <= 64 and 1 <= rh <= 64
                packed = (rx & 0xff) | ((ry & 0xff) << 8) | ((rw & 0xff) << 16) | ((rh & 0x7f) << 24)
                if is_aa:
                    packed |= 0x80000000
                rects_packed.append(packed)

        widths.append(int_adv)
        offsets.append(len(rects_packed))

    assert len(set(widths[ord(d)-FIRST_CHAR] for d in '0123456789')) == 1
    cf.CFRelease(font)
    w_idx = ord('W') - FIRST_CHAR
    w_rects = offsets[w_idx + 1] - offsets[w_idx]
    z_idx = ord('0') - FIRST_CHAR
    z_rects = offsets[z_idx + 1] - offsets[z_idx]
    print(f'{name}: {ps_name} size={size}pt cap={cap_height}px cap_off={cap_offset}px '
          f'box_h={max_h}px space={int(round(space_adv))}px digit_adv={tab_digit_adv}px '
          f'glyphs={len(CHARS)} rects={len(rects_packed)} (avg {len(rects_packed)/len(CHARS):.1f}, '
          f'W={w_rects}/adv={widths[w_idx]}, 0={z_rects})')
    return {
        'name': name,
        'ps_name': ps_name,
        'cap_height': cap_height,
        'cap_offset': cap_offset,
        'line_height': max_h,
        'space_adv': max(4, int(round(space_adv))),
        'widths': widths,
        'offsets': offsets,
        'rects': rects_packed,
    }


def format_array(c_type, name, values, per_line, fmt=str):
    lines = [f'static const {c_type} {name}[] = {{']
    for i in range(0, len(values), per_line):
        chunk = ', '.join(fmt(v) for v in values[i:i + per_line])
        lines.append(f'    {chunk},')
    lines.append('};')
    return lines


def main():
    candidates = [
        ('/System/Library/Fonts/Supplemental/Arial Rounded Bold.ttf', 'ArialRoundedMTBold'),
        ('/System/Library/Fonts/HelveticaNeue.ttc', 'HelveticaNeue-Bold'),
    ]

    xs = build_font('xs', candidates, size=15.5, thresh=112, aa_lo=None)
    md = build_font('md', candidates, size=22.0, thresh=120, aa_lo=80)
    lg = build_font('lg', candidates, size=26.5, thresh=122, aa_lo=76)

    lines = [
        '/* Generated by generate_astra_font.py via macOS CoreText (3-scale SF Compact RLE). */',
        '#ifndef ASTRA_FONT_H',
        '#define ASTRA_FONT_H',
        '#include <stdint.h>',
        f'#define ASTRA_FONT_FIRST {FIRST_CHAR}u',
        f'#define ASTRA_FONT_COUNT {len(CHARS)}u',
        f'#define ASTRA_XS_CAP_H {xs["cap_height"]}',
        f'#define ASTRA_XS_CAP_OFF {xs["cap_offset"]}',
        f'#define ASTRA_XS_SPACE {xs["space_adv"]}',
        f'#define ASTRA_MD_CAP_H {md["cap_height"]}',
        f'#define ASTRA_MD_CAP_OFF {md["cap_offset"]}',
        f'#define ASTRA_MD_SPACE {md["space_adv"]}',
        f'#define ASTRA_LG_CAP_H {lg["cap_height"]}',
        f'#define ASTRA_LG_CAP_OFF {lg["cap_offset"]}',
        f'#define ASTRA_LG_SPACE {lg["space_adv"]}',
        '',
    ]
    for prefix, f in (('astra_xs', xs), ('astra_md', md), ('astra_lg', lg)):
        lines.extend(format_array('uint8_t', f'{prefix}_adv', f['widths'], 16))
        lines.extend(format_array('uint16_t', f'{prefix}_off', f['offsets'], 16))
        lines.extend(format_array('uint32_t', f'{prefix}_rects', f['rects'], 8, lambda v: f'0x{v:08x}u'))
        lines.append('')
    lines += ['#endif', '']

    out = HERE / 'astra_font.h'
    out.write_text('\n'.join(lines))
    total_rects = len(xs['rects']) + len(md['rects']) + len(lg['rects'])
    total_bytes = total_rects * 4 + (len(CHARS) + 1) * 9
    print(f'Wrote {out.name}: {total_rects} total rects, ~{total_bytes} bytes ROM data')


if __name__ == '__main__':
    main()
