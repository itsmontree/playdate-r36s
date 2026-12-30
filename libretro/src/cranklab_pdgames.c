#include "cranklab_pdgames.h"

#include "crank_host.h"
#include "cranklab_content.h"
#include "cranklab_http.h"
#include "cranklab_native_disabled.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#define MAX_CATALOG 8192
#define MAX_INSTALLED 1024

typedef struct {
    int id;
    char kind[16];
    char source[512];
    char upload[32];
    int demo;
} CatalogEntry;

typedef struct {
    int id;
    char directory[128];
    int demo;
} InstalledEntry;

typedef struct {
    int id;
    char state[32];
    char label[64];
    char message[256];
    int busy;
    uint64_t received;
    uint64_t total;
} LauncherStatus;

static char g_root[CRANKLAB_PATH_MAX];
static CatalogEntry g_catalog[MAX_CATALOG];
static int g_catalog_count = 0;
static InstalledEntry g_installed[MAX_INSTALLED];
static int g_installed_count = 0;

static uint32_t g_session = 0;
static LauncherStatus g_current;
static LauncherStatus g_result;
static CatalogEntry g_selected_plan;
static CatalogEntry g_work_plan;
static uint32_t g_work_session = 0;
static int g_work_id = 0;
static int g_work_demo = 0;
static int g_work_download = 0;
static int g_auto_launch = 0;
static int g_pending_id = 0;
static char g_installed_path[CRANKLAB_PATH_MAX];
static char g_launch_path[CRANKLAB_PATH_MAX];

static pthread_t g_thread;
static int g_thread_active = 0;
static volatile int g_cancel = 0;
static volatile int g_done = 0;
static volatile int g_stage = 0;
static volatile uint64_t g_received = 0;
static volatile uint64_t g_total = 0;

static uint32_t g_last_reply_session = 0;
static int g_last_reply_id = -1;
static int g_last_reply_busy = -1;
static int g_last_reply_stage = -1;
static uint64_t g_last_reply_recv = 0;
static char g_last_reply_state[32];

/* ---- Minimal helpers -------------------------------------------------- */

static int is_dir(const char *path) {
    struct stat st;
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

static char *read_text_file(const char *path, size_t max_bytes) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return NULL; }
    long sz = ftell(f);
    if (sz < 0) sz = 0;
    if ((size_t)sz > max_bytes) sz = (long)max_bytes;
    fseek(f, 0, SEEK_SET);
    char *buf = malloc((size_t)sz + 1);
    if (!buf) { fclose(f); return NULL; }
    size_t got = sz > 0 ? fread(buf, 1, (size_t)sz, f) : 0;
    buf[got] = '\0';
    fclose(f);
    return buf;
}

static void json_escape(const char *in, char *out, size_t cap) {
    size_t j = 0;
    if (!in) { if (cap) out[0] = '\0'; return; }
    for (size_t i = 0; in[i] && j + 2 < cap; i++) {
        unsigned char c = (unsigned char)in[i];
        if (c == '"' || c == '\\') { out[j++] = '\\'; out[j++] = (char)c; }
        else if (c == '\n' || c == '\r' || c == '\t') { out[j++] = ' '; }
        else if (c >= 32) { out[j++] = (char)c; }
    }
    out[j] = '\0';
}

static void url_encode(const char *in, char *out, size_t cap) {
    static const char hex[] = "0123456789ABCDEF";
    size_t j = 0;
    for (size_t i = 0; in[i] && j + 4 < cap; i++) {
        unsigned char c = (unsigned char)in[i];
        if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            out[j++] = (char)c;
        } else {
            out[j++] = '%';
            out[j++] = hex[(c >> 4) & 0xF];
            out[j++] = hex[c & 0xF];
        }
    }
    out[j] = '\0';
}

static void strip_trailing_slash(char *s) {
    size_t n = strlen(s);
    while (n > 0 && s[n - 1] == '/') s[--n] = '\0';
}

static int is_https_url(const char *s) {
    return s && strncmp(s, "https://", 8) == 0 && strlen(s) < 510;
}

static int is_itch_url(const char *s) {
    if (!is_https_url(s)) return 0;
    const char *p = s + 8;
    const char *slash = strchr(p, '/');
    if (!slash || slash == p || !slash[1]) return 0;
    size_t host_len = (size_t)(slash - p);
    const char *itch = ".itch.io";
    return host_len > 8 && strncmp(p + host_len - 8, itch, 8) == 0;
}

