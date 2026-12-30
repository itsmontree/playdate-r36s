# Playdate for R36S (CrankLab PortMaster)

A **Playdate** emulator port (powered by the open-source **CrankLab** Lua runtime) for the **R36S** handheld (RK3326 AArch64, ArkOS / dArkOSen / PortMaster).

> **Download ready-to-install package for R36S:** Grab `playdate.zip` from **[Releases](https://github.com/itsmontree/playdate-r36s/releases/latest)** and install via **PortMaster `autoinstall`**.

---

## Credits & Upstream Origins

This port is built upon and customized from the following open-source projects:

- **CrankLab (`dodola/playdate-emu`)**: https://github.com/dodola/playdate-emu — upstream Playdate Lua runtime and Libretro core (`cranklab_libretro`).
- **PDGames (`SamSpudd`)**: Bundled `launcher.pdx` catalog browser and free itch.io Playdate game directory (`pdgamez.com`).
- **Playdate SDK / Panic**: https://play.date/dev/ — Original Playdate handheld platform by Panic. *(Note: Panic's official Playdate Simulator is closed-source and x86_64-only, so this R36S port uses CrankLab's open-source Lua runtime. Lua-based `.pdx` games are supported; C/ARM `pdex.bin` native binaries are not supported in this Lua-only build.)*
- **PortMaster**: https://portmaster.games/ — Handheld packaging and `autoinstall` deployment framework.

---

## Features (R36S Port)

- **Left Analog Stick as Crank**: 360° direct analog crank control (`left_stick` by default; configurable in Core Options to `right_stick` or `disabled`), plus `L1`/`R1` for fine rotation and `L3` to dock/undock the crank.
- **60 FPS 2×2 Grid Library Home Screen**: Boots directly into an installed-games 2×2 grid selector with `.pdi` thumbnails, smooth row scrolling, and support for both `.pdx` directories and `.pdx.zip`/`.zip` archives.
- **Built-in PDGames (itch.io Store)**: Press **`Y`** to open PDGames, browse the catalog, and download free Playdate games over Wi-Fi (patched to always open on the main game list instead of auto-jumping into the last downloaded game page).
- **Isolated Playdate Panic Yellow Bezel**: Applies the custom Playdate overlay and RetroArch settings exclusively via `/tmp/cranklab_ra.cfg` with `config_save_on_exit = "false"`, **leaving your global RetroArch configuration untouched** for all other systems.
- **System Menu (`Start`)**: Includes `Resume`, `Playdate Home` (returns to the 2×2 Grid Library), and `Quit Playdate`.
- **RK3326 (Cortex-A35) Performance Optimizations**:
  - Compiled with `-O3 -mcpu=cortex_a35 -fno-math-errno` targeting GLIBC 2.17.
  - 12 KB 1-bit frame transfer (`crank_copy_frame_1bit`) between the runtime and Libretro instead of full RGB buffer copies.
  - Optimized `setStencilImage`, `setStencilPattern`, `fillPolygon`/`drawPolygon`, `XOR`/`NXOR`, `fill_rect`, `pd_draw_bitmap_*`, `SDL_mixer` audio sync, and safe temporary `performance` CPU/GPU governor scaling (restored on exit).

---

## Installation (PortMaster `autoinstall` — Recommended)

### Option 1: Automatic Install via `autoinstall`
1. Download **`playdate.zip`** from **[Releases](https://github.com/itsmontree/playdate-r36s/releases/latest)**.
2. Insert your R36S SD card into your computer and copy `playdate.zip` to the PortMaster **`autoinstall`** folder:
   - On ArkOS / dArkOSen (usually on the `EASYROMS` or `roms` partition):
     - `ports/PortMaster/autoinstall/playdate.zip` (or `roms/ports/PortMaster/autoinstall/playdate.zip`)
3. Put the SD card back into your R36S, power on, and open **PortMaster**.
4. PortMaster will automatically extract and install **Playdate** into **Ports**.
5. Exit PortMaster and launch **Ports -> Playdate**.

### Option 2: Manual Install
1. Extract `playdate.zip` into your `ports/` directory so the layout is:
   - `ports/Playdate.sh`
   - `ports/playdate/cranklab_libretro.so`
   - `ports/playdate/...`
2. Ensure `Playdate.sh` and `playdate/cranklab_libretro.so` have executable permissions (`chmod +x` on Linux).

### Adding Playdate Games
- **Download directly on R36S**: Connect to Wi-Fi, launch Playdate, press **`Y`** to open **PDGames (itch.io Store)**, and download free games. They will appear automatically in the 2×2 Grid Library.
- **Copy manually via SD card**: Place `.pdx.zip` files (or `.pdx` folders) into:
  ```
  ports/playdate/games/
  ```

---

## Controls

| R36S Button | Playdate Action |
| :--- | :--- |
| **D-Pad** | D-Pad |
| **A / B** | A / B Buttons |
| **Left Analog Stick** | Rotate **Crank** (360°) |
| **L1 / R1** | Rotate Crank CCW / CW (fine adjustment) |
| **L3 (Left Stick Click)** | Dock / Undock Crank |
| **Y** | Toggle between Home Library and **PDGames (itch.io Store)** |
| **Start** | Open Playdate System Menu (`Resume`, `Playdate Home`, `Quit Playdate`) |
| **Select + Start** | Quit RetroArch |

---

## Repository Structure

- `libretro/` — Libretro core source (`cranklab_libretro.c`, `cranklab_home.c`, `cranklab_http.c`, `cranklab_pdgames.c`, `cranklab_menu.c`, `pd_launcher_script_r36s.inc`), `CMakeLists.txt`, and `build.sh`.
- `runtime/` — Playdate Lua runtime (`pd_graphics.c`, `pd_sound.c`, `pd_main.c`, `pd_host.c`, Lua, zlib, SDL2, SDL2_mixer).
- `portmaster/` — PortMaster packaging files (`Playdate.sh`, `port.json`, `cranklab.cfg`, `cranklab_libretro.info`, `overlays/`, `launcher.pdx/`, `launcher-catalog.json`).
- `scripts/` — Build & packaging helpers (`make_bezel.py`, `make_zip.py`, `gen_launcher_inc.py`).

---

## Build from Source

Requirements on Linux / WSL: `zig` (`0.13.0`), `cmake` (`>= 3.20`), `ninja`, `python3`.

```bash
# 1. Cross-compile cranklab_libretro.so for R36S (AArch64, GLIBC 2.17)
./libretro/build.sh aarch64

# 2. Package playdate.zip for PortMaster autoinstall
python3 scripts/make_zip.py
```

The outputs will be generated at `libretro/dist/aarch64/cranklab_libretro.so` and `playdate.zip` in the repository root.
