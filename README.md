# Playdate for R36S (CrankLab PortMaster)

Port trình giả lập **Playdate** (nền tảng Lua runtime mã nguồn mở **CrankLab**) lên máy chơi game cầm tay **R36S** (chip RK3326 AArch64, chạy ArkOS / dArkOSen / PortMaster).

> **Tải bản cài đặt sẵn cho R36S:** Xem mục **[Releases](https://github.com/itsmontree/playdate-r36s/releases/latest)** để tải `playdate.zip` và cài tự động qua **PortMaster `autoinstall`**.

---

## Nguồn gốc & Ghi công (Credits & Upstream Origins)

Dự án này được port và tùy biến từ các mã nguồn mở sau:

- **CrankLab (`dodola/playdate-emu`)**: https://github.com/dodola/playdate-emu — nhân giả lập Playdate Lua runtime và Libretro core (`cranklab_libretro`) gốc.
- **PDGames (`SamSpudd`)**: Giao diện trình duyệt & tải game Playdate miễn phí từ itch.io (`launcher.pdx` / `pdgamez.com`).
- **Playdate SDK / Panic**: https://play.date/dev/ — Hệ máy Playdate gốc của Panic. *(Lưu ý: Playdate Simulator chính thức của Panic là phần mềm đóng nguồn chỉ hỗ trợ x86_64, nên bản port trên R36S sử dụng CrankLab Lua runtime. Các game viết bằng Lua `.pdx` chạy tốt; các game C/ARM có `pdex.bin` không được hỗ trợ trong bản Lua-only này.)*
- **PortMaster**: https://portmaster.games/ — Hệ thống đóng gói và cài đặt tự động (`autoinstall`) cho máy cầm tay Linux.

---

## Tính năng chính trên R36S (Features)

- **Left Analog Joystick làm tay quay (Crank)**: Xoay 360° trực tiếp bằng cần analog trái (`left_stick`, có thể đổi trong Core Options sang `right_stick` hoặc `disabled`), kèm `L1/R1` để quay tinh chỉnh và `L3` để gập/mở crank.
- **Màn hình khởi động 2×2 Grid Library mượt 60 FPS**: Khi mở Port, giả lập vào thẳng danh sách game đã cài với thumbnail `.pdi`, cuộn mượt theo hàng, hỗ trợ đọc game từ thư mục `.pdx` và file nén `.pdx.zip`/`.zip`.
- **Tích hợp kho game PDGames (itch.io Store)**: Nhấn **`Y`** để mở PDGames, duyệt và tải trực tiếp các game Playdate miễn phí qua Wi-Fi (đã chỉnh sửa để luôn mở ở danh sách game chính thay vì tự nhảy vào game vừa tải gần nhất).
- **Viền máy Playdate Panic Yellow (Bezel) tách biệt hoàn toàn**: Chỉ áp dụng overlay và cấu hình RetroArch riêng cho Playdate thông qua `/tmp/cranklab_ra.cfg` với `config_save_on_exit = "false"`, **không làm thay đổi cài đặt chung** của các hệ máy khác trên R36S.
- **Menu `Start` tiện lợi**: Gồm `Resume`, `Playdate Home` (quay về thư viện 2×2 Grid), và `Quit Playdate`.
- **Tối ưu hiệu năng cho RK3326 (Cortex-A35)**:
  - Biên dịch với `-O3 -mcpu=cortex_a35 -fno-math-errno` (GLIBC 2.17).
  - Truyền khung hình 1-bit `12 KB` giữa runtime và Libretro thay vì copy buffer RGB đầy đủ.
  - Sửa và tối ưu `setStencilImage`, `setStencilPattern`, `fillPolygon`/`drawPolygon`, `XOR/NXOR`, `fill_rect`, `pd_draw_bitmap_*`, đồng bộ âm thanh `SDL_mixer` và khóa xung CPU/GPU `performance` an toàn trong phiên chơi (tự khôi phục khi thoát).

---

## Hướng dẫn cài đặt (PortMaster `autoinstall` — Khuyên dùng)

### Cách 1: Cài tự động qua `autoinstall` (Không cần chỉnh tay)
1. Tải file **`playdate.zip`** từ trang **[Releases](https://github.com/itsmontree/playdate-r36s/releases/latest)**.
2. Cắm thẻ nhớ R36S vào máy tính, chép `playdate.zip` vào thư mục **`autoinstall`** của PortMaster:
   - Trên ArkOS / dArkOSen (thường nằm trên phân vùng `EASYROMS` hoặc `roms`):
     - `ports/PortMaster/autoinstall/playdate.zip` (hoặc `roms/ports/PortMaster/autoinstall/playdate.zip`)
3. Lắp thẻ nhớ lại vào R36S, bật máy và mở **PortMaster**.
4. PortMaster sẽ tự động phát hiện `playdate.zip` và giải nén cài đặt **Playdate** vào mục **Ports**.
5. Thoát PortMaster, vào mục **Ports -> Playdate** để khởi chạy.

### Cách 2: Chép thủ công vào thư mục `ports`
Nếu bạn muốn giải nén thủ công:
1. Giải nén `playdate.zip` vào thư mục `ports/` trên thẻ nhớ sao cho cấu trúc đúng là:
   - `ports/Playdate.sh`
   - `ports/playdate/cranklab_libretro.so`
   - `ports/playdate/...`
2. Đảm bảo `Playdate.sh` và `playdate/cranklab_libretro.so` giữ quyền thực thi (`chmod +x` trên Linux).

### Cách thêm game Playdate
- **Tải trực tiếp trên R36S**: Kết nối Wi-Fi, mở Playdate, bấm nút **`Y`** để vào **PDGames (itch.io Store)**, chọn game và tải về. Game sẽ tự xuất hiện trong Thư viện 2×2 Grid.
- **Chép thủ công qua thẻ nhớ**: Chép file `.pdx.zip` (hoặc thư mục `.pdx`) vào thư mục:
  ```
  ports/playdate/games/
  ```

---

## Điều khiển (Controls)

| Nút trên R36S | Chức năng trên Playdate |
| :--- | :--- |
| **D-Pad** | D-Pad |
| **A / B** | Nút A / Nút B |
| **Left Analog Stick** | Xoay tay quay **Crank** 360° |
| **L1 / R1** | Quay Crank ngược / xuôi chiều kim đồng hồ (tinh chỉnh) |
| **L3 (Nhấn cần trái)** | Gập / Mở Crank (Dock / Undock) |
| **Y** | Chuyển nhanh giữa Thư viện Home và **PDGames (itch.io Store)** |
| **Start** | Mở Playdate System Menu (`Resume`, `Playdate Home`, `Quit Playdate`) |
| **Select + Start** | Thoát nhanh RetroArch |

---

## Cấu trúc mã nguồn (Repository Structure)

- `libretro/` — Mã nguồn Libretro core (`cranklab_libretro.c`, `cranklab_home.c`, `cranklab_http.c`, `cranklab_pdgames.c`, `cranklab_menu.c`, `pd_launcher_script_r36s.inc`), `CMakeLists.txt` và `build.sh`.
- `runtime/` — Playdate Lua runtime (`pd_graphics.c`, `pd_sound.c`, `pd_main.c`, `pd_host.c`, Lua, zlib, SDL2, SDL2_mixer).
- `portmaster/` — Bộ file đóng gói PortMaster (`Playdate.sh`, `port.json`, `cranklab.cfg`, `cranklab_libretro.info`, `overlays/`, `launcher.pdx/`, `launcher-catalog.json`).
- `scripts/` — Script hỗ trợ (`make_bezel.py`, `make_zip.py`, `gen_launcher_inc.py`).

---

## Tự build từ mã nguồn (Build from Source)

Yêu cầu trên Linux / WSL: `zig` (`0.13.0`), `cmake` (`>= 3.20`), `ninja`, `python3`.

```bash
# 1. Cross-compile cranklab_libretro.so cho R36S (AArch64, GLIBC 2.17)
./libretro/build.sh aarch64

# 2. Đóng gói lại file playdate.zip cho PortMaster autoinstall
python3 scripts/make_zip.py
```

File kết quả sẽ nằm ở `libretro/dist/aarch64/cranklab_libretro.so` và `playdate.zip` ở thư mục gốc repo.