static void remove_tree(const char *path) {
    struct stat st;
    if (lstat(path, &st) != 0) return;
    if (S_ISDIR(st.st_mode)) {
        DIR *d = opendir(path);
        if (d) {
            struct dirent *e;
            while ((e = readdir(d)) != NULL) {
                if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
                char child[CRANKLAB_PATH_MAX];
                snprintf(child, sizeof(child), "%s/%s", path, e->d_name);
                remove_tree(child);
            }
            closedir(d);
        }
        rmdir(path);
    } else {
        unlink(path);
    }
}

/* ---- Simple JSON extractors ------------------------------------------- */

static const char *skip_ws(const char *p) {
    while (*p && isspace((unsigned char)*p)) p++;
    return p;
}

/* Reads a JSON string starting at `"`, decodes `\/` and `\"` and `\\`. */
static const char *parse_json_str(const char *p, char *out, size_t cap) {
    p = skip_ws(p);
    if (*p != '"') return NULL;
    p++;
    size_t j = 0;
    while (*p && *p != '"') {
        if (*p == '\\' && p[1]) {
            p++;
            char c = *p;
            if (c == 'n') c = '\n';
            else if (c == 'r') c = '\r';
            else if (c == 't') c = '\t';
            else if (c == 'u' && p[1] && p[2] && p[3] && p[4]) {
                p += 4;
                c = '?';
            }
            if (j + 1 < cap) out[j++] = c;
        } else {
            if (j + 1 < cap) out[j++] = *p;
        }
        p++;
    }
    out[j] = '\0';
    return *p == '"' ? p + 1 : NULL;
}

/* Finds `"key":` inside a bounded object region [start, end). */
static const char *find_json_key(const char *start, const char *end, const char *key) {
    char pat[96];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    size_t plen = strlen(pat);
    const char *p = start;
    while (p + plen < end) {
        const char *hit = strstr(p, pat);
        if (!hit || hit >= end) return NULL;
        const char *after = skip_ws(hit + plen);
        if (after < end && *after == ':') return skip_ws(after + 1);
        p = hit + 1;
    }
    return NULL;
}

static int json_get_string(const char *obj, const char *end, const char *key, char *out, size_t cap) {
    out[0] = '\0';
    const char *v = find_json_key(obj, end, key);
    if (!v || v >= end || *v != '"') return 0;
    return parse_json_str(v, out, cap) != NULL;
}

static int json_get_int(const char *obj, const char *end, const char *key, int def) {
    const char *v = find_json_key(obj, end, key);
    if (!v || v >= end) return def;
    if (*v == '"') return atoi(v + 1);
    if (isdigit((unsigned char)*v) || *v == '-') return atoi(v);
    return def;
}

static int json_get_bool(const char *obj, const char *end, const char *key) {
    const char *v = find_json_key(obj, end, key);
    if (!v || v >= end) return 0;
    return strncmp(v, "true", 4) == 0;
}

/* ---- Catalog & Library ------------------------------------------------ */

static CatalogEntry *find_catalog(int id) {
    for (int i = 0; i < g_catalog_count; i++) {
        if (g_catalog[i].id == id) return &g_catalog[i];
    }
    return NULL;
}

static void upsert_catalog(const CatalogEntry *entry) {
    CatalogEntry *existing = find_catalog(entry->id);
    if (existing) { *existing = *entry; return; }
    if (g_catalog_count < MAX_CATALOG) g_catalog[g_catalog_count++] = *entry;
}

static InstalledEntry *find_installed(int id) {
    for (int i = 0; i < g_installed_count; i++) {
        if (g_installed[i].id == id) return &g_installed[i];
    }
    return NULL;
}

static void upsert_installed(int id, const char *dir, int demo) {
    InstalledEntry *existing = find_installed(id);
    if (existing) {
        snprintf(existing->directory, sizeof(existing->directory), "%s", dir);
        existing->demo = demo;
        return;
    }
    if (g_installed_count < MAX_INSTALLED) {
        InstalledEntry *e = &g_installed[g_installed_count++];
        e->id = id;
        snprintf(e->directory, sizeof(e->directory), "%s", dir);
        e->demo = demo;
    }
}

