#!/bin/bash
# Playdate (CrankLab) PortMaster Launcher for R36S / dArkOSen
# Launches directly into the Playdate OS Home Screen with Panic Yellow bezel.
# Left Analog Stick: Crank | L3: Dock/Undock Crank | L/R: Crank CCW/CW
# D-Pad + A/B: Playdate controls | Start: Playdate menu (Resume / Home / Quit)

XDG_DATA_HOME=${XDG_DATA_HOME:-$HOME/.local/share}

for pm_dir in "/opt/system/Tools/PortMaster" "/opt/tools/PortMaster" "/roms/ports/PortMaster" "/roms2/ports/PortMaster"; do
  if [ -d "$pm_dir" ] && [ -f "$pm_dir/control.txt" ]; then
    controlfolder="$pm_dir"
    break
  fi
done

if [ -n "$controlfolder" ]; then
  source "$controlfolder/control.txt"
  [ -f "${controlfolder}/mod/ci.txt" ] && source "${controlfolder}/mod/ci.txt"
fi

GAMEDIR="$(cd "$(dirname "$0")/playdate" && pwd)"
CORE="$GAMEDIR/cranklab_libretro.so"
PDHOME="$GAMEDIR/launcher.pdhome"
RA_OVERRIDE="/tmp/cranklab_ra.cfg"
GOV_FILE="/sys/devices/system/cpu/cpufreq/policy0/scaling_governor"
ORIG_GOV=""
GPU_GOV_FILE=""
ORIG_GPU_GOV=""
for g in /sys/class/devfreq/*.gpu/governor; do
  [ -f "$g" ] && GPU_GOV_FILE="$g" && break
done

mkdir -p "$GAMEDIR/games"

# Best-effort sync to RetroArch config/cores & system font dirs
if [ -d "/home/ark/.config/retroarch/cores" ] && [ -w "/home/ark/.config/retroarch/cores" ]; then
  cp "$CORE" "/home/ark/.config/retroarch/cores/cranklab_libretro.so" 2>/dev/null
  [ -f "$GAMEDIR/cranklab_libretro.info" ] && cp "$GAMEDIR/cranklab_libretro.info" "/home/ark/.config/retroarch/cores/cranklab_libretro.info" 2>/dev/null
fi
if [ -d "/home/ark/.config/retroarch/config" ] && [ -w "/home/ark/.config/retroarch/config" ]; then
  mkdir -p "/home/ark/.config/retroarch/config/CrankLab" 2>/dev/null
  cp "$GAMEDIR/cranklab.cfg" "/home/ark/.config/retroarch/config/CrankLab/CrankLab.cfg" 2>/dev/null
fi
if [ -f "$GAMEDIR/cranklab-zh.pft" ]; then
  for sysdir in "/roms/bios" "/roms2/bios" "/home/ark/.config/retroarch/system"; do
    if [ -d "$sysdir" ] && [ ! -f "$sysdir/cranklab/fonts/cranklab-zh.pft" ]; then
      mkdir -p "$sysdir/cranklab/fonts" 2>/dev/null
      cp "$GAMEDIR/cranklab-zh.pft" "$sysdir/cranklab/fonts/cranklab-zh.pft" 2>/dev/null
    fi
  done
fi

# Generate Playdate Home search paths
cat > "$PDHOME" <<EOF
# Playdate OS Home search paths
/roms/playdate
/roms2/playdate
$GAMEDIR/games
EOF

# Low-latency RK3326 RetroArch config + never overwrite global retroarch.cfg on exit
cat > "$RA_OVERRIDE" <<EOF
config_save_on_exit = "false"
input_player1_analog_dpad_mode = "0"
aspect_ratio_index = "22"
video_shader_enable = "false"
video_filter = ""
rewind_enable = "false"
run_ahead_enabled = "false"
video_threaded = "true"
video_vsync = "false"
video_hard_sync = "false"
video_smooth = "false"
audio_sync = "true"
audio_rate_control = "true"
audio_latency = "64"
input_overlay_enable = "true"
input_overlay = "$GAMEDIR/overlays/playdate_bezel.cfg"
input_overlay_opacity = "1.000000"
input_overlay_scale_landscape = "1.000000"
EOF

cleanup() {
  if [ -n "$ORIG_GOV" ] && [ -f "$GOV_FILE" ]; then
    echo "$ORIG_GOV" | sudo -n tee "$GOV_FILE" >/dev/null 2>&1 || true
  fi
  if [ -n "$ORIG_GPU_GOV" ] && [ -f "$GPU_GOV_FILE" ]; then
    echo "$ORIG_GPU_GOV" | sudo -n tee "$GPU_GOV_FILE" >/dev/null 2>&1 || true
  fi
}
trap cleanup EXIT

if [ -f "$GOV_FILE" ]; then
  ORIG_GOV="$(cat "$GOV_FILE" 2>/dev/null || true)"
  echo "performance" | sudo -n tee "$GOV_FILE" >/dev/null 2>&1 || true
fi
if [ -n "$GPU_GOV_FILE" ] && [ -f "$GPU_GOV_FILE" ]; then
  ORIG_GPU_GOV="$(cat "$GPU_GOV_FILE" 2>/dev/null || true)"
  echo "performance" | sudo -n tee "$GPU_GOV_FILE" >/dev/null 2>&1 || true
fi

RA_BIN="/opt/retroarch/bin/retroarch"
if [ ! -x "$RA_BIN" ]; then
  RA_BIN="$(command -v retroarch)"
fi
RA_CFG="/home/ark/.config/retroarch/retroarch.cfg"

if [ -f "$RA_CFG" ]; then
  "$RA_BIN" -c "$RA_CFG" --appendconfig "$RA_OVERRIDE" -L "$CORE" "$PDHOME"
else
  "$RA_BIN" --appendconfig "$RA_OVERRIDE" -L "$CORE" "$PDHOME"
fi
