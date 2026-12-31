#!/usr/bin/env python3
"""Generate 4 customizable pixel-art Tamagotchi species (2 frames each) + 4 hats.
Each sprite is 16x16 art pre-baked as horizontal runs rendered at 4x4 px blocks
(64x64 px hero size) using only ~30-55 fillRect calls per frame!
Color codes in runs (bits 24..27):
  0 = dark outline, 1 = primary body, 2 = body shade, 3 = body highlight / belly,
  4 = eye dark, 5 = eye white / gleam, 6 = cheek / accent pink-gold.
"""
from pathlib import Path

# 4 species x 2 frames (16x16 grid; '.' = transparent)
SPECIES = {
    "cat": [
        [
            "................",
            "..##........##..",
            ".#++#......#++#.",
            ".#+h+#....#+h+#.",
            ".#++++####++++#.",
            ".#++++++++++++#.",
            "#++eW++++++eW++#",
            "#++ee++++++ee++#",
            "#+c+++####+++c+#",
            ".#+++++cc+++++#.",
            "..#++hhhhhh++#..",
            "..#++hhhhhh++#..",
            "..#--++++++--#..",
            "...#--####--#...",
            "...###....###...",
            "................",
        ],
        [
            "................",
            "................",
            "..##........##..",
            ".#++#......#++#.",
            ".#+h+#....#+h+#.",
            ".#++++####++++#.",
            "#++++++++++++++#",
            "#+ee++++++++ee+#",
            "#+c++#++++#++c+#",
            ".#++++####++++#.",
            "..#++hhhhhh++#..",
            "..#--hhhhhh--#..",
            "...#--++++--#...",
            "...###....###...",
            "................",
            "................",
        ],
    ],
    "robo": [
        [
            ".......##.......",
            "......#cc#......",
            ".......##.......",
            "...##########...",
            "..#hhhhhhhhhh#..",
            "..#++++++++++#..",
            ".##+#eeeeee#+##.",
            ".#-#+eW++eW+#-#.",
            ".#-#+eeeeee+#-#.",
            ".##+#++++++#+##.",
            "..#--#cccc#--#..",
            "..#--#hhhh#--#..",
            "..#----------#..",
            "...###....###...",
            "...#-#....#-#...",
            "................",
        ],
        [
            "................",
            ".......##.......",
            "......#WW#......",
            ".......##.......",
            "...##########...",
            "..#hhhhhhhhhh#..",
            "..#++++++++++#..",
            ".##+#eeeeee#+##.",
            ".#-#+eW++eW+#-#.",
            ".#-#+eeeeee+#-#.",
            ".##+#++++++#+##.",
            "..#--#WWWW#--#..",
            "..#----------#..",
            "...###....###...",
            "................",
            "................",
        ],
    ],
    "dino": [
        [
            ".....######.....",
            "....#++++++#....",
            "...#++h++h++#...",
            "..#+++eW+++++#..",
            "..#+++ee+++++#..",
            "..#++++++++++#..",
            "..#++++++####...",
            ".#c#++++#.......",
            "..##++++++##....",
            ".#c#+++++hhh#...",
            "..##+++++hhh##..",
            "...#--+++hhh#...",
            "...#----+++-#...",
            "....###..###....",
            "....#-#..#-#....",
            "................",
        ],
        [
            "................",
            ".....######.....",
            "....#++++++#....",
            "...#++h++h++#...",
            "..#+++eW+++++#..",
            "..#+++ee+++++#..",
            "..#++++++++++#..",
            "..#++++++####...",
            ".#c#++++#.......",
            "..##++++++##....",
            ".#c#+++++hhh#...",
            "..##--+++hhh#...",
            "...#----+++-#...",
            "....###..###....",
            "................",
            "................",
        ],
    ],
    "ghost": [
        [
            "....########....",
            "...#hhhhhhhh#...",
            "..#hh++++++hh#..",
            ".#h++++++++++h#.",
            ".#++eW++++eW++#.",
            ".#++ee++++ee++#.",
            ".#+c++++++++c+#.",
            ".#++++++++++++#.",
            ".#++--------++#.",
            ".#++++++++++++#.",
            ".#++++----++++#.",
            ".#--++++++++--#.",
            ".#--#++##++#--#.",
            "..##.##..##.##..",
            "................",
            "................",
        ],
        [
            "................",
            "....########....",
            "...#hhhhhhhh#...",
            "..#hh++++++hh#..",
            ".#h++++++++++h#.",
            ".#++eW++++eW++#.",
            ".#++ee++++ee++#.",
            ".#+c++++++++c+#.",
            ".#++++++++++++#.",
            ".#++++++++++++#.",
            ".#--++++++++--#.",
            ".#--#++##++#--#.",
            "..##.##..##.##..",
            "................",
            "................",
            "................",
        ],
    ],
}

