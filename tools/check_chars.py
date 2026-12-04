#!/usr/bin/env python3
"""Fail when a string literal in src/*.c uses a character that tools/gen_font.py does not bake."""
import glob, os, re, sys
here = os.path.dirname(os.path.abspath(__file__))
src = open(os.path.join(here, "gen_font.py")).read()
ns = {}
exec(src[src.index("CHARS = ["):src.index("CHARS = sorted")], ns)
have = set(ns["CHARS"])
bad = []
for f in glob.glob(os.path.join(here, "..", "src", "*.c")) + glob.glob(os.path.join(here, "..", "src", "*.inc")):
    for n, line in enumerate(open(f, encoding="utf-8"), 1):
        code = line.split("//")[0]
        for lit in re.findall(r'"((?:[^"\\]|\\.)*)"', code):
            for ch in lit:
                if ord(ch) > 0x7E and ord(ch) not in have:
                    bad.append(f"{os.path.basename(f)}:{n}: U+{ord(ch):04X} {ch}")
print("\n".join(bad) or "all characters baked")
sys.exit(1 if bad else 0)
