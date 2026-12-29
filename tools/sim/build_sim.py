"""Stamp the textures into the simulator page.

Usage: python tools/sim/build_sim.py <textures.json> <out.html>
"""
import os, sys

here = os.path.dirname(os.path.abspath(__file__))
tex = open(sys.argv[1]).read()
page = open(os.path.join(here, "sim.html"), encoding="utf-8").read().replace("/*TEXTURES*/", tex)
with open(sys.argv[2], "w", encoding="utf-8") as f:
    f.write(page)
print(sys.argv[2], len(page), "bytes")