static void load_catalog(void) {
    g_catalog_count = 0;
    char path[CRANKLAB_PATH_MAX];
    snprintf(path, sizeof(path), "%s/launcher-catalog.json", g_root);
    char *text = read_text_file(path, 4u * 1024u * 1024u);
    if (!text) return;

    const char *end = text + strlen(text);
    const char *games = find_json_key(text, end, "games");
    if (!games || *games != '{') { free(text); return; }
    const char *p = games + 1;
    while (p < end) {
        p = skip_ws(p);
        if (*p == '}' || !*p) break;
        if (*p == ',') { p++; continue; }
        char id_str[32];
        const char *after_key = parse_json_str(p, id_str, sizeof(id_str));
        if (!after_key) break;
        p = skip_ws(after_key);
        if (*p != ':') break;
        p = skip_ws(p + 1);
        if (*p != '{') break;
        const char *obj_end = strchr(p, '}');
        if (!obj_end) break;

        CatalogEntry e;
        memset(&e, 0, sizeof(e));
        e.id = atoi(id_str);
        json_get_string(p, obj_end + 1, "kind", e.kind, sizeof(e.kind));
        json_get_string(p, obj_end + 1, "source", e.source, sizeof(e.source));
        json_get_string(p, obj_end + 1, "upload", e.upload, sizeof(e.upload));
        e.demo = json_get_bool(p, obj_end + 1, "demo");
        strip_trailing_slash(e.source);
        if (e.id > 0 && is_https_url(e.source)) upsert_catalog(&e);
        p = obj_end + 1;
    }
    free(text);
}

static void load_library(void) {
    g_installed_count = 0;
    char path[CRANKLAB_PATH_MAX];
    snprintf(path, sizeof(path), "%s/launcher-library.json", g_root);
    char *text = read_text_file(path, 1u * 1024u * 1024u);
    if (!text) return;

    const char *end = text + strlen(text);
    const char *p = skip_ws(text);
    if (*p != '{') { free(text); return; }
    p++;
    while (p < end) {
        p = skip_ws(p);
        if (*p == '}' || !*p) break;
        if (*p == ',') { p++; continue; }
        char id_str[32];
        const char *after_key = parse_json_str(p, id_str, sizeof(id_str));
        if (!after_key) break;
        p = skip_ws(after_key);
        if (*p != ':') break;
        p = skip_ws(p + 1);
        if (*p != '{') break;
        const char *obj_end = strchr(p, '}');
        if (!obj_end) break;

        int id = atoi(id_str);
        char dir[128];
        json_get_string(p, obj_end + 1, "directory", dir, sizeof(dir));
        int demo = json_get_bool(p, obj_end + 1, "demo");
        if (id > 0 && dir[0] && dir[0] != '.' && !strchr(dir, '/') && !strchr(dir, '\\')) {
            char full[CRANKLAB_PATH_MAX];
            snprintf(full, sizeof(full), "%s/games/%s", g_root, dir);
            if (is_dir(full)) upsert_installed(id, dir, demo);
        }
        p = obj_end + 1;
    }
    free(text);
}

static void save_library(void) {
    char path[CRANKLAB_PATH_MAX], tmp[CRANKLAB_PATH_MAX];
    snprintf(path, sizeof(path), "%s/launcher-library.json", g_root);
    snprintf(tmp, sizeof(tmp), "%s/launcher-library.json.tmp", g_root);
    FILE *f = fopen(tmp, "wb");
    if (!f) return;
    fputs("{", f);
    for (int i = 0; i < g_installed_count; i++) {
        char esc[256];
        json_escape(g_installed[i].directory, esc, sizeof(esc));
        fprintf(f, "%s\"%d\":{\"directory\":\"%s\",\"demo\":%s}",
                i ? "," : "", g_installed[i].id, esc, g_installed[i].demo ? "true" : "false");
    }
    fputs("}", f);
    if (fclose(f) == 0) rename(tmp, path);
    else unlink(tmp);
}

/* ---- itch.io HTML resolution ------------------------------------------ */

static int extract_attr_value(const char *start, const char *end, const char *attr_prefix, char *out, size_t cap) {
    const char *hit = strstr(start, attr_prefix);
    if (!hit || hit >= end) return 0;
    hit += strlen(attr_prefix);
    if (hit >= end || (*hit != '"' && *hit != '\'')) return 0;
    char quote = *hit++;
    size_t j = 0;
    while (hit < end && *hit != quote && j + 1 < cap) out[j++] = *hit++;
    out[j] = '\0';
    return j > 0;
}

static int extract_csrf(const char *html, char *out, size_t cap) {
    out[0] = '\0';
    const char *p = html;
    while ((p = strstr(p, "<meta")) != NULL) {
        const char *gt = strchr(p, '>');
        if (!gt) break;
        char name_val[64] = "";
        if ((extract_attr_value(p, gt, "name=", name_val, sizeof(name_val)) && strcmp(name_val, "csrf_token") == 0)) {
            if (extract_attr_value(p, gt, "content=", out, cap)) return 1;
        }
        p = gt + 1;
    }
    return 0;
}

