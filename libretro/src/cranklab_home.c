#include "cranklab_home.h"
#include "pd_runtime.h"

#include <ctype.h>
#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <zlib.h>

#define HOME_W 400
#define HOME_H 240
#define TOP_BAR_H 24
#define BOT_BAR_H 26
#define VIEW_Y0 TOP_BAR_H
#define VIEW_Y1 (HOME_H - BOT_BAR_H)
#define MAX_HOME_GAMES 128
#define CRANK_STEP_DEG 30.0f
#define SAMPLE_RATE_HZ 44100.0f

/* 2x2 Grid geometry */
#define GRID_COLS 2
#define CARD_W 178
#define CARD_H 82
#define CARD_COL0_X 15
#define CARD_COL1_X 207
#define ROW_PITCH 92
#define GRID_TOP_PAD 8

typedef struct {
    char path[1024];
    char title[96];
    char subtitle[64];
    LCDBitmap *thumb;
} HomeGame;

static HomeGame games[MAX_HOME_GAMES];
static int game_count = 0;
static int selected = 0;

/* 60 FPS smooth grid animation state */
static float scroll_y = 0.0f;
static float sel_x = (float)CARD_COL0_X;
static float sel_y = (float)(VIEW_Y0 + GRID_TOP_PAD);

static float crank_accum = 0.0f;
static float cur_crank_angle = 0.0f;
static int cur_crank_docked = 1;
static int boot_frame = 0;

static int error_active = 0;
static char error_text[256];

static int battery_pct = 100;
static time_t last_batt_check = 0;

/* Synthesized SFX state */
typedef enum {
    SFX_NONE = 0,
    SFX_CRANK_CLICK,
    SFX_MENU_TICK,
    SFX_LAUNCH_CHIME
} SfxKind;

static SfxKind sfx_kind = SFX_NONE;
static size_t sfx_pos = 0;
static size_t sfx_len = 0;

static void trigger_sfx(SfxKind kind) {
    sfx_kind = kind;
    sfx_pos = 0;
    if (kind == SFX_CRANK_CLICK) sfx_len = (size_t)(SAMPLE_RATE_HZ * 0.012f);
    else if (kind == SFX_MENU_TICK) sfx_len = (size_t)(SAMPLE_RATE_HZ * 0.008f);
    else if (kind == SFX_LAUNCH_CHIME) sfx_len = (size_t)(SAMPLE_RATE_HZ * 0.120f);
    else sfx_len = 0;
}

static void free_bitmap(LCDBitmap *bm) {
    if (!bm) return;
    free(bm->data);
    free(bm->mask);
    free(bm);
}

void cranklab_home_free(void) {
    for (int i = 0; i < game_count; i++) {
        free_bitmap(games[i].thumb);
        games[i].thumb = NULL;
    }
    game_count = 0;
}

static int ends_with_ci(const char *s, const char *suffix) {
    size_t sl = strlen(s), su = strlen(suffix);
    return sl >= su && strcasecmp(s + sl - su, suffix) == 0;
}

static int file_exists(const char *path) {
    struct stat st;
    return stat(path, &st) == 0 && S_ISREG(st.st_mode);
}

static int dir_has_file(const char *dir, const char *name) {
    char buf[1100];
    snprintf(buf, sizeof(buf), "%s/%s", dir, name);
    return file_exists(buf);
}

static void clean_title_from_name(const char *filename, char *out, size_t cap, const char **out_fmt) {
    char tmp[128];
    snprintf(tmp, sizeof(tmp), "%s", filename);
    const char *fmt = "GAME";

    if (ends_with_ci(tmp, ".pdx.zip")) {
        tmp[strlen(tmp) - 8] = '\0';
        fmt = "PDX.ZIP";
    } else if (ends_with_ci(tmp, ".zip")) {
        tmp[strlen(tmp) - 4] = '\0';
        fmt = "ZIP";
    } else if (ends_with_ci(tmp, ".pdz")) {
        tmp[strlen(tmp) - 4] = '\0';
        fmt = "PDZ";
    } else if (ends_with_ci(tmp, ".pdxl")) {
        tmp[strlen(tmp) - 5] = '\0';
        fmt = "PDXL";
    } else if (ends_with_ci(tmp, ".pdx")) {
        tmp[strlen(tmp) - 4] = '\0';
        fmt = "PDX";
    }

    for (char *p = tmp; *p; p++) {
        if (*p == '_') *p = ' ';
    }
    snprintf(out, cap, "%s", tmp[0] ? tmp : filename);
    if (out_fmt) *out_fmt = fmt;
}

static void parse_pdxinfo_buf(const char *buf, char *title, size_t tcap,
                              char *author, size_t acap,
                              char *image_path, size_t icap) {
    const char *p = buf;
    while (p && *p) {
        const char *nl = strpbrk(p, "\r\n");
        size_t len = nl ? (size_t)(nl - p) : strlen(p);
        char line[256];
        if (len >= sizeof(line)) len = sizeof(line) - 1;
        memcpy(line, p, len);
        line[len] = '\0';
        if (strncmp(line, "name=", 5) == 0 && line[5]) {
            snprintf(title, tcap, "%s", line + 5);
        } else if (strncmp(line, "author=", 7) == 0 && line[7]) {
            snprintf(author, acap, "%s", line + 7);
        } else if (strncmp(line, "imagePath=", 10) == 0 && line[10]) {
            snprintf(image_path, icap, "%s", line + 10);
        }
        if (!nl) break;
        p = nl + 1;
        while (*p == '\r' || *p == '\n') p++;
    }
}

