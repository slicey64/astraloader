"""Read a mod's one-line banner back as text in its Unicorn test (test helper, no camera code).

The 5x7 glyphs are taken from the mod's own C source (glyph5x7), so a wrong or cut-off message fails the test.
"""
import re

BANNER = (30, 38, 580, 28)          # x, y, w, h: the same in every mod that draws one


def glyphs(csrc):
    """{5 column bytes: character} from the C source's glyph5x7()."""
    body = csrc.read_text().split("*glyph5x7(char c)", 1)[1].split("\n}\n", 1)[0]
    rows = {n: bytes(int(x, 16) for x in v.split(",")) for n, v in
            re.findall(r"(g_\w+)\[5\]\s*=\s*\{([^}]*)\}", body)}
    out = {rows[n]: c for c, n in re.findall(r"if \(c == '(.)'\) return (g_\w+);", body)}
    for name, first in (("g_digits", "0"), ("g_alpha", "A")):
        tab = re.search(name + r"\[\d+\]\[5\]\s*=\s*\{(.*?)\};", body, re.S).group(1)
        for i, v in enumerate(re.findall(r"\{([^}]*)\}", tab)):
            out[bytes(int(x, 16) for x in v.split(","))] = chr(ord(first) + i)
    out[bytes(5)] = " "
    return out


def read(lit, table):
    """The banner's text. lit(x, y) = is this pixel part of a letter? None = no text that explains every pixel."""
    bx, by, bw, bh = BANNER
    dots = {(x, y) for y in range(by + 1, by + bh - 1) for x in range(bx + 1, bx + bw - 1) if lit(x, y)}
    for n in range(48, 0, -1):
        sx, sy, text, seen = bx + (bw - 12 * n) // 2, by + 7, "", set()
        for i in range(n):
            x0 = sx + 12 * i
            cols = bytes(sum(((x0 + 2 * cx, sy + 2 * ry) in dots) << ry for ry in range(7)) for cx in range(5))
            if cols not in table:
                break
            seen |= {(x0 + 2 * cx + a, sy + 2 * ry + b) for cx in range(5) for ry in range(7) if cols[cx] >> ry & 1
                     for a in (0, 1) for b in (0, 1)}
            text += table[cols]
        else:
            if seen == dots and text.strip() == text:
                return text
    return None
