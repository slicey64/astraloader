#!/usr/bin/env python3
"""Audit known FW 4.04 physical write tables and explicit ownership guards offline."""
import itertools
import re
from pathlib import Path
from tools.opengate import og_footprints as f

SRC = Path(__file__).resolve().parent / "src"


def table(name, array):
    text = (SRC / name).read_text().split(array, 1)[1].split("};", 1)[0]
    rows = re.findall(r"\{\s*0x([0-9a-f]+)u,\s*(\d+)u,\s*(\d+)u", text)
    assert rows, array
    return [(int(va, 16) - f.PA_DELTA, int(size)) for va, _, size in rows]


def main():
    mods = {name: f.bytes_of(blocks) for name, (blocks, _) in f.other_mods().items()
            if "guard check" not in name and "Cinema HUD" not in name}
    mods["XavcSI"] = f.bytes_of(table("xavc_si/xavc_si_table.h", "XSI_BLK["))
    ccnr = (SRC / "cine_clean_nr/ccnr_table.h").read_text().split("CCNR_GOT[", 1)[1].split("};", 1)[0]
    got = re.findall(r"\{\s*0x([0-9a-f]+)u,\s*0x[0-9a-f]+u,\s*0x[0-9a-f]+u\s*\}", ccnr)
    assert len(got) == 41
    mods["CineCleanNR"] = f.bytes_of([(0x04833000, 0x1000), (0x04340d14, 1)]
                                        + [(int(va, 16) - f.PA_DELTA, 4) for va in got])
    units, _ = f.og_tables()
    mods["OpenGate7M3"] = f.bytes_of([(u["pa"], u["width"]) for u in units])
    # The complete mapped window is a conservative superset of the writable LUT/matrix data.
    mods["FalseColor"] = f.bytes_of([(0x0462b000, 0x8000), (0x04653192, 1)])
    expected = {
        frozenset(("Pro 422 Advanced", "6K 24p/30p")): 54,
        frozenset(("Pro 422 Advanced", "XavcSI")): 108,
        frozenset(("6K 24p/30p", "XavcSI")): 54,
    }
    # Check that the corresponding ownership checks remain present in the sources.
    guards = {
        "Pro 422 Advanced": ("pro_422_advanced/pro_422_advanced.c", ("SIXK_STOCK", "XSI_STOCK", "p4a_6k_on", "p4a_xsi_on")),
        "6K 24p/30p": ("sixk_2430/sixk_2430.c", ("P422_SIG_STOCK", "XSI_GOP_STOCK", "hd_blk_is_valid_xsi")),
        "XavcSI": ("xavc_si/xavc_si.c", ("SIXK_STOCK", "sixk_on", "xsi_p422_on", "own_next")),
    }
    for name, (path, tokens) in guards.items():
        source = (SRC / path).read_text()
        assert all(token in source for token in tokens), name
    observed = {}
    for (a, aa), (b, bb) in itertools.combinations(mods.items(), 2):
        overlap = aa & bb
        if overlap:
            key = frozenset((a, b))
            observed[key] = len(overlap)
            assert expected.get(key) == len(overlap), (a, b, len(overlap), f.ranges(overlap))
            print(f"GUARDED {a} / {b}: {len(overlap)} shared bytes")
    assert observed == expected, (observed, expected)
    print(f"PASS {len(mods)} physical footprint sets, 0 unclassified overlaps")
    print("Shared codec table bytes use the existing stock/signature and ownership coordination checks.")
    print("Scope: static source tables, conservative mapped ranges, all Open Gate units; runtime addresses and hardware remain unverified.")


if __name__ == "__main__":
    main()