static int extract_upload_id(const char *html, const char *preferred_upload, int *out_demo, char *out, size_t cap) {
    out[0] = '\0';
    if (preferred_upload && preferred_upload[0]) {
        char pat1[64], pat2[64];
        snprintf(pat1, sizeof(pat1), "data-upload_id=\"%s\"", preferred_upload);
        snprintf(pat2, sizeof(pat2), "data-upload_id='%s'", preferred_upload);
        if (strstr(html, pat1) || strstr(html, pat2)) {
            snprintf(out, cap, "%s", preferred_upload);
            return 1;
        }
    }
    const char *p = html;
    while ((p = strstr(p, "<a")) != NULL) {
        const char *gt = strchr(p, '>');
        if (!gt) break;
        if (strstr(p, "download_btn") < gt && strstr(p, "download_btn") != NULL) {
            char uid[32] = "";
            if (extract_attr_value(p, gt, "data-upload_id=", uid, sizeof(uid))) {
                const char *region = gt + 1;
                const char *next_up = strstr(region, "<div class=\"upload\">");
                size_t rlen = next_up ? (size_t)(next_up - region) : 1500;
                if (rlen > 1500) rlen = 1500;
                char name[256] = "";
                extract_attr_value(region, region + rlen, "title=", name, sizeof(name));
                for (char *c = name; *c; c++) *c = (char)tolower((unsigned char)*c);
                if (strstr(name, ".pdx") || strstr(name, "playdate")) {
                    snprintf(out, cap, "%s", uid);
                    if (strstr(name, "demo") && out_demo) *out_demo = 1;
                    return 1;
                }
            }
        }
        p = gt + 1;
    }
    return 0;
}

static int resolve_itch_url(CatalogEntry *plan, const char *cookie_jar, char *out_url, size_t out_cap, char *err, size_t err_cap) {
    char *html = NULL;
    size_t html_sz = 0;
    if (cranklab_http_request(plan->source, NULL, NULL, cookie_jar, NULL, &html, &html_sz, &g_cancel, &g_received, &g_total, err, err_cap) != 0 || !html) {
        free(html);
        return -1;
    }

    char csrf[512] = "";
    extract_csrf(html, csrf, sizeof(csrf));

    char page[512];
    snprintf(page, sizeof(page), "%s", plan->source);

    const char *init_pos = strstr(html, "init_ViewGame(");
    if (!init_pos) init_pos = strstr(html, "init_ViewHtmlGame(");
    if (init_pos) {
        const char *brace = strchr(init_pos, '{');
        const char *semi = strstr(init_pos, ");");
        if (brace && semi && semi > brace) {
            int price = json_get_int(brace, semi, "actual_price", 0);
            if (!price) price = json_get_int(brace, semi, "min_price", 0);
            if (price > 0) {
                plan->demo = 1;
            } else if (json_get_bool(brace, semi, "generate_download_url")) {
                char dl_ep[600], csrf_enc[1024], post[1060];
                snprintf(dl_ep, sizeof(dl_ep), "%s/download_url", plan->source);
                url_encode(csrf, csrf_enc, sizeof(csrf_enc));
                snprintf(post, sizeof(post), "csrf_token=%s", csrf_enc);
                char *reply = NULL;
                size_t rsz = 0;
                if (cranklab_http_request(dl_ep, post, plan->source, cookie_jar, NULL, &reply, &rsz, &g_cancel, &g_received, &g_total, err, err_cap) == 0 && reply) {
                    char next_page[512] = "";
                    if (json_get_string(reply, reply + rsz, "url", next_page, sizeof(next_page)) && is_https_url(next_page)) {
                        char *html2 = NULL;
                        size_t sz2 = 0;
                        if (cranklab_http_request(next_page, NULL, plan->source, cookie_jar, NULL, &html2, &sz2, &g_cancel, &g_received, &g_total, err, err_cap) == 0 && html2) {
                            free(html);
                            html = html2;
                            html_sz = sz2;
                            snprintf(page, sizeof(page), "%s", next_page);
                            char csrf2[512] = "";
                            if (extract_csrf(html, csrf2, sizeof(csrf2))) snprintf(csrf, sizeof(csrf), "%s", csrf2);
                        } else {
                            free(html2);
                        }
                    }
                }
                free(reply);
            }
        }
    }

    char upload[32] = "";
    if (!extract_upload_id(html, plan->upload, &plan->demo, upload, sizeof(upload))) {
        free(html);
        out_url[0] = '\0';
        return 0; /* no public upload found */
    }
    free(html);

    char endpoint[700], csrf_enc[1024], post[1060];
    snprintf(endpoint, sizeof(endpoint), "%s/file/%s?source=%s&as_props=1",
             plan->source, upload, plan->demo ? "view_game" : "game_download");
    url_encode(csrf, csrf_enc, sizeof(csrf_enc));
    snprintf(post, sizeof(post), "csrf_token=%s", csrf_enc);

    char *reply = NULL;
    size_t rsz = 0;
    if (cranklab_http_request(endpoint, post, page, cookie_jar, NULL, &reply, &rsz, &g_cancel, &g_received, &g_total, err, err_cap) != 0 || !reply) {
        free(reply);
        return -1;
    }
    out_url[0] = '\0';
    json_get_string(reply, reply + rsz, "url", out_url, out_cap);
    free(reply);
    return is_https_url(out_url) ? 0 : -1;
}