static LCDBitmap *try_load_dir_thumb(const char *dir, const char *image_path) {
    char p[1200];
    if (image_path && image_path[0]) {
        const char *ip_cand[] = { "%s/%s/card.pdi", "%s/%s/launchImage.pdi", "%s/%s/icon.pdi", "%s/%s.pdi" };
        for (size_t i = 0; i < sizeof(ip_cand) / sizeof(ip_cand[0]); i++) {
            snprintf(p, sizeof(p), ip_cand[i], dir, image_path);
            if (file_exists(p)) {
                LCDBitmap *bm = pd_load_pdi(p);
                if (bm) return bm;
            }
        }
    }
    const char *cand[] = {
        "card.pdi", "launcher/card.pdi", "images/card.pdi", "images/launcher/card.pdi",
        "SystemAssets/card.pdi", "launchImage.pdi", "images/launchImage.pdi",
        "icon.pdi", "images/icon.pdi", "pdgames_thumb.pdi"
    };
    for (size_t i = 0; i < sizeof(cand) / sizeof(cand[0]); i++) {
        snprintf(p, sizeof(p), "%s/%s", dir, cand[i]);
        if (file_exists(p)) {
            LCDBitmap *bm = pd_load_pdi(p);
            if (bm) return bm;
        }
    }
    return NULL;
}

/* ---- Lightweight ZIP inspector for .pdx.zip / .zip thumbnails & pdxinfo ---- */

static uint16_t zip_le16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static uint32_t zip_le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint8_t *inflate_zip_entry(FILE *f, uint32_t local_off, uint16_t method,
                                  uint32_t comp_sz, uint32_t uncomp_sz) {
    if (uncomp_sz > 2u * 1024u * 1024u || comp_sz > 2u * 1024u * 1024u) return NULL;
    uint8_t lhdr[30];
    if (fseek(f, (long)local_off, SEEK_SET) != 0) return NULL;
    if (fread(lhdr, 1, 30, f) != 30 || zip_le32(lhdr) != 0x04034b50u) return NULL;
    uint16_t nlen = zip_le16(lhdr + 26);
    uint16_t elen = zip_le16(lhdr + 28);
    if (fseek(f, (long)(nlen + elen), SEEK_CUR) != 0) return NULL;

    uint8_t *comp = malloc(comp_sz ? comp_sz : 1);
    uint8_t *out = malloc(uncomp_sz + 1);
    if (!comp || !out) { free(comp); free(out); return NULL; }
    if (comp_sz > 0 && fread(comp, 1, comp_sz, f) != comp_sz) {
        free(comp); free(out); return NULL;
    }

    int ok = 0;
    if (method == 0 && comp_sz == uncomp_sz) {
        memcpy(out, comp, uncomp_sz);
        ok = 1;
    } else if (method == 8) {
        z_stream zs;
        memset(&zs, 0, sizeof(zs));
        if (inflateInit2(&zs, -15) == Z_OK) {
            zs.next_in = comp;
            zs.avail_in = comp_sz;
            zs.next_out = out;
            zs.avail_out = uncomp_sz;
            int r = inflate(&zs, Z_FINISH);
            ok = (r == Z_STREAM_END && zs.total_out == uncomp_sz);
            inflateEnd(&zs);
        }
    }
    free(comp);
    if (!ok) { free(out); return NULL; }
    out[uncomp_sz] = '\0';
    return out;
}

static int score_pdi_name(const char *name) {
    const char *base = strrchr(name, '/');
    base = base ? base + 1 : name;
    if (strcasecmp(base, "card.pdi") == 0) return 100;
    if (strcasecmp(base, "launchImage.pdi") == 0) return 80;
    if (strcasecmp(base, "pdgames_thumb.pdi") == 0) return 70;
    if (strcasecmp(base, "icon.pdi") == 0) return 50;
    return 0;
}

