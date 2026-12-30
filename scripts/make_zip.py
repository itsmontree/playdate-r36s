import json
import os
import shutil
import stat
import zipfile

REPO_ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
port_root = os.path.join(REPO_ROOT, "portmaster")
built_so = os.path.join(REPO_ROOT, "libretro", "dist", "aarch64", "cranklab_libretro.so")
target_so = os.path.join(port_root, "playdate", "cranklab_libretro.so")
out_zip = os.path.join(REPO_ROOT, "playdate.zip")
exec_files = {"Playdate.sh", "playdate/cranklab_libretro.so"}

if os.path.isfile(built_so):
    shutil.copy2(built_so, target_so)
elif not os.path.isfile(target_so):
    raise FileNotFoundError(
        f"Missing cranklab_libretro.so. Build first with ./libretro/build.sh aarch64 (expected {built_so})."
    )

with open(os.path.join(port_root, "playdate", "port.json"), "r", encoding="utf-8") as f:
    meta = json.load(f)
assert meta["version"] == 4 and meta["name"] == "playdate.zip"

with zipfile.ZipFile(out_zip, "w", compression=zipfile.ZIP_DEFLATED) as zf:
    for dirpath, _, filenames in os.walk(port_root):
        for fn in sorted(filenames):
            full = os.path.join(dirpath, fn)
            rel = os.path.relpath(full, port_root).replace(os.sep, "/")
            zi = zipfile.ZipInfo(rel)
            zi.create_system = 3  # Unix
            mode = 0o755 if rel in exec_files else 0o644
            zi.external_attr = (stat.S_IFREG | mode) << 16
            with open(full, "rb") as src:
                zf.writestr(zi, src.read(), compress_type=zipfile.ZIP_DEFLATED)

with zipfile.ZipFile(out_zip, "r") as zf:
    for info in zf.infolist():
        perms = oct((info.external_attr >> 16) & 0o777)
        print(f"{perms}  {info.file_size:9d}  {info.filename}")
