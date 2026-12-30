Playdate (CrankLab) for R36S / dArkOSen
========================================

This port runs Playdate Lua games (.pdx.zip, .zip, .pdz, .pdxl) using
CrankLab (dodola/playdate-emu) compiled for AArch64 (glibc 2.17) with
the Left Analog Joystick mapped to the Playdate Crank.

Controls on R36S:
- Left Analog Stick : Rotate Crank (automatically undocks when moved)
- L3 (Left Stick Click) : Dock / Undock Crank
- L1 / R1 : Crank Counter-Clockwise / Clockwise
- D-Pad : Playdate D-Pad
- A / B : Playdate A / B
- Start : Playdate System Menu (configurable to Select in Core Options)

Where to put games:
- /roms/playdate/
- /roms2/playdate/
- /roms/ports/playdate/games/

Supported formats:
- .pdx.zip (recommended)
- .zip (containing a .pdx folder)
- .pdz / main.pdz
- .pdxl

Limitations:
- Pure Lua Playdate games are supported.
- Games with native ARM C binaries (non-empty pdex.bin) and encrypted
  Panic Catalog games are not supported in this Lua-only build.