static LCDBitmap *inspect_zip_game(const char *zip_path, char *title, size_t tcap,
                                   char *author, size_t acap) {
    FILE *f = fopen(zip_path, "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return NULL; }
    long fsz = ftell(f);
    if (fsz < 22) { fclose(f); return NULL; }

    long scan_len = fsz > 65557 ? 65557 : fsz;
    if (fseek(f, fsz - scan_len, SEEK_SET) != 0) { fclose(f); return NULL; }
    uint8_t *tail = malloc((size_t)scan_len);
    if (!tail || fread(tail, 1, (size_t)scan_len, f) != (size_t)scan_len) {
        free(tail); fclose(f); return NULL;
    }

    long eocd = -1;
    for (long i = scan_len - 22; i >= 0; i--) {
        if (tail[i] == 0x50 && tail[i + 1] == 0x4b && tail[i + 2] == 0x05 && tail[i + 3] == 0x06) {
            eocd = i;
            break;
        }
    }
    if (eocd < 0) { free(tail); fclose(f); return NULL; }
    uint16_t entries = zip_le16(tail + eocd + 10);
    uint32_t cd_sz = zip_le32(tail + eocd + 12);
    uint32_t cd_off = zip_le32(tail + eocd + 16);
    free(tail);

    if (cd_sz > 4u * 1024u * 1024u || (long)cd_off + (long)cd_sz > fsz) {
        fclose(f); return NULL;
    }
    uint8_t *cd = malloc(cd_sz);
    if (!cd || fseek(f, (long)cd_off, SEEK_SET) != 0 || fread(cd, 1, cd_sz, f) != cd_sz) {
        free(cd); fclose(f); return NULL;
    }

    int best_score = 0;
    uint16_t best_method = 0;
    uint32_t best_comp = 0, best_uncomp = 0, best_off = 0;
    int have_info = 0;
    uint16_t info_method = 0;
    uint32_t info_comp = 0, info_uncomp = 0, info_off = 0;

    size_t pos = 0;
    for (uint16_t i = 0; i < entries && pos + 46 <= cd_sz; i++) {
        if (zip_le32(cd + pos) != 0x02014b50u) break;
        uint16_t method = zip_le16(cd + pos + 10);
        uint32_t comp = zip_le32(cd + pos + 20);
        uint32_t uncomp = zip_le32(cd + pos + 24);
        uint16_t nlen = zip_le16(cd + pos + 28);
        uint16_t elen = zip_le16(cd + pos + 30);
        uint16_t clen = zip_le16(cd + pos + 32);
        uint32_t loff = zip_le32(cd + pos + 42);
        if (pos + 46 + nlen + elen + clen > cd_sz) break;

        char ename[512];
        size_t cp = nlen < sizeof(ename) - 1 ? nlen : sizeof(ename) - 1;
        memcpy(ename, cd + pos + 46, cp);
        ename[cp] = '\0';

        if (strstr(ename, "__MACOSX") == NULL) {
            const char *base = strrchr(ename, '/');
            base = base ? base + 1 : ename;
            if (!have_info && strcasecmp(base, "pdxinfo") == 0 && uncomp > 0 && uncomp < 32768) {
                have_info = 1;
                info_method = method;
                info_comp = comp;
                info_uncomp = uncomp;
                info_off = loff;
            }
            int sc = score_pdi_name(ename);
            if (sc > best_score && uncomp > 0) {
                best_score = sc;
                best_method = method;
                best_comp = comp;
                best_uncomp = uncomp;
                best_off = loff;
            }
        }
        pos += 46 + nlen + elen + clen;
    }
    free(cd);

    if (have_info) {
        uint8_t *ibuf = inflate_zip_entry(f, info_off, info_method, info_comp, info_uncomp);
        if (ibuf) {
            char dummy_ip[128] = "";
            parse_pdxinfo_buf((const char *)ibuf, title, tcap, author, acap, dummy_ip, sizeof(dummy_ip));
            free(ibuf);
        }
    }

    LCDBitmap *thumb = NULL;
    if (best_score > 0) {
        uint8_t *pbuf = inflate_zip_entry(f, best_off, best_method, best_comp, best_uncomp);
        if (pbuf) {
            char tmp_pdi[128];
            snprintf(tmp_pdi, sizeof(tmp_pdi), "/tmp/cranklab_thumb_%d.pdi", (int)getpid());
            FILE *tf = fopen(tmp_pdi, "wb");
            if (tf) {
                fwrite(pbuf, 1, best_uncomp, tf);
                fclose(tf);
                thumb = pd_load_pdi(tmp_pdi);
                unlink(tmp_pdi);
            }
            free(pbuf);
        }
    }
    fclose(f);
    return thumb;
}

static void add_game(const char *path, const char *name, int is_pdx_dir) {
    if (game_count >= MAX_HOME_GAMES) return;
    for (int i = 0; i < game_count; i++) {
        if (strcmp(games[i].path, path) == 0) return;
    }
    HomeGame *g = &games[game_count++];
    memset(g, 0, sizeof(*g));
    snprintf(g->path, sizeof(g->path), "%s", path);
    const char *fmt = "PDX";
    clean_title_from_name(name, g->title, sizeof(g->title), &fmt);
    snprintf(g->subtitle, sizeof(g->subtitle), "%s", fmt);

    if (is_pdx_dir) {
        char info_path[1100], author[64] = "", img_path[128] = "";
        snprintf(info_path, sizeof(info_path), "%s/pdxinfo", path);
        FILE *f = fopen(info_path, "rb");
        if (f) {
            char buf[2048];
            size_t n = fread(buf, 1, sizeof(buf) - 1, f);
            buf[n] = '\0';
            fclose(f);
            parse_pdxinfo_buf(buf, g->title, sizeof(g->title), author, sizeof(author), img_path, sizeof(img_path));
            if (author[0]) snprintf(g->subtitle, sizeof(g->subtitle), "%s", author);
        }
        g->thumb = try_load_dir_thumb(path, img_path);
    } else if (ends_with_ci(name, ".pdx.zip") || ends_with_ci(name, ".zip")) {
        char author[64] = "";
        g->thumb = inspect_zip_game(path, g->title, sizeof(g->title), author, sizeof(author));
        if (author[0]) snprintf(g->subtitle, sizeof(g->subtitle), "%s", author);
    }
}

static void scan_dir_recursive(const char *dir, int depth) {
    if (depth > 2) return;
    DIR *dp = opendir(dir);
    if (!dp) return;
    struct dirent *ent;
    while ((ent = readdir(dp)) != NULL) {
        if (ent->d_name[0] == '.') continue;
        if (strcasecmp(ent->d_name, "launcher.pdhome") == 0) continue;
        if (strcasecmp(ent->d_name, "launcher.pdx") == 0) continue;

        char full[1024];
        snprintf(full, sizeof(full), "%s/%s", dir, ent->d_name);
        struct stat st;
        if (stat(full, &st) != 0) continue;

        if (S_ISDIR(st.st_mode)) {
            if (ends_with_ci(ent->d_name, ".pdx") ||
                dir_has_file(full, "pdxinfo") ||
                dir_has_file(full, "main.pdz")) {
                add_game(full, ent->d_name, 1);
            } else {
                scan_dir_recursive(full, depth + 1);
            }
        } else if (S_ISREG(st.st_mode)) {
            if (ends_with_ci(ent->d_name, ".pdx.zip") ||
                ends_with_ci(ent->d_name, ".zip") ||
                ends_with_ci(ent->d_name, ".pdz") ||
                ends_with_ci(ent->d_name, ".pdxl")) {
                add_game(full, ent->d_name, 0);
            }
        }
    }
    closedir(dp);
}

static int cmp_games(const void *a, const void *b) {
    const HomeGame *ga = (const HomeGame *)a;
    const HomeGame *gb = (const HomeGame *)b;
    return strcasecmp(ga->title, gb->title);
}

static int target_scroll_row(int idx) {
    int total_rows = (game_count + GRID_COLS - 1) / GRID_COLS;
    if (total_rows <= 2) return 0;
    int r = idx / GRID_COLS;
    if (r <= 0) return 0;
    if (r >= total_rows - 1) return total_rows - 2;
    return r - 1;
}

void cranklab_home_init(const char *pdhome_path) {
    cranklab_home_free();
    selected = 0;
    scroll_y = 0.0f;
    sel_x = (float)CARD_COL0_X;
    sel_y = (float)(VIEW_Y0 + GRID_TOP_PAD);
    crank_accum = 0.0f;
    cur_crank_angle = 0.0f;
    cur_crank_docked = 1;
    boot_frame = 0;
    error_active = 0;
    error_text[0] = '\0';
    sfx_kind = SFX_NONE;

    FILE *f = fopen(pdhome_path, "r");
    if (f) {
        char line[1024];
        while (fgets(line, sizeof(line), f)) {
            size_t len = strlen(line);
            while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r' || isspace((unsigned char)line[len - 1]))) {
                line[--len] = '\0';
            }
            char *start = line;
            while (*start && isspace((unsigned char)*start)) start++;
            if (!start[0] || start[0] == '#') continue;
            scan_dir_recursive(start, 0);
        }
        fclose(f);
    }

    if (game_count > 1) {
        qsort(games, (size_t)game_count, sizeof(HomeGame), cmp_games);
    }
}