/* ---- Worker Thread ---------------------------------------------------- */

static void *worker_main(void *unused) {
    (void)unused;
    char err[256] = "";
    char cookie_jar[128];
    snprintf(cookie_jar, sizeof(cookie_jar), "/tmp/cranklab_itch_%d.cookies", (int)getpid());
    char archive[CRANKLAB_PATH_MAX];
    snprintf(archive, sizeof(archive), "%s/.launcher-download.zip", g_root);

    memset(&g_result, 0, sizeof(g_result));
    g_result.id = g_work_id;
    g_installed_path[0] = '\0';

    if (!g_work_download) {
        char url[128];
        snprintf(url, sizeof(url), "https://pdgamez.com/game/%d.json", g_work_id);
        char *body = NULL;
        size_t sz = 0;
        if (cranklab_http_request(url, NULL, NULL, NULL, NULL, &body, &sz, &g_cancel, &g_received, &g_total, err, sizeof(err)) != 0 || !body) {
            snprintf(g_result.state, sizeof(g_result.state), "error");
            snprintf(g_result.label, sizeof(g_result.label), "Retry");
            snprintf(g_result.message, sizeof(g_result.message), "%s", err[0] ? err : "Game source unavailable");
        } else {
            char itch[512] = "", cat[512] = "";
            const char *urls = find_json_key(body, body + sz, "urls");
            if (urls) {
                json_get_string(urls, body + sz, "itch", itch, sizeof(itch));
                json_get_string(urls, body + sz, "catalog", cat, sizeof(cat));
            }
            strip_trailing_slash(itch);
            strip_trailing_slash(cat);
            if (is_itch_url(itch)) {
                snprintf(g_work_plan.kind, sizeof(g_work_plan.kind), "itch");
                snprintf(g_work_plan.source, sizeof(g_work_plan.source), "%s", itch);
                snprintf(g_result.state, sizeof(g_result.state), "ready");
                snprintf(g_result.label, sizeof(g_result.label), "Download & Play");
                snprintf(g_result.message, sizeof(g_result.message), "Download public PDX from itch.io");
            } else {
                snprintf(g_work_plan.kind, sizeof(g_work_plan.kind), "publisher");
                snprintf(g_work_plan.source, sizeof(g_work_plan.source), "%s", cat);
                snprintf(g_result.state, sizeof(g_result.state), "unavailable");
                snprintf(g_result.label, sizeof(g_result.label), "Publisher link");
                snprintf(g_result.message, sizeof(g_result.message), "No free itch.io package; copy PDX manually");
            }
        }
        free(body);
    } else {
        char dl_url[2048] = "";
        int rc = 0;
        g_stage = 0;
        if (strcmp(g_work_plan.kind, "direct") == 0) {
            snprintf(dl_url, sizeof(dl_url), "%s", g_work_plan.source);
        } else {
            rc = resolve_itch_url(&g_work_plan, cookie_jar, dl_url, sizeof(dl_url), err, sizeof(err));
        }

        if (rc != 0) {
            snprintf(g_result.state, sizeof(g_result.state), "error");
            snprintf(g_result.label, sizeof(g_result.label), "Retry download");
            snprintf(g_result.message, sizeof(g_result.message), "%s", err[0] ? err : "Failed to query itch.io");
        } else if (!dl_url[0]) {
            snprintf(g_result.state, sizeof(g_result.state), "unavailable");
            snprintf(g_result.label, sizeof(g_result.label), "Publisher link");
            snprintf(g_result.message, sizeof(g_result.message), "No public PDX ZIP found on itch.io");
        } else {
            g_stage = 1;
            if (cranklab_http_request(dl_url, NULL, g_work_plan.source, cookie_jar, archive, NULL, NULL, &g_cancel, &g_received, &g_total, err, sizeof(err)) != 0) {
                snprintf(g_result.state, sizeof(g_result.state), "error");
                snprintf(g_result.label, sizeof(g_result.label), "Retry download");
                snprintf(g_result.message, sizeof(g_result.message), "%s", err[0] ? err : "Download failed");
            } else {
                g_stage = 2;
                char extract_root[CRANKLAB_PATH_MAX], pdx_out[CRANKLAB_PATH_MAX];
                snprintf(extract_root, sizeof(extract_root), "%s/.extract", g_root);
                remove_tree(extract_root);
                cranklab_mkdirs(extract_root);

                char rerr[512] = "";
                if (!cranklab_resolve_content(archive, extract_root, pdx_out, sizeof(pdx_out), rerr, sizeof(rerr))) {
                    snprintf(g_result.state, sizeof(g_result.state), "error");
                    snprintf(g_result.label, sizeof(g_result.label), "Retry download");
                    snprintf(g_result.message, sizeof(g_result.message), "%s", rerr[0] ? rerr : "Invalid PDX ZIP");
                } else if (!cranklab_lua_content_supported(pdx_out, rerr, sizeof(rerr))) {
                    snprintf(g_result.state, sizeof(g_result.state), "unavailable");
                    snprintf(g_result.label, sizeof(g_result.label), "C game unsupported");
                    snprintf(g_result.message, sizeof(g_result.message), "Lua-only core: native ARM pdex.bin not supported");
                } else {
                    char dest[CRANKLAB_PATH_MAX];
                    snprintf(dest, sizeof(dest), "%s/games/pdgame-%d", g_root, g_work_id);
                    remove_tree(dest);
                    if (rename(pdx_out, dest) == 0) {
                        /* Best-effort: if no .pdi thumbnail exists in the extracted folder, fetch one from pdgamez.com */
                        char chk[CRANKLAB_PATH_MAX];
                        struct stat tst;
                        int has_pdi = 0;
                        const char *cand[] = { "card.pdi", "launchImage.pdi", "icon.pdi", "launcher/card.pdi", "images/card.pdi", "images/launcher/card.pdi" };
                        for (size_t ci = 0; ci < sizeof(cand) / sizeof(cand[0]); ci++) {
                            snprintf(chk, sizeof(chk), "%s/%s", dest, cand[ci]);
                            if (stat(chk, &tst) == 0 && S_ISREG(tst.st_mode)) { has_pdi = 1; break; }
                        }
                        if (!has_pdi) {
                            char jurl[128], jerr[128] = "";
                            char *jbody = NULL;
                            size_t jsz = 0;
                            snprintf(jurl, sizeof(jurl), "https://pdgamez.com/game/%d.json", g_work_id);
                            if (cranklab_http_request(jurl, NULL, NULL, NULL, NULL, &jbody, &jsz, &g_cancel, &g_received, &g_total, jerr, sizeof(jerr)) == 0 && jbody) {
                                char thumb_url[512] = "";
                                const char *imgs = find_json_key(jbody, jbody + jsz, "images");
                                const char *search_start = imgs ? imgs : jbody;
                                if (!json_get_string(search_start, jbody + jsz, "card", thumb_url, sizeof(thumb_url)) &&
                                    !json_get_string(search_start, jbody + jsz, "icon", thumb_url, sizeof(thumb_url))) {
                                    json_get_string(search_start, jbody + jsz, "launchImage", thumb_url, sizeof(thumb_url));
                                }
                                if (is_https_url(thumb_url) && strstr(thumb_url, ".pdi")) {
                                    char thumb_dst[CRANKLAB_PATH_MAX];
                                    snprintf(thumb_dst, sizeof(thumb_dst), "%s/pdgames_thumb.pdi", dest);
                                    cranklab_http_request(thumb_url, NULL, NULL, NULL, thumb_dst, NULL, NULL, &g_cancel, &g_received, &g_total, jerr, sizeof(jerr));
                                }
                            }
                            free(jbody);
                        }
                        snprintf(g_installed_path, sizeof(g_installed_path), "%s", dest);
                        g_work_demo = g_work_plan.demo;
                        snprintf(g_result.state, sizeof(g_result.state), "installed");
                        snprintf(g_result.label, sizeof(g_result.label), "%s", g_work_demo ? "Run demo" : "Run game");
                        snprintf(g_result.message, sizeof(g_result.message), "Installed; available offline");
                    } else {
                        snprintf(g_result.state, sizeof(g_result.state), "error");
                        snprintf(g_result.label, sizeof(g_result.label), "Retry download");
                        snprintf(g_result.message, sizeof(g_result.message), "Failed to save game to SD card");
                    }
                }
                remove_tree(extract_root);
            }
        }
        unlink(archive);
    }
    unlink(cookie_jar);
    g_done = 1;
    return NULL;
}

