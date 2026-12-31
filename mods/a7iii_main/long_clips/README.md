# Long Clips

Sony stops every movie after 29 minutes 50 seconds. With this mod ON a clip can run for 1, 2 or 13 hours. 13 hours is what Sony itself uses for "no limit".

**It has not run on a real camera yet.** It is tested with the camera's own recorder code on a computer: Sony's one place that sets this limit gets the longer time instead of 29:50, and exactly 29:50 again after OFF.

## Use

1. MENU, **MODS**, **Long Clips**, centre button, **Mod Status: ON**. On the same page: longest clip 1 hour, **2 hours** or 13 hours.
2. Film as usual.

## First test

Use a card with enough room (100 Mbps needs about 45 GB per hour) and a full battery or USB power. Record something unimportant for 35 minutes, stop, and play the end of the clip on the computer. Only film anything important with it after that worked.

## Good to know

- **Heat:** the camera's own heat warning and heat switch-off stay as they are. In 4K it may stop earlier because of that. MENU > Setup > Auto Pwr OFF Temp. > High helps.
- Clips over 4 GB need an SDXC card (64 GB or more, exFAT).
- Slow & Quick Motion has limits of its own, which stay as they are.
- Sony's setting for the limit is not changed. After OFF, or with the battery out, everything is as before.

## How it works

One hook at `libmpr.so` +0x504418, the function that sets the limit of a clip (hour, minute, second). It changes exactly 0:29:50 into the chosen time and passes everything else as it is. `test_long_clips_unicorn.py` runs Sony's function with the hook in place.

Build: `BIONZ_ROOT=... MLV2_ROOT=... python3 build_long_clips.py`.

GPL-3.0-only: it is built with helper files of Abet Llacer (`cinema_common`, from github.com/abetllacer/a7iii-mods-private).