void cranklab_home_set_error(const char *message) {
    error_active = 1;
    snprintf(error_text, sizeof(error_text), "%s", (message && message[0]) ? message : "Failed to load game.");
}

static void move_selection_to(int next, SfxKind sfx) {
    if (game_count <= 0) return;
    if (next < 0) next = 0;
    if (next >= game_count) next = game_count - 1;
    if (next != selected) {
        selected = next;
        trigger_sfx(sfx);
    }
}

int cranklab_home_step(int nav_edges, float crank_delta, float crank_angle_deg,
                       int crank_docked, char *out_selected_path, size_t out_cap) {
    cur_crank_angle = crank_angle_deg;
    cur_crank_docked = crank_docked;
    if (boot_frame < 60) boot_frame++;

    if (error_active) {
        if (nav_edges & (CRANKLAB_HOME_NAV_OK | CRANKLAB_HOME_NAV_BACK)) {
            error_active = 0;
            trigger_sfx(SFX_MENU_TICK);
        }
        return 0;
    }

    if (!crank_docked && crank_delta != 0.0f) {
        crank_accum += crank_delta;
        while (crank_accum >= CRANK_STEP_DEG) {
            crank_accum -= CRANK_STEP_DEG;
            move_selection_to(selected + 1, SFX_CRANK_CLICK);
        }
        while (crank_accum <= -CRANK_STEP_DEG) {
            crank_accum += CRANK_STEP_DEG;
            move_selection_to(selected - 1, SFX_CRANK_CLICK);
        }
    } else {
        crank_accum *= 0.85f;
    }

    if (nav_edges & CRANKLAB_HOME_NAV_LEFT) {
        if (selected > 0) move_selection_to(selected - 1, SFX_MENU_TICK);
    }
    if (nav_edges & CRANKLAB_HOME_NAV_RIGHT) {
        if (selected + 1 < game_count) move_selection_to(selected + 1, SFX_MENU_TICK);
    }
    if (nav_edges & CRANKLAB_HOME_NAV_UP) {
        if (selected - GRID_COLS >= 0) move_selection_to(selected - GRID_COLS, SFX_MENU_TICK);
    }
    if (nav_edges & CRANKLAB_HOME_NAV_DOWN) {
        if (selected + GRID_COLS < game_count) move_selection_to(selected + GRID_COLS, SFX_MENU_TICK);
        else if (selected / GRID_COLS < (game_count - 1) / GRID_COLS) move_selection_to(game_count - 1, SFX_MENU_TICK);
    }

    if (game_count > 0) {
        float target_scroll = (float)(target_scroll_row(selected) * ROW_PITCH);
        scroll_y += (target_scroll - scroll_y) * 0.24f;
        if (fabsf(target_scroll - scroll_y) < 0.35f) scroll_y = target_scroll;

        int col = selected % GRID_COLS;
        int row = selected / GRID_COLS;
        float tx = (float)(col == 0 ? CARD_COL0_X : CARD_COL1_X);
        float ty = (float)(VIEW_Y0 + GRID_TOP_PAD + row * ROW_PITCH) - scroll_y;
        sel_x += (tx - sel_x) * 0.35f;
        sel_y += (ty - sel_y) * 0.35f;
        if (fabsf(tx - sel_x) < 0.35f) sel_x = tx;
        if (fabsf(ty - sel_y) < 0.35f) sel_y = ty;
    }

    if ((nav_edges & CRANKLAB_HOME_NAV_OK) && game_count > 0) {
        trigger_sfx(SFX_LAUNCH_CHIME);
        snprintf(out_selected_path, out_cap, "%s", games[selected].path);
        return 1;
    }
    return 0;
}