static void start_worker(int download) {
    if (g_thread_active) return;
    g_work_plan = g_selected_plan;
    g_work_session = g_session;
    g_work_id = g_current.id;
    g_work_demo = g_work_plan.demo;
    g_work_download = download;
    g_auto_launch = download;
    g_cancel = 0;
    g_done = 0;
    g_stage = 0;
    g_received = 0;
    g_total = 0;
    g_installed_path[0] = '\0';
    g_current.busy = 1;
    snprintf(g_current.state, sizeof(g_current.state), "checking");
    snprintf(g_current.label, sizeof(g_current.label), "%s", download ? "Preparing..." : "Checking...");
    if (pthread_create(&g_thread, NULL, worker_main, NULL) == 0) {
        g_thread_active = 1;
    } else {
        g_current.busy = 0;
        snprintf(g_current.state, sizeof(g_current.state), "error");
        snprintf(g_current.label, sizeof(g_current.label), "Retry download");
        snprintf(g_current.message, sizeof(g_current.message), "Cannot start download thread");
    }
}

static void select_game(int id) {
    memset(&g_current, 0, sizeof(g_current));
    g_current.id = id;
    g_launch_path[0] = '\0';
    g_auto_launch = 0;
    memset(&g_selected_plan, 0, sizeof(g_selected_plan));

    InstalledEntry *inst = find_installed(id);
    if (inst) {
        char full[CRANKLAB_PATH_MAX];
        snprintf(full, sizeof(full), "%s/games/%s", g_root, inst->directory);
        if (is_dir(full)) {
            snprintf(g_current.state, sizeof(g_current.state), "installed");
            snprintf(g_current.label, sizeof(g_current.label), "%s", inst->demo ? "Run demo" : "Run game");
            snprintf(g_current.message, sizeof(g_current.message), "Installed; available offline");
            return;
        }
    }

    CatalogEntry *cat = find_catalog(id);
    if (cat) g_selected_plan = *cat;
    if (!g_selected_plan.source[0]) {
        start_worker(0);
        return;
    }
    int ready = (strcmp(g_selected_plan.kind, "direct") == 0) ||
                (strcmp(g_selected_plan.kind, "itch") == 0 && is_itch_url(g_selected_plan.source));
    snprintf(g_current.state, sizeof(g_current.state), "%s", ready ? "ready" : "unavailable");
    snprintf(g_current.label, sizeof(g_current.label), "%s", ready ? (g_selected_plan.demo ? "Download demo" : "Download & Play") : "Publisher link");
    snprintf(g_current.message, sizeof(g_current.message), "%s", ready ? "Downloads public PDX from itch.io" : "Copy PDX to ports/playdate/games/");
}

