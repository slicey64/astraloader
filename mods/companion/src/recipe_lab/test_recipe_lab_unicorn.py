#!/usr/bin/env python3
"""Test the rebuilt RecipeLab GPU picker, input/AST1 lifecycle and PE guard."""
import sys
from pathlib import Path
sys.path.insert(0,str(Path(__file__).resolve().parents[2]))
from test_gpu_pickers_unicorn import Picker
if __name__=='__main__':
    for shift in (0,0x1000000): Picker('recipe_lab',shift).test()