/* ---- Drawing primitives ----------------------------------------------- */

static inline void put_px_clip(uint32_t *fb, int x, int y, int cy0, int cy1, uint32_t col) {
    if ((unsigned)x < HOME_W && y >= cy0 && y < cy1) fb[y * HOME_W + x] = col;
}

static void fill_rect_clip(uint32_t *fb, int x, int y, int w, int h, int cy0, int cy1, uint32_t col) {
    if (w <= 0 || h <= 0) return;
    int x0 = x < 0 ? 0 : x;
    int y0 = y < cy0 ? cy0 : y;
    int x1 = x + w > HOME_W ? HOME_W : x + w;
    int y1 = y + h > cy1 ? cy1 : y + h;
    for (int py = y0; py < y1; py++) {
        uint32_t *row = fb + py * HOME_W;
        for (int px = x0; px < x1; px++) row[px] = col;
    }
}

static void fill_dither(uint32_t *fb, int x, int y, int w, int h, uint32_t c0, uint32_t c1) {
    int x0 = x < 0 ? 0 : x;
    int y0 = y < 0 ? 0 : y;
    int x1 = x + w > HOME_W ? HOME_W : x + w;
    int y1 = y + h > HOME_H ? HOME_H : y + h;
    for (int py = y0; py < y1; py++) {
        uint32_t *row = fb + py * HOME_W;
        for (int px = x0; px < x1; px++) {
            row[px] = (((px & 1) ^ (py & 1)) == 0 && ((px & 2) == 0)) ? c0 : c1;
        }
    }
}

static void draw_round_rect_fill_clip(uint32_t *fb, int x, int y, int w, int h, int cy0, int cy1, uint32_t col) {
    if (w < 4 || h < 4) { fill_rect_clip(fb, x, y, w, h, cy0, cy1, col); return; }
    fill_rect_clip(fb, x + 2, y, w - 4, 1, cy0, cy1, col);
    fill_rect_clip(fb, x + 1, y + 1, w - 2, 1, cy0, cy1, col);
    fill_rect_clip(fb, x, y + 2, w, h - 4, cy0, cy1, col);
    fill_rect_clip(fb, x + 1, y + h - 2, w - 2, 1, cy0, cy1, col);
    fill_rect_clip(fb, x + 2, y + h - 1, w - 4, 1, cy0, cy1, col);
}

static void draw_round_rect_border_clip(uint32_t *fb, int x, int y, int w, int h, int thick,
                                        int cy0, int cy1, uint32_t col) {
    for (int t = 0; t < thick; t++) {
        int rx = x + t, ry = y + t, rw = w - 2 * t, rh = h - 2 * t;
        if (rw < 4 || rh < 4) break;
        fill_rect_clip(fb, rx + 2, ry, rw - 4, 1, cy0, cy1, col);
        fill_rect_clip(fb, rx + 2, ry + rh - 1, rw - 4, 1, cy0, cy1, col);
        fill_rect_clip(fb, rx, ry + 2, 1, rh - 4, cy0, cy1, col);
        fill_rect_clip(fb, rx + rw - 1, ry + 2, 1, rh - 4, cy0, cy1, col);
        put_px_clip(fb, rx + 1, ry + 1, cy0, cy1, col);
        put_px_clip(fb, rx + rw - 2, ry + 1, cy0, cy1, col);
        put_px_clip(fb, rx + 1, ry + rh - 2, cy0, cy1, col);
        put_px_clip(fb, rx + rw - 2, ry + rh - 2, cy0, cy1, col);
    }
}

static void draw_text_clip(uint32_t *fb, int x, int y, int scale, int cy0, int cy1, uint32_t col, const char *str) {
    if (!str) return;
    if (scale < 1) scale = 1;
    int cx = x;
    for (const char *p = str; *p; p++) {
        if (*p == '\n') { cx = x; y += 8 * scale; continue; }
        const uint8_t *g = pd_font5x7_glyph((unsigned char)*p);
        if (g) {
            for (int c = 0; c < 5; c++) {
                for (int r = 0; r < 7; r++) {
                    if ((g[c] >> r) & 1) {
                        fill_rect_clip(fb, cx + c * scale, y + r * scale, scale, scale, cy0, cy1, col);
                    }
                }
            }
        }
        cx += 6 * scale;
    }
}

static void draw_text_centered_clip(uint32_t *fb, int cx, int y, int scale, int cy0, int cy1, uint32_t col, const char *str) {
    int len = (int)strlen(str);
    int w = len > 0 ? (len * 6 - 1) * scale : 0;
    draw_text_clip(fb, cx - w / 2, y, scale, cy0, cy1, col, str);
}