static void handle_command(uint32_t session, int id, const char *action) {
    if (session != g_session) {
        g_session = session;
        g_auto_launch = 0;
        g_pending_id = 0;
        g_launch_path[0] = '\0';
        if (g_thread_active) g_cancel = 1;
    }
    if (strcmp(action, "inspect") == 0) {
        if (g_thread_active) {
            g_pending_id = id;
            memset(&g_current, 0, sizeof(g_current));
            g_current.id = id;
            g_auto_launch = 0;
            g_cancel = 1;
        } else {
            select_game(id);
        }
    } else if (strcmp(action, "leave") == 0) {
        g_current.id = 0;
        g_pending_id = 0;
        g_auto_launch = 0;
        g_launch_path[0] = '\0';
    } else if (id == g_current.id && strcmp(action, "cancel") == 0 && g_thread_active) {
        g_cancel = 1;
        g_auto_launch = 0;
    } else if (id == g_current.id && strcmp(action, "play") == 0 && !g_thread_active) {
        InstalledEntry *inst = find_installed(id);
        if (inst) {
            char full[CRANKLAB_PATH_MAX];
            snprintf(full, sizeof(full), "%s/games/%s", g_root, inst->directory);
            if (is_dir(full)) {
                snprintf(g_launch_path, sizeof(g_launch_path), "%s", full);
                return;
            }
        }
        if (strcmp(g_current.state, "ready") == 0 || strcmp(g_current.state, "error") == 0) {
            if (!g_selected_plan.source[0]) select_game(id);
            else start_worker(1);
        }
    }
}

