#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Build and pack BracketLab.mod (hookless SMOD v2, RLC1, zero VFP/NEON) for Sony A7 III FW 4.04."""
import pathlib
import sys

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent / "cinema_common"))
import lab_kit_build

SETTINGS = [
    "Mode:0:HDR Bracket|Intervalometer|Self-Timer",
    "Button:0:C1|C2|C3|Trash",
    "Shots:0:3|5|7|10|30|Unlimited",
    "EV Step:1:1.0 EV|1.5 EV|2.0 EV|3.0 EV",
    "Interval:1:2s|5s|10s|30s|60s",
    "Delay:0:Off|2s|5s|10s",
]

if __name__ == "__main__":
    lab_kit_build.build(
        "Bracket Lab",
        "BracketLab",
        HERE / "bracket_lab.c",
        SETTINGS,
        uses=("CAMERA",),
        my=48,
    )