static void draw_text_wrapped_clip(uint32_t *fb, int x, int y, int max_w, int max_lines, int scale,
                                   int cy0, int cy1, uint32_t col, const char *str) {
    int chars_per_line = (max_w + scale) / (6 * scale);
    if (chars_per_line < 4) chars_per_line = 4;
    const char *p = str;
    for (int line = 0; line < max_lines && *p; line++) {
        while (*p == ' ') p++;
        if (!*p) break;
        int len = (int)strlen(p);
        int take = len <= chars_per_line ? len : chars_per_line;
        if (len > chars_per_line) {
            int sp = take;
            while (sp > 0 && p[sp] != ' ') sp--;
            if (sp > chars_per_line / 2) take = sp;
        }
        char buf[64];
        if (take >= (int)sizeof(buf)) take = (int)sizeof(buf) - 1;
        memcpy(buf, p, (size_t)take);
        buf[take] = '\0';
        if (line == max_lines - 1 && len > take && take >= 3) {
            buf[take - 3] = '.';
            buf[take - 2] = '.';
            buf[take - 1] = '.';
        }
        draw_text_centered_clip(fb, x + max_w / 2, y + line * (9 * scale), scale, cy0, cy1, col, buf);
        p += take;
    }
}

static void blit_thumb_fit(uint32_t *fb, const LCDBitmap *bm, int bx, int by, int bw, int bh,
                           int cy0, int cy1, uint32_t black, uint32_t white) {
    if (!bm || !bm->data || bm->width <= 0 || bm->height <= 0) return;
    /* Aspect-preserving fit inside (bx, by, bw, bh) */
    int dw = bw;
    int dh = (bm->height * bw) / bm->width;
    if (dh > bh) {
        dh = bh;
        dw = (bm->width * bh) / bm->height;
    }
    if (dw < 1) dw = 1;
    if (dh < 1) dh = 1;
    int ox = bx + (bw - dw) / 2;
    int oy = by + (bh - dh) / 2;

    int y_start = oy < cy0 ? cy0 - oy : 0;
    int y_end = oy + dh > cy1 ? cy1 - oy : dh;
    int x_start = ox < 0 ? -ox : 0;
    int x_end = ox + dw > HOME_W ? HOME_W - ox : dw;

    for (int py = y_start; py < y_end; py++) {
        int sy = (py * bm->height) / dh;
        const uint8_t *srow = bm->data + sy * bm->rowbytes;
        const uint8_t *mrow = bm->mask ? (bm->mask + sy * bm->rowbytes) : NULL;
        uint32_t *drow = fb + (oy + py) * HOME_W;
        for (int px = x_start; px < x_end; px++) {
            int sx = (px * bm->width) / dw;
            int byte_i = sx >> 3;
            int bit_i = 7 - (sx & 7);
            if (mrow && !((mrow[byte_i] >> bit_i) & 1)) continue;
            int is_black = (srow[byte_i] >> bit_i) & 1;
            drow[ox + px] = is_black ? black : white;
        }
    }
}

static void update_battery_pct(void) {
    time_t now = time(NULL);
    if (last_batt_check != 0 && (now - last_batt_check) < 5) return;
    last_batt_check = now;

    const char *paths[] = {
        "/sys/class/power_supply/battery/capacity",
        "/sys/class/power_supply/rk817-battery/capacity",
        "/sys/class/power_supply/BAT0/capacity"
    };
    for (size_t i = 0; i < sizeof(paths) / sizeof(paths[0]); i++) {
        FILE *f = fopen(paths[i], "r");
        if (f) {
            int v = 100;
            if (fscanf(f, "%d", &v) == 1 && v >= 0 && v <= 100) battery_pct = v;
            fclose(f);
            return;
        }
    }
}

static void draw_crank_icon(uint32_t *fb, int cx, int cy, float angle_deg, int docked, uint32_t black) {
    for (int dy = -6; dy <= 6; dy++) {
        for (int dx = -6; dx <= 6; dx++) {
            int d2 = dx * dx + dy * dy;
            if (d2 >= 25 && d2 <= 38) put_px_clip(fb, cx + dx, cy + dy, 0, HOME_H, black);
        }
    }
    fill_rect_clip(fb, cx - 1, cy - 1, 3, 3, 0, HOME_H, black);
    if (docked) {
        fill_rect_clip(fb, cx + 8, cy - 4, 2, 9, 0, HOME_H, black);
    } else {
        float rad = angle_deg * (3.14159265f / 180.0f);
        for (int r = 1; r <= 5; r++) {
            int px = cx + (int)lroundf(cosf(rad) * (float)r);
            int py = cy + (int)lroundf(sinf(rad) * (float)r);
            put_px_clip(fb, px, py, 0, HOME_H, black);
        }
    }
}

static void draw_battery_icon(uint32_t *fb, int x, int y, int pct, uint32_t black, uint32_t white) {
    fill_rect_clip(fb, x, y, 20, 10, 0, HOME_H, black);
    fill_rect_clip(fb, x + 20, y + 3, 2, 4, 0, HOME_H, black);
    fill_rect_clip(fb, x + 1, y + 1, 18, 8, 0, HOME_H, white);
    int bars = (pct * 16 + 50) / 100;
    if (bars < 1 && pct > 0) bars = 1;
    if (bars > 16) bars = 16;
    fill_rect_clip(fb, x + 2, y + 2, bars, 6, 0, HOME_H, black);
}

