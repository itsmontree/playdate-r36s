#include "cranklab_http.h"
#include "pd_http_backend.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

extern int pd_host_should_stop(void);

static volatile unsigned int tmp_seq = 0;

static void make_tmp(char *out, size_t cap, const char *tag) {
    unsigned int id = __sync_add_and_fetch(&tmp_seq, 1u);
    snprintf(out, cap, "/tmp/cranklab_http_%s_%d_%u", tag, (int)getpid(), id);
}

static unsigned char *read_file_all(const char *path, size_t *out_size, size_t limit) {
    if (out_size) *out_size = 0;
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return NULL; }
    long sz = ftell(f);
    if (sz < 0) sz = 0;
    if ((size_t)sz > limit) sz = (long)limit;
    fseek(f, 0, SEEK_SET);
    unsigned char *buf = malloc((size_t)sz + 1);
    if (!buf) { fclose(f); return NULL; }
    size_t got = sz > 0 ? fread(buf, 1, (size_t)sz, f) : 0;
    buf[got] = 0;
    fclose(f);
    if (out_size) *out_size = got;
    return buf;
}

static int run_curl(char *const argv[], const char *status_out_file,
                    const char *watch_file, volatile int *cancel_flag,
                    int check_host_stop, volatile uint64_t *received_bytes,
                    int timeout_s, int *out_http_code, char *err_buf, size_t err_cap) {
    if (out_http_code) *out_http_code = 0;
    int pfd[2] = { -1, -1 };
    if (pipe(pfd) != 0) {
        if (err_buf && err_cap) snprintf(err_buf, err_cap, "pipe() failed");
        return -1;
    }
    pid_t pid = fork();
    if (pid < 0) {
        close(pfd[0]); close(pfd[1]);
        if (err_buf && err_cap) snprintf(err_buf, err_cap, "fork() failed");
        return -1;
    }
    if (pid == 0) {
        close(pfd[0]);
        dup2(pfd[1], STDOUT_FILENO);
        int devnull = open("/dev/null", O_WRONLY);
        if (devnull >= 0) { dup2(devnull, STDERR_FILENO); close(devnull); }
        close(pfd[1]);
        execvp("curl", argv);
        _exit(127);
    }
    close(pfd[1]);
    int flags = fcntl(pfd[0], F_GETFL, 0);
    if (flags >= 0) fcntl(pfd[0], F_SETFL, flags | O_NONBLOCK);

    char code_buf[64];
    size_t code_len = 0;
    int killed = 0;
    int status = 0;
    int elapsed_ms = 0;
    int max_ms = (timeout_s + 10) * 1000;

    for (;;) {
        char ch[32];
        ssize_t n = read(pfd[0], ch, sizeof(ch));
        while (n > 0) {
            for (ssize_t i = 0; i < n && code_len + 1 < sizeof(code_buf); i++) {
                code_buf[code_len++] = ch[i];
            }
            n = read(pfd[0], ch, sizeof(ch));
        }

        if (watch_file && received_bytes) {
            struct stat st;
            if (stat(watch_file, &st) == 0 && st.st_size >= 0) {
                *received_bytes = (uint64_t)st.st_size;
            }
        }

        pid_t r = waitpid(pid, &status, WNOHANG);
        if (r == pid) break;
        if (r < 0 && errno != EINTR) break;

        if (!killed && ((cancel_flag && *cancel_flag) ||
                        (check_host_stop && pd_host_should_stop()) ||
                        elapsed_ms > max_ms)) {
            kill(pid, SIGKILL);
            killed = 1;
        }
        usleep(10000);
        elapsed_ms += 10;
    }

    /* Drain remaining stdout */
    char ch[32];
    ssize_t n;
    while ((n = read(pfd[0], ch, sizeof(ch))) > 0) {
        for (ssize_t i = 0; i < n && code_len + 1 < sizeof(code_buf); i++) {
            code_buf[code_len++] = ch[i];
        }
    }
    code_buf[code_len] = '\0';
    close(pfd[0]);
    (void)status_out_file;

    if (killed) {
        if (err_buf && err_cap) snprintf(err_buf, err_cap, "Cancelled");
        return -1;
    }
    if (WIFEXITED(status) && WEXITSTATUS(status) == 127) {
        if (err_buf && err_cap) snprintf(err_buf, err_cap, "curl not found on device");
        return -1;
    }
    if (out_http_code) *out_http_code = atoi(code_buf);
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        if (err_buf && err_cap) snprintf(err_buf, err_cap, "Network request failed (curl %d)", WIFEXITED(status) ? WEXITSTATUS(status) : -1);
        return -1;
    }
    return 0;
}

