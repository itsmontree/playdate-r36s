import os
import struct
import zlib

REPO_ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
W, H = 640, 480
LCD_Y0, LCD_Y1 = 48, 432  # 384px tall -> exact 5:3 (640x384)

# RGBA colors
YELLOW = (0xFF, 0xC5, 0x00, 0xFF)       # Panic Playdate Yellow
YELLOW_HI = (0xFF, 0xD8, 0x4D, 0xFF)    # Top highlight
YELLOW_SH = (0xD9, 0xA6, 0x00, 0xFF)    # Inner bevel shadow
CHARCOAL = (0x2B, 0x28, 0x20, 0xFF)     # Dark bezel / wordmark
BEVEL_DARK = (0x1B, 0x19, 0x14, 0xFF)   # LCD inner frame
HOLE_DARK = (0x3A, 0x34, 0x28, 0xFF)    # Lanyard / speaker recess

buf = bytearray(W * H * 4)


def set_px(x, y, col):
    if 0 <= x < W and 0 <= y < H:
        i = (y * W + x) * 4
        buf[i:i + 4] = bytes(col)


def fill_rect(x0, y0, w, h, col):
    for y in range(max(0, y0), min(H, y0 + h)):
        row_start = (y * W + max(0, x0)) * 4
        row_end = (y * W + min(W, x0 + w)) * 4
        count = (row_end - row_start) // 4
        if count > 0:
            buf[row_start:row_end] = bytes(col) * count


def fill_circle(cx, cy, r, col):
    r2 = r * r
    for dy in range(-r, r + 1):
        for dx in range(-r, r + 1):
            if dx * dx + dy * dy <= r2:
                set_px(cx + dx, cy + dy, col)


# 1. Fill top and bottom bars with Panic Yellow, leave LCD_Y0..LCD_Y1 transparent
fill_rect(0, 0, W, LCD_Y0, YELLOW)
fill_rect(0, LCD_Y1, W, H - LCD_Y1, YELLOW)

# 2. Subtle top edge highlight and bottom edge shadow
fill_rect(0, 0, W, 2, YELLOW_HI)
fill_rect(0, H - 2, W, 2, YELLOW_SH)

# 3. Recessed bezel around the 640x384 LCD cutout
fill_rect(0, LCD_Y0 - 4, W, 2, YELLOW_SH)
fill_rect(0, LCD_Y0 - 2, W, 2, BEVEL_DARK)
fill_rect(0, LCD_Y1, W, 2, BEVEL_DARK)
fill_rect(0, LCD_Y1 + 2, W, 2, YELLOW_HI)

# 4. Top-left Playdate speaker grille (2 neat rows of 8 dots)
for row in range(2):
    for col_i in range(8):
        fill_circle(22 + col_i * 8, 17 + row * 10, 2, HOLE_DARK)

# 5. Top-right iconic Playdate lanyard hole ring
fill_circle(612, 22, 11, YELLOW_SH)
fill_circle(612, 22, 9, CHARCOAL)
fill_circle(612, 22, 6, (0x12, 0x11, 0x0E, 0xFF))

# 6. Bottom-center "playdate" pixel wordmark (3x scale 5x7 glyphs)
GLYPHS = {
    'p': [0x7C, 0x14, 0x14, 0x14, 0x08],
    'l': [0x00, 0x41, 0x7F, 0x40, 0x00],
    'a': [0x20, 0x54, 0x54, 0x54, 0x78],
    'y': [0x0C, 0x50, 0x50, 0x50, 0x3C],
    'd': [0x38, 0x44, 0x44, 0x48, 0x7F],
    't': [0x04, 0x3F, 0x44, 0x40, 0x20],
    'e': [0x38, 0x54, 0x54, 0x54, 0x18],
}
word = "playdate"
scale = 3
word_w = (len(word) * 6 - 1) * scale
wx = (W - word_w) // 2
wy = LCD_Y1 + (H - LCD_Y1 - 7 * scale) // 2 + 1
for ch in word:
    g = GLYPHS[ch]
    for c_i in range(5):
        for r_i in range(7):
            if (g[c_i] >> r_i) & 1:
                fill_rect(wx + c_i * scale, wy + r_i * scale, scale, scale, CHARCOAL)
    wx += 6 * scale

# 7. Bottom-right subtle crank badge icon
fill_circle(608, LCD_Y1 + 24, 10, YELLOW_SH)
fill_circle(608, LCD_Y1 + 24, 7, CHARCOAL)
fill_circle(608, LCD_Y1 + 24, 4, YELLOW)
fill_rect(608, LCD_Y1 + 23, 12, 3, CHARCOAL)
fill_circle(620, LCD_Y1 + 24, 4, CHARCOAL)


def chunk(tag, data):
    return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data) & 0xffffffff)


raw_rows = bytearray()
stride = W * 4
for y in range(H):
    raw_rows.append(0)
    raw_rows.extend(buf[y * stride:(y + 1) * stride])

ihdr = struct.pack(">IIBBBBB", W, H, 8, 6, 0, 0, 0)
png_data = (
    b"\x89PNG\r\n\x1a\n"
    + chunk(b"IHDR", ihdr)
    + chunk(b"IDAT", zlib.compress(bytes(raw_rows), 9))
    + chunk(b"IEND", b"")
)

out_dir = os.path.join(REPO_ROOT, "portmaster", "playdate", "overlays")
os.makedirs(out_dir, exist_ok=True)
png_path = os.path.join(out_dir, "playdate_bezel.png")
with open(png_path, "wb") as f:
    f.write(png_data)

cfg_path = os.path.join(out_dir, "playdate_bezel.cfg")
with open(cfg_path, "wb") as f:
    f.write(b"overlays = 1\noverlay0_overlay = playdate_bezel.png\noverlay0_full_screen = true\noverlay0_descs = 0\n")

print(f"Wrote {png_path} ({len(png_data)} bytes) and {cfg_path}")