static void draw_grid_card(uint32_t *fb, int x, int y, int is_sel, const HomeGame *g,
                           uint32_t black, uint32_t white) {
    if (y + CARD_H <= VIEW_Y0 || y >= VIEW_Y1) return;

    draw_round_rect_fill_clip(fb, x + 2, y + 2, CARD_W, CARD_H, VIEW_Y0, VIEW_Y1, black);
    draw_round_rect_fill_clip(fb, x, y, CARD_W, CARD_H, VIEW_Y0, VIEW_Y1, white);
    draw_round_rect_border_clip(fb, x, y, CARD_W, CARD_H, 1, VIEW_Y0, VIEW_Y1, black);

    if (g->thumb) {
        blit_thumb_fit(fb, g->thumb, x + 3, y + 3, CARD_W - 6, CARD_H - 6, VIEW_Y0, VIEW_Y1, black, white);
    } else {
        /* Clean Playdate cartridge card with large title */
        fill_rect_clip(fb, x + 2, y + 2, CARD_W - 4, 14, VIEW_Y0, VIEW_Y1, black);
        for (int sx = x + 8; sx < x + CARD_W - 10; sx += 6) {
            fill_rect_clip(fb, sx, y + 5, 2, 8, VIEW_Y0, VIEW_Y1, white);
        }
        draw_text_wrapped_clip(fb, x + 8, y + 24, CARD_W - 16, 2, 2, VIEW_Y0, VIEW_Y1, black, g->title);
        draw_round_rect_fill_clip(fb, x + 20, y + CARD_H - 18, CARD_W - 40, 13, VIEW_Y0, VIEW_Y1, black);
        char sub[28];
        snprintf(sub, sizeof(sub), "%.24s", g->subtitle);
        draw_text_centered_clip(fb, x + CARD_W / 2, y + CARD_H - 15, 1, VIEW_Y0, VIEW_Y1, white, sub);
    }
    (void)is_sel;
}