int pd_http_fetch(const PDHttpRequest *r, PDHttpResponse *out) {
    memset(out, 0, sizeof(*out));
    if (!r || !r->server || !r->path || !r->method) {
        snprintf(out->error, sizeof(out->error), "Invalid HTTP request");
        return -1;
    }
    char url[4096];
    int default_port = r->ssl ? 443 : 80;
    int ulen;
    if (r->port > 0 && r->port != default_port) {
        ulen = snprintf(url, sizeof(url), "%s://%s:%d%s", r->ssl ? "https" : "http", r->server, r->port, r->path);
    } else {
        ulen = snprintf(url, sizeof(url), "%s://%s%s", r->ssl ? "https" : "http", r->server, r->path);
    }
    if (ulen < 0 || (size_t)ulen >= sizeof(url)) {
        snprintf(out->error, sizeof(out->error), "URL too long");
        return -1;
    }

    char body_tmp[128], hdr_tmp[128], req_tmp[128];
    make_tmp(body_tmp, sizeof(body_tmp), "b");
    make_tmp(hdr_tmp, sizeof(hdr_tmp), "h");
    make_tmp(req_tmp, sizeof(req_tmp), "r");

    int timeout_s = r->timeout_ms > 0 ? (r->timeout_ms + 999) / 1000 : 30;
    if (timeout_s < 5) timeout_s = 5;
    if (timeout_s > 60) timeout_s = 60;
    char timeout_str[16];
    snprintf(timeout_str, sizeof(timeout_str), "%d", timeout_s);

    const char *argv[96];
    int argc = 0;
    argv[argc++] = "curl";
    argv[argc++] = "-sS";
    argv[argc++] = "-L";
    argv[argc++] = "--max-redirs";
    argv[argc++] = "5";
    argv[argc++] = "--connect-timeout";
    argv[argc++] = "10";
    argv[argc++] = "-m";
    argv[argc++] = timeout_str;
    argv[argc++] = "--compressed";
    argv[argc++] = "-X";
    argv[argc++] = r->method;
    argv[argc++] = "-A";
    argv[argc++] = "PlaydateR36S/0.1";
    argv[argc++] = "-D";
    argv[argc++] = hdr_tmp;
    argv[argc++] = "-o";
    argv[argc++] = body_tmp;
    argv[argc++] = "-w";
    argv[argc++] = "%{http_code}";

    char *hdr_copy = NULL;
    if (r->headers && r->headers[0]) {
        hdr_copy = strdup(r->headers);
        if (hdr_copy) {
            char *save = NULL;
            for (char *h = strtok_r(hdr_copy, "\r\n", &save); h && argc + 4 < 94; h = strtok_r(NULL, "\r\n", &save)) {
                if (!h[0]) continue;
                argv[argc++] = "-H";
                argv[argc++] = h;
            }
        }
    }

    int have_req_file = 0;
    char data_arg[140];
    if (r->body && r->body_size > 0) {
        FILE *rf = fopen(req_tmp, "wb");
        if (rf) {
            if (fwrite(r->body, 1, r->body_size, rf) == r->body_size) {
                have_req_file = 1;
                snprintf(data_arg, sizeof(data_arg), "@%s", req_tmp);
                argv[argc++] = "--data-binary";
                argv[argc++] = data_arg;
            }
            fclose(rf);
        }
    }

    argv[argc++] = url;
    argv[argc] = NULL;

    int http_code = 0;
    int rc = run_curl((char *const *)argv, NULL, NULL, NULL, 1, NULL, timeout_s, &http_code, out->error, sizeof(out->error));
    out->status = http_code;
    out->body = read_file_all(body_tmp, &out->size, 32u * 1024u * 1024u);
    size_t hsz = 0;
    out->headers = (char *)read_file_all(hdr_tmp, &hsz, 64u * 1024u);

    unlink(body_tmp);
    unlink(hdr_tmp);
    if (have_req_file) unlink(req_tmp);
    free(hdr_copy);
    return rc;
}