# 4 accessories/hats (16x16 aligned over pet head; indices 1..4, 0 = None)
# Color codes: 0 = dark outline, 1 = gold/primary, 2 = accent red/coral, 3 = white shine
HATS = {
    "crown": [
        "....#..##..#....",
        "....#+#++#+#....",
        "....#++++++#....",
        "....#c+W++c#....",
        "....########....",
    ],
    "cap": [
        "....########....",
        "...#cccccccc#...",
        "..#ccWccccccc#..",
        "..#############.",
        "................",
    ],
    "shades": [
        "................",
        "................",
        "................",
        "................",
        "................",
        "..############..",
        ".##0W00##0W00##.",
        "..#####..#####..",
    ],
    "bow": [
        "....##....##....",
        "...#cc####cc#...",
        "...#cWccccWc#...",
        "....##cccc##....",
        "......####......",
    ],
}

PET_MAP = {'#': 0, '+': 1, '-': 2, 'h': 3, 'e': 4, 'W': 5, 'c': 6}
HAT_MAP = {'#': 0, '0': 0, '+': 1, 'c': 2, 'W': 3}


def encode_grid(rows, cmap):
    runs = []
    for y, row in enumerate(rows):
        assert len(row) == 16, f"row len {len(row)}"
        x = 0
        while x < 16:
            ch = row[x]
            end = x + 1
            while end < 16 and row[end] == ch:
                end += 1
            if ch != '.':
                col = cmap[ch]
                runs.append(x | (y << 8) | ((end - x) << 16) | (col << 24))
            x = end
    return runs


def main():
    pet_runs, pet_offsets = [], [0]
    for name in ("cat", "robo", "dino", "ghost"):
        for frame in SPECIES[name]:
            r = encode_grid(frame, PET_MAP)
            pet_runs.extend(r)
            pet_offsets.append(len(pet_runs))
            print(f"pet {name}: {len(r)} rects")

    hat_runs, hat_offsets = [], [0]
    for name in ("crown", "cap", "shades", "bow"):
        r = encode_grid(HATS[name], HAT_MAP)
        hat_runs.extend(r)
        hat_offsets.append(len(hat_runs))
        print(f"hat {name}: {len(r)} rects")

    lines = [
        '/* Generated by generate_astra_pet.py: 4 species x 2 frames + 4 hats (16x16 @ 4x4 = 64x64px). */',
        '#ifndef ASTRA_PET_SPRITE_H',
        '#define ASTRA_PET_SPRITE_H',
        '#include <stdint.h>',
        '#define ASTRA_PET_SPECIES_COUNT 4u',
        '#define ASTRA_PET_COLORS_COUNT  5u',
        '#define ASTRA_PET_HATS_COUNT    5u',
        f'static const uint16_t pet_offsets[{len(pet_offsets)}] = {{{",".join(map(str, pet_offsets))}}};',
        'static const uint32_t pet_runs[] = {',
    ]
    for i in range(0, len(pet_runs), 6):
        lines.append('    ' + ','.join(f'0x{x:08x}u' for x in pet_runs[i:i+6]) + ',')
    lines += [
        '};',
        f'static const uint16_t hat_offsets[{len(hat_offsets)}] = {{{",".join(map(str, hat_offsets))}}};',
        'static const uint32_t hat_runs[] = {',
    ]
    for i in range(0, len(hat_runs), 6):
        lines.append('    ' + ','.join(f'0x{x:08x}u' for x in hat_runs[i:i+6]) + ',')
    lines += ['};', '#endif', '']
    Path(__file__).with_name('astra_pet_sprite.h').write_text('\n'.join(lines))
    print(f"Wrote astra_pet_sprite.h: {len(pet_runs)} pet runs, {len(hat_runs)} hat runs")


if __name__ == '__main__':
    main()
