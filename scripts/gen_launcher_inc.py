import os
import sys

REPO_ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
src = sys.argv[1] if len(sys.argv) > 1 else os.path.join(REPO_ROOT, "scripts", "pdgames.lua")
dst = sys.argv[2] if len(sys.argv) > 2 else os.path.join(
    REPO_ROOT, "libretro", "src", "pd_launcher_script_r36s.inc"
)

with open(src, "r", encoding="utf-8") as f:
    lines = f.read().splitlines()

with open(dst, "w", encoding="utf-8", newline="\n") as f:
    f.write("/* Generated from pdgames.lua */\n")
    f.write("static const char pd_launcher_script[] =\n")
    for line in lines:
        esc = line.replace("\\", "\\\\").replace('"', '\\"')
        f.write(f'"{esc}\\n"\n')
    f.write(";\n")

print(f"Wrote {dst} ({len(lines)} lines)")