int cranklab_http_request(const char *url, const char *post_data, const char *referer,
                          const char *cookie_jar, const char *out_file,
                          char **out_body, size_t *out_size,
                          volatile int *cancel_flag,
                          volatile uint64_t *received_bytes,
                          volatile uint64_t *total_bytes,
                          char *err_buf, size_t err_cap) {
    if (out_body) *out_body = NULL;
    if (out_size) *out_size = 0;
    if (received_bytes) *received_bytes = 0;
    if (total_bytes) *total_bytes = 0;
    if (!url || strncmp(url, "https://", 8) != 0) {
        if (err_buf && err_cap) snprintf(err_buf, err_cap, "Invalid HTTPS URL");
        return -1;
    }

    char tmp_body[128];
    const char *dest = out_file;
    int use_tmp = 0;
    if (!dest) {
        make_tmp(tmp_body, sizeof(tmp_body), "dl");
        dest = tmp_body;
        use_tmp = 1;
    }

    int timeout_s = out_file ? 600 : 30;
    char timeout_str[16];
    snprintf(timeout_str, sizeof(timeout_str), "%d", timeout_s);

    const char *argv[48];
    int argc = 0;
    argv[argc++] = "curl";
    argv[argc++] = "-sS";
    argv[argc++] = "-L";
    argv[argc++] = "--max-redirs";
    argv[argc++] = "5";
    argv[argc++] = "--connect-timeout";
    argv[argc++] = "10";
    argv[argc++] = "-m";
    argv[argc++] = timeout_str;
    argv[argc++] = "-A";
    argv[argc++] = "PlaydateR36S/0.1";
    if (!out_file) argv[argc++] = "--compressed";
    if (cookie_jar && cookie_jar[0]) {
        argv[argc++] = "-b";
        argv[argc++] = cookie_jar;
        argv[argc++] = "-c";
        argv[argc++] = cookie_jar;
    }
    if (referer && referer[0]) {
        argv[argc++] = "-e";
        argv[argc++] = referer;
    }
    if (post_data && post_data[0]) {
        argv[argc++] = "--data-raw";
        argv[argc++] = post_data;
    }
    argv[argc++] = "-o";
    argv[argc++] = dest;
    argv[argc++] = "-w";
    argv[argc++] = "%{http_code}";
    argv[argc++] = url;
    argv[argc] = NULL;

    int http_code = 0;
    int rc = run_curl((char *const *)argv, NULL, out_file, cancel_flag, 0, received_bytes, timeout_s, &http_code, err_buf, err_cap);
    if (rc != 0 || http_code < 200 || http_code >= 300) {
        if (rc == 0 && err_buf && err_cap) snprintf(err_buf, err_cap, "HTTP error %d", http_code);
        if (use_tmp) unlink(tmp_body);
        return -1;
    }

    if (out_body) {
        size_t sz = 0;
        *out_body = (char *)read_file_all(dest, &sz, 8u * 1024u * 1024u);
        if (out_size) *out_size = sz;
    }
    if (use_tmp) unlink(tmp_body);
    return 0;
}