void cranklab_home_draw(uint32_t *fb, uint32_t black, uint32_t white) {
    /* Boot splash for first 24 frames (~0.4s at 60fps) */
    if (boot_frame < 24) {
        fill_rect_clip(fb, 0, 0, HOME_W, HOME_H, 0, HOME_H, black);
        draw_text_centered_clip(fb, HOME_W / 2, 92, 4, 0, HOME_H, white, "playdate");
        draw_text_centered_clip(fb, HOME_W / 2, 136, 1, 0, HOME_H, white, "CRANKLAB OS FOR R36S");
        if (boot_frame >= 16) {
            int wipe_h = ((boot_frame - 16) * HOME_H) / 8;
            fill_dither(fb, 0, 0, HOME_W, wipe_h, black, white);
        }
        return;
    }

    /* Background: Playdate 2x2 dot dither */
    fill_dither(fb, 0, VIEW_Y0, HOME_W, VIEW_Y1 - VIEW_Y0, black, white);

    /* 2x2 Grid Cards */
    if (game_count > 0) {
        for (int i = 0; i < game_count; i++) {
            int col = i % GRID_COLS;
            int row = i / GRID_COLS;
            int cx = (col == 0) ? CARD_COL0_X : CARD_COL1_X;
            int cy = (int)lroundf((float)(VIEW_Y0 + GRID_TOP_PAD + row * ROW_PITCH) - scroll_y);
            draw_grid_card(fb, cx, cy, i == selected, &games[i], black, white);
        }
        /* Smooth floating selection cursor */
        int fx = (int)lroundf(sel_x);
        int fy = (int)lroundf(sel_y);
        draw_round_rect_border_clip(fb, fx - 2, fy - 2, CARD_W + 4, CARD_H + 4, 3, VIEW_Y0, VIEW_Y1, black);

        /* Right scrollbar when > 4 games */
        int total_rows = (game_count + GRID_COLS - 1) / GRID_COLS;
        if (total_rows > 2) {
            int track_x = HOME_W - 6;
            int track_y = VIEW_Y0 + 6;
            int track_h = VIEW_Y1 - VIEW_Y0 - 12;
            fill_rect_clip(fb, track_x, track_y, 3, track_h, VIEW_Y0, VIEW_Y1, white);
            draw_round_rect_border_clip(fb, track_x - 1, track_y - 1, 5, track_h + 2, 1, VIEW_Y0, VIEW_Y1, black);
            int max_scroll = (total_rows - 2) * ROW_PITCH;
            int thumb_h = (track_h * 2) / total_rows;
            if (thumb_h < 14) thumb_h = 14;
            int thumb_y = track_y + (max_scroll > 0 ? (int)((scroll_y / (float)max_scroll) * (float)(track_h - thumb_h)) : 0);
            fill_rect_clip(fb, track_x, thumb_y, 3, thumb_h, VIEW_Y0, VIEW_Y1, black);
        }
    } else {
        int bx = 46, by = 52, bw = 308, bh = 136;
        draw_round_rect_fill_clip(fb, bx + 4, by + 4, bw, bh, VIEW_Y0, VIEW_Y1, black);
        draw_round_rect_fill_clip(fb, bx, by, bw, bh, VIEW_Y0, VIEW_Y1, white);
        draw_round_rect_border_clip(fb, bx, by, bw, bh, 2, VIEW_Y0, VIEW_Y1, black);
        fill_rect_clip(fb, bx + 2, by + 2, bw - 4, 20, VIEW_Y0, VIEW_Y1, black);
        draw_text_centered_clip(fb, HOME_W / 2, by + 8, 1, VIEW_Y0, VIEW_Y1, white, "NO PLAYDATE GAMES FOUND");
        draw_text_centered_clip(fb, HOME_W / 2, by + 36, 1, VIEW_Y0, VIEW_Y1, black, "PUT .PDX.ZIP / .ZIP / .PDZ FILES IN:");
        draw_text_centered_clip(fb, HOME_W / 2, by + 54, 1, VIEW_Y0, VIEW_Y1, black, "/roms/playdate/ OR ports/playdate/games/");
        char crank_info[48];
        snprintf(crank_info, sizeof(crank_info), "CRANK: %3d DEG (%s)",
                 ((int)lroundf(cur_crank_angle) % 360 + 360) % 360,
                 cur_crank_docked ? "DOCKED" : "ACTIVE");
        draw_text_centered_clip(fb, HOME_W / 2, by + 88, 1, VIEW_Y0, VIEW_Y1, black, crank_info);
        draw_text_centered_clip(fb, HOME_W / 2, by + 108, 1, VIEW_Y0, VIEW_Y1, black, "PRESS Y TO OPEN ITCH.IO STORE");
    }

    /* Top Status Bar */
    fill_rect_clip(fb, 0, 0, HOME_W, TOP_BAR_H - 1, 0, HOME_H, white);
    fill_rect_clip(fb, 0, TOP_BAR_H - 1, HOME_W, 1, 0, HOME_H, black);
    draw_text_clip(fb, 8, 8, 1, 0, HOME_H, black, "PLAYDATE");

    char idx_buf[24];
    if (game_count > 0) snprintf(idx_buf, sizeof(idx_buf), "%d/%d", selected + 1, game_count);
    else snprintf(idx_buf, sizeof(idx_buf), "0 GAMES");
    draw_text_clip(fb, 66, 8, 1, 0, HOME_H, black, idx_buf);

    time_t now = time(NULL);
    struct tm *lt = localtime(&now);
    char clk[16] = "12:00";
    if (lt) snprintf(clk, sizeof(clk), "%02d:%02d", lt->tm_hour, lt->tm_min);
    draw_text_centered_clip(fb, HOME_W / 2, 8, 1, 0, HOME_H, black, clk);

    update_battery_pct();
    draw_crank_icon(fb, HOME_W - 44, 12, cur_crank_angle, cur_crank_docked, black);
    draw_battery_icon(fb, HOME_W - 28, 7, battery_pct, black, white);

    /* Bottom Bar: Selected Game Name + Action Hints */
    fill_rect_clip(fb, 0, VIEW_Y1, HOME_W, 1, 0, HOME_H, black);
    fill_rect_clip(fb, 0, VIEW_Y1 + 1, HOME_W, BOT_BAR_H - 1, 0, HOME_H, white);
    if (game_count > 0) {
        char title_buf[42];
        snprintf(title_buf, sizeof(title_buf), "%.38s", games[selected].title);
        if (strlen(games[selected].title) > 38) memcpy(title_buf + 35, "...", 4);
        draw_text_clip(fb, 8, VIEW_Y1 + 9, 1, 0, HOME_H, black, title_buf);
    } else {
        draw_text_clip(fb, 8, VIEW_Y1 + 9, 1, 0, HOME_H, black, "LIBRARY");
    }
    draw_text_clip(fb, HOME_W - 102, VIEW_Y1 + 9, 1, 0, HOME_H, black, "A:PLAY  Y:STORE");

    /* Error Modal Overlay */
    if (error_active) {
        int ex = 40, ey = 62, ew = 320, eh = 116;
        draw_round_rect_fill_clip(fb, ex + 4, ey + 4, ew, eh, 0, HOME_H, black);
        draw_round_rect_fill_clip(fb, ex, ey, ew, eh, 0, HOME_H, white);
        draw_round_rect_border_clip(fb, ex, ey, ew, eh, 2, 0, HOME_H, black);
        fill_rect_clip(fb, ex + 2, ey + 2, ew - 4, 18, 0, HOME_H, black);
        draw_text_centered_clip(fb, HOME_W / 2, ey + 7, 1, 0, HOME_H, white, "CANNOT LAUNCH GAME");
        draw_text_wrapped_clip(fb, ex + 12, ey + 34, ew - 24, 3, 1, 0, HOME_H, black, error_text);
        draw_text_centered_clip(fb, HOME_W / 2, ey + 92, 1, 0, HOME_H, black, "PRESS A OR B TO CLOSE");
    }
}

void cranklab_home_audio(int16_t *out_stereo, size_t frames) {
    if (!out_stereo || frames == 0) return;
    for (size_t i = 0; i < frames; i++) {
        int16_t s = 0;
        if (sfx_kind != SFX_NONE && sfx_pos < sfx_len) {
            float t = (float)sfx_pos / SAMPLE_RATE_HZ;
            float env = 1.0f - (float)sfx_pos / (float)sfx_len;
            float freq = 880.0f;
            if (sfx_kind == SFX_CRANK_CLICK) {
                freq = 1250.0f - 450.0f * ((float)sfx_pos / (float)sfx_len);
                env *= env;
            } else if (sfx_kind == SFX_MENU_TICK) {
                freq = 980.0f;
                env *= env;
            } else if (sfx_kind == SFX_LAUNCH_CHIME) {
                freq = (sfx_pos < sfx_len / 2) ? 659.25f : 987.77f;
            }
            float wave = sinf(2.0f * 3.14159265f * freq * t);
            s = (int16_t)(wave * env * 4800.0f);
            sfx_pos++;
            if (sfx_pos >= sfx_len) sfx_kind = SFX_NONE;
        }
        out_stereo[i * 2] = s;
        out_stereo[i * 2 + 1] = s;
    }
}