void cranklab_pdgames_init(const char *root_dir) {
    snprintf(g_root, sizeof(g_root), "%s", root_dir ? root_dir : ".");
    char games_dir[CRANKLAB_PATH_MAX];
    snprintf(games_dir, sizeof(games_dir), "%s/games", g_root);
    cranklab_mkdirs(games_dir);

    load_catalog();
    load_library();

    g_session = 0;
    memset(&g_current, 0, sizeof(g_current));
    g_launch_path[0] = '\0';
    g_last_reply_id = -1;
}

void cranklab_pdgames_shutdown(void) {
    if (g_thread_active) {
        g_cancel = 1;
        pthread_join(g_thread, NULL);
        g_thread_active = 0;
    }
}

int cranklab_pdgames_tick(char *out_launch_path, size_t out_cap) {
    /* Drain FIFO requests from PDGames Lua adapter */
    char req[256];
    for (int i = 0; i < 8; i++) {
        uint32_t need = crank_launcher_request(req, sizeof(req));
        if (need == 0 || need > sizeof(req)) break;
        uint32_t sess = 0;
        int id = 0;
        char action[32] = "";
        const char *end = req + strlen(req);
        sess = (uint32_t)json_get_int(req, end, "session", 0);
        id = json_get_int(req, end, "id", 0);
        json_get_string(req, end, "action", action, sizeof(action));
        if (sess && action[0]) handle_command(sess, id, action);
    }

    if (g_thread_active && g_done) {
        pthread_join(g_thread, NULL);
        g_thread_active = 0;
        if (g_installed_path[0]) {
            char dir_name[128];
            snprintf(dir_name, sizeof(dir_name), "pdgame-%d", g_work_id);
            upsert_installed(g_work_id, dir_name, g_work_demo);
            save_library();
            if (g_auto_launch && g_work_session == g_session && g_current.id == g_work_id) {
                snprintf(g_launch_path, sizeof(g_launch_path), "%s", g_installed_path);
            }
        }
        if (g_work_session == g_session && g_current.id == g_work_id) {
            g_current = g_result;
            g_selected_plan = g_work_plan;
            if (g_cancel && !g_installed_path[0]) {
                snprintf(g_current.state, sizeof(g_current.state), "ready");
                snprintf(g_current.label, sizeof(g_current.label), "Download & Play");
                snprintf(g_current.message, sizeof(g_current.message), "Cancelled; press A to retry");
            } else if (g_work_plan.source[0]) {
                upsert_catalog(&g_work_plan);
            }
        }
        if (g_pending_id) {
            int next_id = g_pending_id;
            g_pending_id = 0;
            select_game(next_id);
        }
    }

    /* Push status update only when something changed */
    if (g_session) {
        int busy = g_thread_active;
        int st = g_stage;
        uint64_t rcv = g_received;
        if (g_session != g_last_reply_session || g_current.id != g_last_reply_id ||
            busy != g_last_reply_busy || st != g_last_reply_stage ||
            strcmp(g_current.state, g_last_reply_state) != 0 ||
            (busy && (rcv / 16384) != (g_last_reply_recv / 16384))) {
            LauncherStatus s = g_current;
            s.busy = busy;
            if (busy && g_current.id == g_work_id) {
                s.received = rcv;
                s.total = g_total;
                snprintf(s.message, sizeof(s.message), "%s",
                         g_cancel ? "Cancelling..." :
                         st == 2 ? "Validating and installing..." :
                         st == 1 ? "Downloading..." : "Querying itch.io...");
            }
            char esc_msg[512], esc_lbl[128], json[1024];
            json_escape(s.message, esc_msg, sizeof(esc_msg));
            json_escape(s.label, esc_lbl, sizeof(esc_lbl));
            snprintf(json, sizeof(json),
                     "{\"id\":%d,\"state\":\"%s\",\"label\":\"%s\",\"message\":\"%s\",\"busy\":%s,\"received\":%llu,\"total\":%llu}",
                     s.id, s.state, esc_lbl, esc_msg, s.busy ? "true" : "false",
                     (unsigned long long)s.received, (unsigned long long)s.total);
            crank_launcher_reply(g_session, json);
            g_last_reply_session = g_session;
            g_last_reply_id = g_current.id;
            g_last_reply_busy = busy;
            g_last_reply_stage = st;
            g_last_reply_recv = rcv;
            snprintf(g_last_reply_state, sizeof(g_last_reply_state), "%s", g_current.state);
        }
    }

    if (g_launch_path[0]) {
        snprintf(out_launch_path, out_cap, "%s", g_launch_path);
        g_launch_path[0] = '\0';
        return 1;
    }
    return 0;
}
