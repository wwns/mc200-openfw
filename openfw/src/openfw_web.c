#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <unistd.h>
#include <fcntl.h>
#include <dirent.h>
#include <pthread.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/time.h>
#include <sys/types.h>
#include <sys/sysmacros.h>
#include <netinet/in.h>
#include <net/if.h>
#include <arpa/inet.h>

static int g_port = 80;
static volatile int g_running = 1;
static pthread_mutex_t g_cfg_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t g_flash_lock = PTHREAD_MUTEX_INITIALIZER;

static void sig_handler(int s) { (void)s; g_running = 0; }

#include "web_ui_html.h"

static void send_resp(int fd, const char *status, const char *ctype, const void *body, size_t len) {
    char hdr[512];
    int hlen = snprintf(hdr, sizeof(hdr),
        "HTTP/1.1 %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n",
        status, ctype, len);
    send(fd, hdr, hlen, 0);
    if (body && len > 0) {
        size_t off = 0;
        while (off < len) {
            ssize_t w = send(fd, (const char*)body + off, len - off, 0);
            if (w <= 0) break;
            off += (size_t)w;
        }
    }
}

static void url_decode(const char *src, char *dst, size_t max_len) {
    size_t di = 0;
    for (size_t i = 0; src[i] && di + 1 < max_len; ++i) {
        if (src[i] == '+') { dst[di++] = ' '; }
        else if (src[i] == '%' && src[i+1] && src[i+2]) {
            char hex[3] = { src[i+1], src[i+2], 0 };
            dst[di++] = (char)strtol(hex, NULL, 16);
            i += 2;
        } else { dst[di++] = src[i]; }
    }
    dst[di] = '\0';
}

static int get_param_int(const char *qs, const char *key, int defv) {
    if (!qs) return defv;
    char pat[64];
    snprintf(pat, sizeof(pat), "%s=", key);
    const char *p = qs;
    while ((p = strstr(p, pat)) != NULL) {
        if (p == qs || *(p - 1) == '&') return atoi(p + strlen(pat));
        p += strlen(pat);
    }
    return defv;
}

static void signal_rtsp(int sig) {
    FILE *pf = fopen("/tmp/openfw_rtsp.pid", "r");
    if (pf) {
        int pid = 0;
        if (fscanf(pf, "%d", &pid) == 1 && pid > 0) kill((pid_t)pid, sig);
        fclose(pf);
    }
}

static void handle_snap(int fd) {
    if (access("/tmp/openfw_privacy", F_OK) == 0) {
        send_resp(fd, "403 Forbidden", "text/plain", "privacy", 7);
        return;
    }
    struct stat st_before;
    time_t old_sec = 0;
    long old_nsec = 0;
    if (stat("/tmp/snap.jpg", &st_before) == 0) {
        old_sec = st_before.st_mtim.tv_sec;
        old_nsec = st_before.st_mtim.tv_nsec;
    }
    signal_rtsp(SIGUSR1);
    for (int i = 0; i < 15; ++i) {
        usleep(25000);
        struct stat st_now;
        if (stat("/tmp/snap.jpg", &st_now) == 0 &&
            (st_now.st_mtim.tv_sec != old_sec || st_now.st_mtim.tv_nsec != old_nsec || old_sec == 0)) break;
    }
    FILE *jf = fopen("/tmp/snap.jpg", "rb");
    if (!jf) { send_resp(fd, "404 Not Found", "text/plain", "no snapshot", 11); return; }
    fseek(jf, 0, SEEK_END);
    long sz = ftell(jf);
    fseek(jf, 0, SEEK_SET);
    if (sz <= 0 || sz > 2 * 1024 * 1024) { fclose(jf); send_resp(fd, "500 Err", "text/plain", "bad", 3); return; }
    void *buf = malloc((size_t)sz);
    if (!buf) { fclose(jf); return; }
    size_t nr = fread(buf, 1, (size_t)sz, jf);
    fclose(jf);
    send_resp(fd, "200 OK", "image/jpeg", buf, nr);
    free(buf);
}

static void handle_live_jpg(int fd) {
    if (access("/tmp/openfw_privacy", F_OK) == 0) {
        send_resp(fd, "403 Forbidden", "text/plain", "privacy", 7);
        return;
    }
    static time_t last_touch = 0;
    time_t now = time(NULL);
    if (now != last_touch) {
        last_touch = now;
        FILE *rf = fopen("/tmp/openfw_mjpeg_req", "w");
        if (rf) { fprintf(rf, "%ld\n", (long)now); fclose(rf); }
    }
    FILE *jf = fopen("/dev/shm/live.jpg", "rb");
    if (!jf) { handle_snap(fd); return; }
    fseek(jf, 0, SEEK_END);
    long sz = ftell(jf);
    fseek(jf, 0, SEEK_SET);
    if (sz <= 0 || sz > 2 * 1024 * 1024) { fclose(jf); handle_snap(fd); return; }
    void *buf = malloc((size_t)sz);
    if (!buf) { fclose(jf); return; }
    size_t nr = fread(buf, 1, (size_t)sz, jf);
    fclose(jf);
    send_resp(fd, "200 OK", "image/jpeg", buf, nr);
    free(buf);
}

static int send_all(int fd, const void *buf, size_t len) {
    size_t off = 0;
    while (off < len) {
        ssize_t w = send(fd, (const char*)buf + off, len - off, MSG_NOSIGNAL);
        if (w <= 0) return -1;
        off += (size_t)w;
    }
    return 0;
}

static int is_safe_rec_name(const char *s) {
    if (!s || !s[0] || strlen(s) > 96) return 0;
    if (strstr(s, "..")) return 0;
    for (size_t i = 0; s[i]; ++i) {
        char c = s[i];
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.')) {
            return 0;
        }
    }
    return 1;
}

typedef struct {
    char name[96];
    unsigned long size_kb;
    long mtime;
} rec_entry_t;

static int cmp_rec_desc(const void *a, const void *b) {
    const rec_entry_t *ra = (const rec_entry_t *)a;
    const rec_entry_t *rb = (const rec_entry_t *)b;
    if (rb->mtime > ra->mtime) return 1;
    if (rb->mtime < ra->mtime) return -1;
    return strcmp(rb->name, ra->name);
}

static void unlink_pair_thumb(const char *name) {
    size_t nlen = strlen(name);
    if (nlen > 4 && strcmp(name + nlen - 4, ".mp4") == 0 && nlen + 16 < 160) {
        char thumb[160];
        snprintf(thumb, sizeof(thumb), "/tmp/sd/rec/%.*s.jpg", (int)(nlen - 4), name);
        unlink(thumb);
    }
}

static void handle_rec_list(int fd, const char *qs) {
    int limit = 250, offset = 0;
    if (qs) {
        const char *lp = strstr(qs, "limit=");
        if (lp) { int v = atoi(lp + 6); if (v > 0 && v <= 400) limit = v; }
        const char *op = strstr(qs, "offset=");
        if (op) { int v = atoi(op + 7); if (v >= 0) offset = v; }
    }
    rec_entry_t *items = (rec_entry_t *)calloc(512, sizeof(rec_entry_t));
    if (!items) { send_resp(fd, "500 Err", "application/json", "[]", 2); return; }
    int cnt = 0;
    DIR *d = opendir("/tmp/sd/rec");
    if (d) {
        struct dirent *ent;
        while ((ent = readdir(d)) != NULL && cnt < 512) {
            if (!is_safe_rec_name(ent->d_name) || ent->d_name[0] == '.') continue;
            char full[160];
            snprintf(full, sizeof(full), "/tmp/sd/rec/%s", ent->d_name);
            struct stat st;
            if (stat(full, &st) == 0 && S_ISREG(st.st_mode)) {
                snprintf(items[cnt].name, sizeof(items[cnt].name), "%s", ent->d_name);
                items[cnt].size_kb = (unsigned long)(st.st_size / 1024);
                items[cnt].mtime = (long)st.st_mtime;
                cnt++;
            }
        }
        closedir(d);
    }
    if (cnt > 1) qsort(items, (size_t)cnt, sizeof(rec_entry_t), cmp_rec_desc);

    size_t cap = 32768;
    char *out = (char *)malloc(cap);
    if (!out) { free(items); send_resp(fd, "500 Err", "application/json", "[]", 2); return; }
    size_t pos = 0;
    out[pos++] = '[';
    int emitted = 0;
    for (int i = offset; i < cnt && emitted < limit && pos + 200 < cap; ++i) {
        if (emitted > 0) out[pos++] = ',';
        pos += (size_t)snprintf(out + pos, cap - pos,
                                "{\"name\":\"%s\",\"size_kb\":%lu,\"mtime\":%ld}",
                                items[i].name, items[i].size_kb, items[i].mtime);
        emitted++;
    }
    out[pos++] = ']';
    send_resp(fd, "200 OK", "application/json", out, pos);
    free(out);
    free(items);
}

static void handle_rec_download(int fd, const char *name, const char *qs, const char *req) {
    if (!is_safe_rec_name(name)) { send_resp(fd, "400 Bad Request", "text/plain", "bad name", 8); return; }
    char full[160];
    snprintf(full, sizeof(full), "/tmp/sd/rec/%s", name);
    FILE *f = fopen(full, "rb");
    if (!f) { send_resp(fd, "404 Not Found", "text/plain", "not found", 9); return; }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz < 0) { fclose(f); send_resp(fd, "500 Err", "text/plain", "err", 3); return; }

    size_t nlen = strlen(name);
    const char *ctype = "application/octet-stream";
    if (nlen > 4 && strcmp(name + nlen - 4, ".mp4") == 0) ctype = "video/mp4";
    else if ((nlen > 4 && strcmp(name + nlen - 4, ".jpg") == 0) ||
             (nlen > 5 && strcmp(name + nlen - 5, ".jpeg") == 0)) ctype = "image/jpeg";

    int is_inline = (qs && strstr(qs, "inline=1") != NULL) ? 1 : 0;
    long r_start = 0, r_end = (sz > 0) ? (sz - 1) : 0;
    int is_range = 0;
    if (req && sz > 0) {
        const char *rp = strstr(req, "\r\nRange: bytes=");
        if (!rp) rp = strstr(req, "\r\nrange: bytes=");
        if (rp) {
            rp += 15;
            long s = 0, e = sz - 1;
            if (*rp >= '0' && *rp <= '9') {
                char *endp = NULL;
                s = strtol(rp, &endp, 10);
                if (endp && *endp == '-') {
                    if (endp[1] >= '0' && endp[1] <= '9') e = strtol(endp + 1, NULL, 10);
                    if (s >= 0 && s < sz) {
                        if (e >= sz) e = sz - 1;
                        if (e >= s) { r_start = s; r_end = e; is_range = 1; }
                    }
                }
            }
        }
    }

    long send_len = is_range ? (r_end - r_start + 1) : sz;
    if (is_range) fseek(f, r_start, SEEK_SET);

    char hdr[640];
    int hlen;
    if (is_range) {
        hlen = snprintf(hdr, sizeof(hdr),
                        "HTTP/1.1 206 Partial Content\r\nContent-Type: %s\r\n"
                        "Accept-Ranges: bytes\r\n"
                        "Content-Range: bytes %ld-%ld/%ld\r\n"
                        "Content-Length: %ld\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n",
                        ctype, r_start, r_end, sz, send_len);
    } else if (is_inline) {
        hlen = snprintf(hdr, sizeof(hdr),
                        "HTTP/1.1 200 OK\r\nContent-Type: %s\r\n"
                        "Accept-Ranges: bytes\r\n"
                        "Content-Disposition: inline; filename=\"%s\"\r\n"
                        "Content-Length: %ld\r\nCache-Control: max-age=60\r\nConnection: close\r\n\r\n",
                        ctype, name, sz);
    } else {
        hlen = snprintf(hdr, sizeof(hdr),
                        "HTTP/1.1 200 OK\r\nContent-Type: %s\r\n"
                        "Accept-Ranges: bytes\r\n"
                        "Content-Disposition: attachment; filename=\"%s\"\r\n"
                        "Content-Length: %ld\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n",
                        ctype, name, sz);
    }
    if (send_all(fd, hdr, (size_t)hlen) == 0) {
        char buf[16384];
        long rem = send_len;
        while (rem > 0) {
            size_t want = (rem > (long)sizeof(buf)) ? sizeof(buf) : (size_t)rem;
            size_t nr = fread(buf, 1, want, f);
            if (nr == 0) break;
            if (send_all(fd, buf, nr) < 0) break;
            rem -= (long)nr;
        }
    }
    fclose(f);
}

static void handle_rec_delete(int fd, const char *qs) {
    char name[96] = {0};
    int with_thumb = (qs && strstr(qs, "with_thumb=1") != NULL) ? 1 : 0;
    if (qs) {
        const char *p = strstr(qs, "name=");
        if (p) {
            p += 5;
            size_t i = 0;
            while (p[i] && p[i] != '&' && i < sizeof(name) - 1) { name[i] = p[i]; i++; }
            name[i] = '\0';
        }
    }
    if (!is_safe_rec_name(name)) { send_resp(fd, "400 Bad Request", "application/json", "{\"ok\":false}", 12); return; }
    char full[160];
    snprintf(full, sizeof(full), "/tmp/sd/rec/%s", name);
    int ok = (unlink(full) == 0) ? 1 : 0;
    if (ok && with_thumb) unlink_pair_thumb(name);
    send_resp(fd, "200 OK", "application/json", ok ? "{\"ok\":true}" : "{\"ok\":false}", ok ? 11 : 12);
}

static void handle_rec_delete_batch(int fd, const char *req, ssize_t req_len) {
    const char *hdr_end = strstr(req, "\r\n\r\n");
    if (!hdr_end) { send_resp(fd, "400 Bad Request", "application/json", "{\"ok\":false}", 12); return; }
    long clen = 0;
    const char *cl = strstr(req, "Content-Length:");
    if (!cl) cl = strstr(req, "content-length:");
    if (cl) clen = strtol(cl + 15, NULL, 10);
    if (clen <= 0 || clen > 16384) { send_resp(fd, "400 Bad Request", "application/json", "{\"ok\":false,\"error\":\"len\"}", 25); return; }

    char *body = (char *)malloc((size_t)clen + 1);
    if (!body) { send_resp(fd, "500 Err", "application/json", "{\"ok\":false}", 12); return; }
    const char *b0 = hdr_end + 4;
    long have = (long)(req_len - (b0 - req));
    if (have < 0) have = 0;
    if (have > clen) have = clen;
    if (have > 0) memcpy(body, b0, (size_t)have);
    while (have < clen) {
        ssize_t r = recv(fd, body + have, (size_t)(clen - have), 0);
        if (r <= 0) break;
        have += (long)r;
    }
    body[have] = '\0';

    int deleted = 0;
    const char *p = body;
    while ((p = strchr(p, '"')) != NULL) {
        p++;
        const char *q = strchr(p, '"');
        if (!q) break;
        size_t len = (size_t)(q - p);
        if (len > 0 && len < 96) {
            char name[96];
            memcpy(name, p, len);
            name[len] = '\0';
            if (strcmp(name, "names") != 0 && is_safe_rec_name(name)) {
                char full[160];
                snprintf(full, sizeof(full), "/tmp/sd/rec/%s", name);
                if (unlink(full) == 0) {
                    deleted++;
                    unlink_pair_thumb(name);
                }
            }
        }
        p = q + 1;
    }
    free(body);
    char resp[64];
    int rl = snprintf(resp, sizeof(resp), "{\"ok\":true,\"deleted\":%d}", deleted);
    send_resp(fd, "200 OK", "application/json", resp, (size_t)rl);
}

static void handle_sd_format(int fd) {
    char dev[64] = {0};
    FILE *mf = fopen("/proc/mounts", "r");
    if (mf) {
        char mdev[64], mp[64], rest[128];
        while (fgets(rest, sizeof(rest), mf)) {}
        rewind(mf);
        char line[256];
        while (fgets(line, sizeof(line), mf)) {
            if (sscanf(line, "%63s %63s", mdev, mp) == 2 && strcmp(mp, "/tmp/sd") == 0) {
                if (strncmp(mdev, "/dev/mmcblk", 11) == 0) {
                    int safe = 1;
                    for (size_t i = 0; mdev[i]; ++i) {
                        char c = mdev[i];
                        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '/')) {
                            safe = 0;
                            break;
                        }
                    }
                    if (safe) snprintf(dev, sizeof(dev), "%s", mdev);
                }
                break;
            }
        }
        fclose(mf);
    }
    if (!dev[0]) {
        if (access("/dev/mmcblk0p1", F_OK) == 0) snprintf(dev, sizeof(dev), "/dev/mmcblk0p1");
        else if (access("/dev/mmcblk0", F_OK) == 0) snprintf(dev, sizeof(dev), "/dev/mmcblk0");
    }
    if (!dev[0]) {
        send_resp(fd, "400 Bad Request", "application/json", "{\"ok\":false,\"error\":\"no_sd_card\"}", 34);
        return;
    }

    const char *mkfs_bin = NULL;
    int use_f32 = 0;
    if (access("/sp_rom/usr/sbin/mkfs.fat", X_OK) == 0) { mkfs_bin = "/sp_rom/usr/sbin/mkfs.fat"; use_f32 = 1; }
    else if (access("/usr/sbin/mkfs.fat", X_OK) == 0) { mkfs_bin = "/usr/sbin/mkfs.fat"; use_f32 = 1; }
    else if (access("/sbin/mkfs.vfat", X_OK) == 0) { mkfs_bin = "/sbin/mkfs.vfat"; use_f32 = 0; }
    if (!mkfs_bin) {
        send_resp(fd, "500 Err", "application/json", "{\"ok\":false,\"error\":\"no_mkfs\"}", 31);
        return;
    }

    int has_bak = 0;
    FILE *cf = fopen("/tmp/sd/openfw.conf", "r");
    if (cf) {
        FILE *bf = fopen("/tmp/openfw_fmt_bak.conf", "w");
        if (bf) {
            char buf[512];
            size_t rn;
            while ((rn = fread(buf, 1, sizeof(buf), cf)) > 0) fwrite(buf, 1, rn, bf);
            fclose(bf);
            has_bak = 1;
        }
        fclose(cf);
    }

    system("killall openfw_rtsp openfw_r2 2>/dev/null; sleep 1; killall -9 openfw_rtsp openfw_r2 2>/dev/null; sync");
    system("umount /tmp/sd 2>/dev/null || umount -l /tmp/sd 2>/dev/null");

    char cmd[256];
    snprintf(cmd, sizeof(cmd),
             use_f32 ? "%s -F 32 -n OPENFW %s >/tmp/sd_format.log 2>&1"
                     : "%s -n OPENFW %s >/tmp/sd_format.log 2>&1",
             mkfs_bin, dev);
    int rc = system(cmd);

    mkdir("/tmp/sd", 0755);
    snprintf(cmd, sizeof(cmd), "mount %s /tmp/sd >>/tmp/sd_format.log 2>&1", dev);
    int mrc = system(cmd);
    mkdir("/tmp/sd/rec", 0755);

    const char *src_cfg = has_bak ? "/tmp/openfw_fmt_bak.conf" : "/tmp/usr_def_audio/openfw.conf";
    FILE *scf = fopen(src_cfg, "r");
    if (scf) {
        FILE *dcf = fopen("/tmp/sd/openfw.conf", "w");
        if (dcf) {
            char buf[512];
            size_t rn;
            while ((rn = fread(buf, 1, sizeof(buf), scf)) > 0) fwrite(buf, 1, rn, dcf);
            fclose(dcf);
        }
        fclose(scf);
    }
    if (has_bak) unlink("/tmp/openfw_fmt_bak.conf");

    system("sleep 1; pidof openfw_rtsp >/dev/null || LD_LIBRARY_PATH=/sp_rom/usr/lib:/openfw/lib $([ -x /openfw/openfw_rtsp ] && echo /openfw/openfw_rtsp || echo /tmp/sd/openfw_rtsp) -f 25 -b 2048 >/tmp/openfw_rtsp.log 2>&1 &");
    system("pidof openfw_r2 >/dev/null || $([ -x /openfw/openfw_r2 ] && echo /openfw/openfw_r2 || echo /tmp/sd/openfw_r2) >/tmp/openfw_r2.log 2>&1 &");

    if (rc == 0 && mrc == 0) {
        char out[128];
        int ol = snprintf(out, sizeof(out), "{\"ok\":true,\"dev\":\"%s\"}", dev);
        send_resp(fd, "200 OK", "application/json", out, (size_t)ol);
    } else {
        char out[128];
        int ol = snprintf(out, sizeof(out), "{\"ok\":false,\"error\":\"format_failed\",\"rc\":%d,\"mrc\":%d}", rc, mrc);
        send_resp(fd, "500 Err", "application/json", out, (size_t)ol);
    }
}

static void handle_stream_mjpg(int fd) {
    if (access("/tmp/openfw_privacy", F_OK) == 0) {
        send_resp(fd, "403 Forbidden", "text/plain", "privacy", 7);
        return;
    }
    struct timeval tv = { 2, 0 };
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    static const char hdr[] =
        "HTTP/1.1 200 OK\r\n"
        "Content-Type: multipart/x-mixed-replace; boundary=frame\r\n"
        "Cache-Control: no-store\r\n"
        "Connection: close\r\n\r\n";
    if (send_all(fd, hdr, sizeof(hdr) - 1) < 0) return;

    time_t last_touch = 0, last_sec = 0;
    long last_nsec = -1;
    while (g_running) {
        if (access("/tmp/openfw_privacy", F_OK) == 0) break;
        time_t now = time(NULL);
        if (now != last_touch) {
            last_touch = now;
            FILE *rf = fopen("/tmp/openfw_mjpeg_req", "w");
            if (rf) { fprintf(rf, "%ld\n", (long)now); fclose(rf); }
        }
        struct stat st;
        if (stat("/dev/shm/live.jpg", &st) == 0 &&
            (st.st_mtim.tv_sec != last_sec || st.st_mtim.tv_nsec != last_nsec)) {
            FILE *jf = fopen("/dev/shm/live.jpg", "rb");
            if (jf) {
                fseek(jf, 0, SEEK_END);
                long sz = ftell(jf);
                fseek(jf, 0, SEEK_SET);
                if (sz > 0 && sz <= 2 * 1024 * 1024) {
                    void *buf = malloc((size_t)sz);
                    if (buf) {
                        size_t nr = fread(buf, 1, (size_t)sz, jf);
                        fclose(jf);
                        char part[128];
                        int pl = snprintf(part, sizeof(part),
                            "--frame\r\nContent-Type: image/jpeg\r\nContent-Length: %zu\r\n\r\n", nr);
                        if (send_all(fd, part, (size_t)pl) < 0 ||
                            send_all(fd, buf, nr) < 0 ||
                            send_all(fd, "\r\n", 2) < 0) {
                            free(buf);
                            break;
                        }
                        free(buf);
                        last_sec = st.st_mtim.tv_sec;
                        last_nsec = st.st_mtim.tv_nsec;
                        usleep(120000);
                        continue;
                    }
                }
                fclose(jf);
            }
        }
        usleep(20000);
    }
}

static void write_json_escaped(char *dst, size_t max_len, size_t *pos, const char *s) {
    for (size_t i = 0; s[i] && *pos + 6 < max_len; ++i) {
        unsigned char c = (unsigned char)s[i];
        if (c == '"' || c == '\\') { dst[(*pos)++] = '\\'; dst[(*pos)++] = (char)c; }
        else if (c >= 0x20) { dst[(*pos)++] = (char)c; }
    }
}

static void handle_get_config(int fd) {
    char out[2048];
    size_t pos = 0;
    pos += (size_t)snprintf(out + pos, sizeof(out) - pos, "{");
    pthread_mutex_lock(&g_cfg_lock);
    FILE *f = fopen("/tmp/sd/openfw.conf", "r");
    if (!f) f = fopen("/tmp/usr_def_audio/openfw.conf", "r");
    if (f) {
        char line[256];
        int first = 1;
        while (fgets(line, sizeof(line), f)) {
            if (line[0] == '#' || line[0] == '\n' || line[0] == '\r') continue;
            char *eq = strchr(line, '=');
            if (!eq) continue;
            *eq = '\0';
            char *k = line, *v = eq + 1;
            size_t vl = strlen(v);
            while (vl > 0 && (v[vl - 1] == '\n' || v[vl - 1] == '\r')) v[--vl] = '\0';
            if ((strcmp(k, "r2_secret_key") == 0 || strcmp(k, "tunnel_token") == 0) && vl > 0) v = "********";
            if (!first && pos + 2 < sizeof(out)) out[pos++] = ',';
            if (pos + 4 < sizeof(out)) {
                out[pos++] = '"';
                write_json_escaped(out, sizeof(out), &pos, k);
                out[pos++] = '"';
                out[pos++] = ':';
                out[pos++] = '"';
                write_json_escaped(out, sizeof(out), &pos, v);
                out[pos++] = '"';
                first = 0;
            }
        }
        fclose(f);
    }
    pthread_mutex_unlock(&g_cfg_lock);
    pos += (size_t)snprintf(out + pos, sizeof(out) - pos, "}");
    send_resp(fd, "200 OK", "application/json", out, pos);
}

static void handle_set_config(int fd, const char *qs) {
    if (!qs) { send_resp(fd, "400 Bad Request", "application/json", "{\"ok\":false}", 12); return; }
    char keys[96][64], vals[96][192];
    int count = 0;

    pthread_mutex_lock(&g_cfg_lock);
    FILE *f = fopen("/tmp/sd/openfw.conf", "r");
    if (!f) f = fopen("/tmp/usr_def_audio/openfw.conf", "r");
    if (f) {
        char line[256];
        while (fgets(line, sizeof(line), f) && count < 96) {
            if (line[0] == '#' || line[0] == '\n' || line[0] == '\r') continue;
            char *eq = strchr(line, '=');
            if (!eq) continue;
            *eq = '\0';
            char *v = eq + 1;
            size_t vl = strlen(v);
            while (vl > 0 && (v[vl - 1] == '\n' || v[vl - 1] == '\r')) v[--vl] = '\0';
            snprintf(keys[count], sizeof(keys[count]), "%s", line);
            snprintf(vals[count], sizeof(vals[count]), "%s", v);
            count++;
        }
        fclose(f);
    }

    char qcopy[1536];
    snprintf(qcopy, sizeof(qcopy), "%s", qs);
    char *saveptr = NULL;
    for (char *tok = strtok_r(qcopy, "&", &saveptr); tok; tok = strtok_r(NULL, "&", &saveptr)) {
        char *eq = strchr(tok, '=');
        if (!eq) continue;
        *eq = '\0';
        char kdec[64], vdec[192];
        url_decode(tok, kdec, sizeof(kdec));
        url_decode(eq + 1, vdec, sizeof(vdec));
        for (size_t i = 0; kdec[i]; ++i) {
            if (kdec[i] == '\n' || kdec[i] == '\r' || kdec[i] == '=') kdec[i] = '_';
        }
        for (size_t i = 0; vdec[i]; ++i) {
            if (vdec[i] == '\n' || vdec[i] == '\r') vdec[i] = ' ';
        }
        if ((strcmp(kdec, "r2_secret_key") == 0 || strcmp(kdec, "tunnel_token") == 0) && strcmp(vdec, "********") == 0) continue;
        int found = 0;
        for (int i = 0; i < count; ++i) {
            if (strcmp(keys[i], kdec) == 0) {
                snprintf(vals[i], sizeof(vals[i]), "%s", vdec);
                found = 1;
                break;
            }
        }
        if (!found && count < 96) {
            snprintf(keys[count], sizeof(keys[count]), "%s", kdec);
            snprintf(vals[count], sizeof(vals[count]), "%s", vdec);
            count++;
        }
    }

    static const char *cfg_paths[2] = { "/tmp/sd/openfw.conf", "/tmp/usr_def_audio/openfw.conf" };
    for (int pi = 0; pi < 2; ++pi) {
        if (pi == 1 && access("/tmp/usr_def_audio", W_OK) != 0) continue;
        f = fopen(cfg_paths[pi], "w");
        if (f) {
            fprintf(f, "# OpenFW MC200 Configuration\n");
            for (int i = 0; i < count; ++i) fprintf(f, "%s=%s\n", keys[i], vals[i]);
            fclose(f);
        }
    }
    pthread_mutex_unlock(&g_cfg_lock);
    signal_rtsp(SIGUSR2);
    send_resp(fd, "200 OK", "application/json", "{\"ok\":true}", 11);
}

static int b64_val(unsigned char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

static size_t b64_decode_str(const char *in, char *out, size_t max_out) {
    size_t n = 0;
    uint32_t acc = 0;
    int bits = 0;
    for (size_t i = 0; in[i] && in[i] != '='; ++i) {
        int v = b64_val((unsigned char)in[i]);
        if (v < 0) continue;
        acc = (acc << 6) | (uint32_t)v;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            if (n + 1 < max_out) out[n++] = (char)((acc >> bits) & 0xFF);
        }
    }
    out[n] = '\0';
    return n;
}

static int is_clean_wpa_str(const char *s, size_t min_len, size_t max_len) {
    if (!s) return 0;
    size_t len = strlen(s);
    if (len < min_len || len > max_len) return 0;
    for (size_t i = 0; i < len; ++i) {
        unsigned char c = (unsigned char)s[i];
        if (c < 0x20 || c == '"' || c == '\\' || c == 0x7f) return 0;
    }
    return 1;
}

static void read_wpa_field(const char *key, char *out, size_t sz) {
    out[0] = '\0';
    const char *paths[2] = { "/tmp/sd/wpa.conf", "/tmp/usr_def_audio/wpa.conf" };
    for (int pi = 0; pi < 2 && !out[0]; ++pi) {
        FILE *f = fopen(paths[pi], "r");
        if (!f) continue;
        char line[256];
        while (fgets(line, sizeof(line), f)) {
            char *p = line;
            while (*p == ' ' || *p == '\t') p++;
            size_t kl = strlen(key);
            if (strncmp(p, key, kl) == 0 && p[kl] == '=') {
                char *v = p + kl + 1;
                if (*v == '"') v++;
                size_t vl = strlen(v);
                while (vl > 0 && (v[vl - 1] == '\n' || v[vl - 1] == '\r' || v[vl - 1] == '"')) v[--vl] = '\0';
                snprintf(out, sz, "%s", v);
                break;
            }
        }
        fclose(f);
    }
}

static void read_net_conf(int *is_dhcp, char *ip, char *mask, char *gw) {
    *is_dhcp = 1;
    ip[0] = mask[0] = gw[0] = '\0';
    const char *paths[2] = { "/tmp/sd/net.conf", "/tmp/usr_def_audio/net.conf" };
    for (int pi = 0; pi < 2; ++pi) {
        FILE *f = fopen(paths[pi], "r");
        if (!f) continue;
        char line[256];
        while (fgets(line, sizeof(line), f)) {
            char *p = line;
            while (*p == ' ' || *p == '\t') p++;
            if (strncmp(p, "DHCP=1", 6) == 0) { *is_dhcp = 1; }
            else if (strncmp(p, "CAM_IP=", 7) == 0) {
                char *v = p + 7; if (*v == '"') v++;
                size_t vl = strlen(v);
                while (vl > 0 && (v[vl - 1] == '\n' || v[vl - 1] == '\r' || v[vl - 1] == '"')) v[--vl] = '\0';
                snprintf(ip, 32, "%s", v);
            } else if (strncmp(p, "NETMASK=", 8) == 0) {
                char *v = p + 8; if (*v == '"') v++;
                size_t vl = strlen(v);
                while (vl > 0 && (v[vl - 1] == '\n' || v[vl - 1] == '\r' || v[vl - 1] == '"')) v[--vl] = '\0';
                snprintf(mask, 32, "%s", v);
            } else if (strncmp(p, "GW_IP=", 6) == 0) {
                char *v = p + 6; if (*v == '"') v++;
                size_t vl = strlen(v);
                while (vl > 0 && (v[vl - 1] == '\n' || v[vl - 1] == '\r' || v[vl - 1] == '"')) v[--vl] = '\0';
                snprintf(gw, 32, "%s", v);
            }
        }
        fclose(f);
        if (ip[0]) *is_dhcp = 0;
        break;
    }
}

static void handle_wifi_scan(int fd) {
    struct { char ssid[64]; int rssi; int enc; } nets[32];
    int ncnt = 0;
    int cur_rssi = -99, cur_enc = 1;

    FILE *fp = popen("iwlist wlan0 scan 2>/dev/null", "r");
    if (fp) {
        char line[512];
        while (fgets(line, sizeof(line), fp)) {
            char *sig = strstr(line, "Signal level=");
            if (sig) cur_rssi = atoi(sig + 13);
            if (strstr(line, "Encryption key:off")) cur_enc = 0;
            else if (strstr(line, "Encryption key:on")) cur_enc = 1;
            char *es = strstr(line, "ESSID:\"");
            if (es) {
                es += 7;
                char *eq = strchr(es, '"');
                if (eq) *eq = '\0';
                char decoded[64] = {0};
                b64_decode_str(es, decoded, sizeof(decoded));
                if (decoded[0] && is_clean_wpa_str(decoded, 1, 32)) {
                    int found = -1;
                    for (int i = 0; i < ncnt; ++i) {
                        if (strcmp(nets[i].ssid, decoded) == 0) { found = i; break; }
                    }
                    if (found >= 0) {
                        if (cur_rssi > nets[found].rssi) nets[found].rssi = cur_rssi;
                    } else if (ncnt < 32) {
                        snprintf(nets[ncnt].ssid, sizeof(nets[ncnt].ssid), "%s", decoded);
                        nets[ncnt].rssi = cur_rssi;
                        nets[ncnt].enc = cur_enc;
                        ncnt++;
                    }
                }
                cur_rssi = -99;
                cur_enc = 1;
            }
        }
        pclose(fp);
    }

    char out[4096];
    size_t pos = 0;
    out[pos++] = '[';
    for (int i = 0; i < ncnt && pos + 128 < sizeof(out); ++i) {
        if (i > 0) out[pos++] = ',';
        pos += (size_t)snprintf(out + pos, sizeof(out) - pos, "{\"ssid\":\"%s\",\"rssi\":%d,\"enc\":%d}",
                                nets[i].ssid, nets[i].rssi, nets[i].enc);
    }
    out[pos++] = ']';
    send_resp(fd, "200 OK", "application/json", out, pos);
}

static void handle_net_config(int fd) {
    char live_ip[32] = "0.0.0.0";
    int sfd = socket(AF_INET, SOCK_DGRAM, 0);
    if (sfd >= 0) {
        struct ifreq ifr;
        memset(&ifr, 0, sizeof(ifr));
        snprintf(ifr.ifr_name, IFNAMSIZ, "wlan0");
        if (ioctl(sfd, SIOCGIFADDR, &ifr) == 0) {
            struct sockaddr_in *sin = (struct sockaddr_in *)&ifr.ifr_addr;
            snprintf(live_ip, sizeof(live_ip), "%s", inet_ntoa(sin->sin_addr));
        }
        close(sfd);
    }
    char ssid[64], ip[32], mask[32], gw[32];
    int is_dhcp = 1;
    read_wpa_field("ssid", ssid, sizeof(ssid));
    read_net_conf(&is_dhcp, ip, mask, gw);
    if (!mask[0]) snprintf(mask, sizeof(mask), "255.255.255.0");
    char out[384];
    int ol = snprintf(out, sizeof(out),
                      "{\"ok\":true,\"live_ip\":\"%s\",\"ssid\":\"%s\",\"mode\":\"%s\",\"cam_ip\":\"%s\",\"netmask\":\"%s\",\"gw_ip\":\"%s\"}",
                      live_ip, ssid, is_dhcp ? "dhcp" : "static", ip, mask, gw);
    send_resp(fd, "200 OK", "application/json", out, (size_t)ol);
}

static int json_get_str(const char *json, const char *key, char *out, size_t sz) {
    out[0] = '\0';
    char pat[64];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(json, pat);
    if (!p) return 0;
    p = strchr(p + strlen(pat), ':');
    if (!p) return 0;
    p++;
    while (*p == ' ' || *p == '\t') p++;
    if (*p != '"') return 0;
    p++;
    size_t n = 0;
    while (*p && *p != '"' && n + 1 < sz) {
        if (*p == '\\' && p[1]) p++;
        out[n++] = *p++;
    }
    out[n] = '\0';
    return 1;
}

static void handle_net_setup(int fd, const char *req, ssize_t req_len) {
    const char *hdr_end = strstr(req, "\r\n\r\n");
    if (!hdr_end) { send_resp(fd, "400 Bad Request", "application/json", "{\"ok\":false,\"error\":\"bad_headers\"}", 34); return; }
    long clen = 0;
    const char *cl = req;
    while (cl < hdr_end) {
        if (strncasecmp(cl, "Content-Length:", 15) == 0) { clen = atol(cl + 15); break; }
        const char *nl = strchr(cl, '\n');
        if (!nl) break;
        cl = nl + 1;
    }
    if (clen <= 0 || clen > 1024) {
        send_resp(fd, "400 Bad Request", "application/json", "{\"ok\":false,\"error\":\"bad_length\"}", 33);
        return;
    }
    char body[1025];
    size_t have = (size_t)(req_len - (hdr_end + 4 - req));
    if (have > (size_t)clen) have = (size_t)clen;
    memcpy(body, hdr_end + 4, have);
    while (have < (size_t)clen) {
        ssize_t r = recv(fd, body + have, (size_t)clen - have, 0);
        if (r <= 0) break;
        have += (size_t)r;
    }
    body[have] = '\0';

    char ssid[64], psk[96], mode[16], cam_ip[32], mask[32], gw[32], reb[8];
    json_get_str(body, "ssid", ssid, sizeof(ssid));
    json_get_str(body, "psk", psk, sizeof(psk));
    json_get_str(body, "mode", mode, sizeof(mode));
    json_get_str(body, "cam_ip", cam_ip, sizeof(cam_ip));
    json_get_str(body, "netmask", mask, sizeof(mask));
    json_get_str(body, "gw_ip", gw, sizeof(gw));
    json_get_str(body, "reboot", reb, sizeof(reb));

    if (!is_clean_wpa_str(ssid, 1, 32)) {
        send_resp(fd, "400 Bad Request", "application/json", "{\"ok\":false,\"error\":\"bad_ssid\"}", 31);
        return;
    }
    if (strcmp(psk, "********") == 0 || !psk[0]) {
        char old_ssid[64], old_psk[96];
        read_wpa_field("ssid", old_ssid, sizeof(old_ssid));
        read_wpa_field("psk", old_psk, sizeof(old_psk));
        if (strcmp(old_ssid, ssid) == 0 && old_psk[0]) {
            snprintf(psk, sizeof(psk), "%s", old_psk);
        }
    }
    if (psk[0] && !is_clean_wpa_str(psk, 8, 63)) {
        send_resp(fd, "400 Bad Request", "application/json", "{\"ok\":false,\"error\":\"bad_psk\"}", 30);
        return;
    }

    int is_static = (strcmp(mode, "static") == 0);
    if (is_static) {
        struct in_addr a;
        if (inet_pton(AF_INET, cam_ip, &a) != 1 || inet_pton(AF_INET, mask, &a) != 1 || inet_pton(AF_INET, gw, &a) != 1) {
            send_resp(fd, "400 Bad Request", "application/json", "{\"ok\":false,\"error\":\"bad_ip\"}", 29);
            return;
        }
    }

    const char *wpa_paths[2] = { "/tmp/usr_def_audio/wpa.conf", "/tmp/sd/wpa.conf" };
    for (int i = 0; i < 2; ++i) {
        if (i == 0 && access("/tmp/usr_def_audio", W_OK) != 0) continue;
        if (i == 1 && access("/tmp/sd", W_OK) != 0) continue;
        unlink(wpa_paths[i]);
        FILE *f = fopen(wpa_paths[i], "w");
        if (f) {
            fprintf(f, "ctrl_interface=/var/run/wpa_supplicant\nupdate_config=1\n\nnetwork={\n    ssid=\"%s\"\n", ssid);
            if (psk[0]) fprintf(f, "    psk=\"%s\"\n", psk);
            else fprintf(f, "    key_mgmt=NONE\n");
            fprintf(f, "}\n");
            fflush(f);
            fsync(fileno(f));
            fclose(f);
        }
    }

    const char *net_paths[2] = { "/tmp/usr_def_audio/net.conf", "/tmp/sd/net.conf" };
    for (int i = 0; i < 2; ++i) {
        if (i == 0 && access("/tmp/usr_def_audio", W_OK) != 0) continue;
        if (i == 1 && access("/tmp/sd", W_OK) != 0) continue;
        unlink(net_paths[i]);
        FILE *f = fopen(net_paths[i], "w");
        if (f) {
            if (is_static) fprintf(f, "CAM_IP=\"%s\"\nNETMASK=\"%s\"\nGW_IP=\"%s\"\n", cam_ip, mask, gw);
            else fprintf(f, "DHCP=1\n");
            fflush(f);
            fsync(fileno(f));
            fclose(f);
        }
    }
    sync();

    int do_reboot = (strcmp(reb, "1") == 0 || strstr(body, "\"reboot\":1") || strstr(body, "\"reboot\":true")) ? 1 : 0;
    if (do_reboot) {
        send_resp(fd, "200 OK", "application/json", "{\"ok\":true,\"rebooting\":true}", 28);
        close(fd);
        sleep(1);
        system("sync; reboot -f");
    } else {
        send_resp(fd, "200 OK", "application/json", "{\"ok\":true,\"rebooting\":false}", 29);
    }
}

static const char *pick_bin(const char *name, char *buf, size_t sz) {
    snprintf(buf, sz, "/openfw/%s", name);
    if (access(buf, X_OK) == 0) return buf;
    snprintf(buf, sz, "/tmp/sd/%s", name);
    return buf;
}

static void handle_flash_mtd7(int cfd, const char *req, ssize_t req_len) {
    if (pthread_mutex_trylock(&g_flash_lock) != 0) {
        send_resp(cfd, "409 Conflict", "application/json", "{\"ok\":false,\"error\":\"flash_busy\"}", 33);
        return;
    }
    const char *hdr_end = strstr(req, "\r\n\r\n");
    if (!hdr_end) {
        pthread_mutex_unlock(&g_flash_lock);
        send_resp(cfd, "400 Bad Request", "application/json", "{\"ok\":false,\"error\":\"bad_headers\"}", 34);
        return;
    }
    long clen = 0;
    const char *cl = req;
    while (cl < hdr_end) {
        if (strncasecmp(cl, "Content-Length:", 15) == 0) {
            clen = atol(cl + 15);
            break;
        }
        const char *nl = strchr(cl, '\n');
        if (!nl) break;
        cl = nl + 1;
    }
    if (clen < 4096 || clen > 3801088) {
        pthread_mutex_unlock(&g_flash_lock);
        send_resp(cfd, "413 Payload Too Large", "application/json", "{\"ok\":false,\"error\":\"bad_size\"}", 31);
        return;
    }
    struct timeval tv;
    tv.tv_sec = 20; tv.tv_usec = 0;
    setsockopt(cfd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    const char *stage = (access("/tmp/sd", W_OK) == 0) ? "/tmp/sd/mtd7.img.tmp" : "/tmp/mtd7.img.tmp";
    FILE *fp = fopen(stage, "wb");
    if (!fp) {
        pthread_mutex_unlock(&g_flash_lock);
        send_resp(cfd, "500 Err", "application/json", "{\"ok\":false,\"error\":\"open_stage\"}", 33);
        return;
    }

    const char *body0 = hdr_end + 4;
    long have0 = (long)(req_len - (body0 - req));
    if (have0 > clen) have0 = clen;
    long written = 0;
    if (have0 > 0) {
        if (fwrite(body0, 1, (size_t)have0, fp) != (size_t)have0) {
            fclose(fp); unlink(stage); pthread_mutex_unlock(&g_flash_lock);
            send_resp(cfd, "500 Err", "application/json", "{\"ok\":false,\"error\":\"write\"}", 28);
            return;
        }
        written += have0;
    }
    char *buf = (char *)malloc(16384);
    if (!buf) {
        fclose(fp); unlink(stage); pthread_mutex_unlock(&g_flash_lock);
        send_resp(cfd, "500 Err", "application/json", "{\"ok\":false,\"error\":\"oom\"}", 26);
        return;
    }
    while (written < clen) {
        long rem = clen - written;
        size_t want = (rem > 16384) ? 16384 : (size_t)rem;
        ssize_t r = recv(cfd, buf, want, 0);
        if (r <= 0) break;
        if (fwrite(buf, 1, (size_t)r, fp) != (size_t)r) { written = -1; break; }
        written += (long)r;
    }
    free(buf);
    fflush(fp);
    fclose(fp);
    if (written != clen) {
        unlink(stage);
        pthread_mutex_unlock(&g_flash_lock);
        send_resp(cfd, "400 Bad Request", "application/json", "{\"ok\":false,\"error\":\"truncated\"}", 32);
        return;
    }

    // Verify SquashFS magic before stopping services or touching flash
    uint8_t magic[4] = {0};
    FILE *chk = fopen(stage, "rb");
    int ok_magic = (chk && fread(magic, 1, 4, chk) == 4 && memcmp(magic, "hsqs", 4) == 0);
    if (chk) fclose(chk);
    if (!ok_magic) {
        unlink(stage);
        pthread_mutex_unlock(&g_flash_lock);
        send_resp(cfd, "400 Bad Request", "application/json", "{\"ok\":false,\"error\":\"not_squashfs\"}", 35);
        return;
    }

    system("killall openfw_rtsp openfw_r2 openfw_tunnel 2>/dev/null; sleep 1; killall -9 openfw_rtsp openfw_r2 openfw_tunnel 2>/dev/null; umount /sp_rom 2>/dev/null");
    char bin[64], cmd[256];
    snprintf(cmd, sizeof(cmd), "%s /dev/mtd7 %s >/tmp/openfw_flash.log 2>&1", pick_bin("openfw_flash", bin, sizeof(bin)), stage);
    int rc = system(cmd);
    unlink(stage);
    if (rc != 0) {
        pthread_mutex_unlock(&g_flash_lock);
        send_resp(cfd, "500 Err", "application/json", "{\"ok\":false,\"error\":\"flash_failed\"}", 35);
        return;
    }
    send_resp(cfd, "200 OK", "application/json", "{\"ok\":true,\"rebooting\":true}", 28);
    close(cfd);
    sync();
    sleep(1);
    system("reboot -f");
    pthread_mutex_unlock(&g_flash_lock);
}

static void append_file_tail(char *out, size_t cap, size_t *pos, const char *label, const char *fpath, size_t max_bytes) {
    if (*pos + 64 >= cap) return;
    *pos += (size_t)snprintf(out + *pos, cap - *pos, "=== %s ===\n", label);
    FILE *f = fopen(fpath, "r");
    if (!f) {
        if (*pos + 32 < cap) *pos += (size_t)snprintf(out + *pos, cap - *pos, "(missing)\n\n");
        return;
    }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    if (sz < 0) sz = 0;
    if ((size_t)sz > max_bytes) fseek(f, sz - (long)max_bytes, SEEK_SET);
    else fseek(f, 0, SEEK_SET);
    size_t room = (cap - 1 > *pos) ? (cap - 1 - *pos) : 0;
    if (room > max_bytes) room = max_bytes;
    size_t rd = (room > 0) ? fread(out + *pos, 1, room, f) : 0;
    fclose(f);
    *pos += rd;
    if (*pos + 4 < cap) {
        if (rd > 0 && out[*pos - 1] != '\n') out[(*pos)++] = '\n';
        out[(*pos)++] = '\n';
    }
    out[*pos] = '\0';
}

static void append_cmd_out(char *out, size_t cap, size_t *pos, const char *label, const char *cmd, size_t max_bytes) {
    if (*pos + 64 >= cap) return;
    *pos += (size_t)snprintf(out + *pos, cap - *pos, "=== %s ===\n", label);
    FILE *fp = popen(cmd, "r");
    if (!fp) {
        if (*pos + 32 < cap) *pos += (size_t)snprintf(out + *pos, cap - *pos, "(popen failed)\n\n");
        return;
    }
    size_t room = (cap - 1 > *pos) ? (cap - 1 - *pos) : 0;
    if (room > max_bytes) room = max_bytes;
    size_t rd = (room > 0) ? fread(out + *pos, 1, room, fp) : 0;
    pclose(fp);
    *pos += rd;
    if (*pos + 4 < cap) {
        if (rd > 0 && out[*pos - 1] != '\n') out[(*pos)++] = '\n';
        out[(*pos)++] = '\n';
    }
    out[*pos] = '\0';
}

static void handle_logs(int fd) {
    size_t cap = 32768;
    char *out = (char *)malloc(cap);
    if (!out) {
        send_resp(fd, "500 Err", "text/plain", "oom", 3);
        return;
    }
    size_t pos = 0;
    out[0] = '\0';
    append_file_tail(out, cap, &pos, "openfw_rtsp.log", "/tmp/openfw_rtsp.log", 4096);
    append_file_tail(out, cap, &pos, "openfw_mac.log", "/tmp/openfw_mac.log", 1024);
    append_file_tail(out, cap, &pos, "openfw_dhcp.log", "/tmp/openfw_dhcp.log", 1024);
    append_file_tail(out, cap, &pos, "softap_watchdog.log", "/tmp/softap_watchdog.log", 2048);
    append_file_tail(out, cap, &pos, "openfw_r2.log", "/tmp/openfw_r2.log", 2048);
    append_file_tail(out, cap, &pos, "openfw_tunnel.log", "/tmp/openfw_tunnel.log", 2048);
    append_cmd_out(out, cap, &pos, "ps", "ps 2>&1", 4096);
    append_cmd_out(out, cap, &pos, "lsmod", "lsmod 2>&1", 2048);
    append_cmd_out(out, cap, &pos, "df -h", "df -h 2>&1", 2048);
    append_cmd_out(out, cap, &pos, "free", "free 2>&1", 1024);
    send_resp(fd, "200 OK", "text/plain; charset=utf-8", out, pos);
    free(out);
}

static void handle_client(int cfd) {
    char req[2048];
    ssize_t n = recv(cfd, req, sizeof(req) - 1, 0);
    if (n <= 0) { close(cfd); return; }
    req[n] = '\0';

    char method[16] = {0}, path[1536] = {0};
    if (sscanf(req, "%15s %1535s", method, path) != 2) { close(cfd); return; }

    char *qs = strchr(path, '?');
    if (qs) { *qs = '\0'; qs++; }

    if (strcmp(path, "/") == 0) {
        send_resp(cfd, "200 OK", "text/html; charset=utf-8", INDEX_HTML, sizeof(INDEX_HTML) - 1);
    } else if (strcmp(path, "/snap.jpg") == 0) {
        handle_snap(cfd);
    } else if (strcmp(path, "/live.jpg") == 0) {
        handle_live_jpg(cfd);
    } else if (strcmp(path, "/stream.mjpg") == 0) {
        handle_stream_mjpg(cfd);
    } else if (strcmp(path, "/api/flash_mtd7") == 0 && strcmp(method, "POST") == 0) {
        handle_flash_mtd7(cfd, req, n);
        close(cfd);
        return;
    } else if (strcmp(path, "/api/config") == 0) {
        handle_get_config(cfd);
    } else if (strcmp(path, "/api/set") == 0) {
        handle_set_config(cfd, qs);
    } else if (strcmp(path, "/api/r2_test") == 0) {
        char bin[64], cmd[96], out[512] = {0};
        snprintf(cmd, sizeof(cmd), "%s --test 2>&1", pick_bin("openfw_r2", bin, sizeof(bin)));
        FILE *fp = popen(cmd, "r");
        if (fp) {
            size_t rn = fread(out, 1, sizeof(out) - 1, fp);
            pclose(fp);
            while (rn > 0 && (out[rn - 1] == '\n' || out[rn - 1] == '\r')) out[--rn] = '\0';
        }
        if (out[0] == '{') {
            send_resp(cfd, "200 OK", "application/json", out, strlen(out));
        } else {
            send_resp(cfd, "500 Err", "application/json", "{\"ok\":false,\"error\":\"r2_test_exec_failed\"}", 41);
        }
    } else if (strcmp(path, "/api/ptz") == 0) {
        int stop = get_param_int(qs, "stop", 0);
        int center = get_param_int(qs, "center", 0);
        char bin[64], cmd[160];
        pick_bin("openfw_ptz", bin, sizeof(bin));
        if (stop) {
            snprintf(cmd, sizeof(cmd), "%s estop >/dev/null 2>&1", bin);
        } else if (center) {
            snprintf(cmd, sizeof(cmd), "%s center >/dev/null 2>&1", bin);
        } else {
            int m = get_param_int(qs, "motor", 0);
            int d = (get_param_int(qs, "dir", 1) >= 1) ? 1 : -1;
            if (m < 0 || m > 1) m = 0;
            int spd = 440;
            snprintf(cmd, sizeof(cmd), "%s step %d %d 400 %d >/dev/null 2>&1", bin, m, d, spd);
        }
        send_resp(cfd, "200 OK", "application/json", "{\"ok\":true}", 11);
        close(cfd);
        FILE *bf = fopen("/tmp/openfw_ptz_busy", "w");
        if (bf) { fprintf(bf, "1\n"); fclose(bf); }
        int rc = system(cmd);
        struct timespec pts;
        clock_gettime(CLOCK_MONOTONIC, &pts);
        long long until_ms = (long long)pts.tv_sec * 1000LL + pts.tv_nsec / 1000000LL + 1500LL;
        FILE *uf = fopen("/tmp/openfw_ptz_until", "w");
        if (uf) { fprintf(uf, "%lld\n", until_ms); fclose(uf); }
        unlink("/tmp/openfw_ptz_busy");
        fprintf(stderr, "[ptz] cmd='%s' rc=%d\n", cmd, rc);
        fflush(stderr);
        return;
    } else if (strcmp(path, "/api/siren") == 0) {
        int cur = (access("/tmp/openfw_siren_on", F_OK) == 0) ? 1 : 0;
        int on = get_param_int(qs, "on", cur ? 0 : 1) ? 1 : 0;
        if (on) {
            FILE *sf = fopen("/tmp/openfw_siren_on", "w");
            if (sf) { fprintf(sf, "1\n"); fclose(sf); }
        } else {
            unlink("/tmp/openfw_siren_on");
        }
        char out[48];
        int ol = snprintf(out, sizeof(out), "{\"ok\":true,\"siren\":%d}", on);
        send_resp(cfd, "200 OK", "application/json", out, (size_t)ol);
    } else if (strcmp(path, "/api/ircut") == 0) {
        int mode = get_param_int(qs, "mode", 0) ? 1 : 0;
        FILE *nf = fopen("/tmp/openfw_night", "w");
        if (nf) { fprintf(nf, "%d\n", mode); fclose(nf); }
        signal_rtsp(SIGUSR2);
        char bin[64], cmd[128];
        snprintf(cmd, sizeof(cmd), "%s %d >/dev/null 2>&1", pick_bin("openfw_ircut", bin, sizeof(bin)), mode);
        system(cmd);
        char out[64];
        int ol = snprintf(out, sizeof(out), "{\"ok\":true,\"mode\":%d}", mode);
        send_resp(cfd, "200 OK", "application/json", out, (size_t)ol);
    } else if (strcmp(path, "/api/time") == 0) {
        long ts = (long)get_param_int(qs, "ts", 0);
        int tz = get_param_int(qs, "tz", 60);
        if (tz < -720) tz = -720;
        if (tz > 840) tz = 840;
        if (ts > 1700000000L) {
            struct timeval tv;
            tv.tv_sec = ts;
            tv.tv_usec = 0;
            settimeofday(&tv, NULL);
        }
        FILE *tf = fopen("/tmp/openfw_tz_min", "w");
        if (tf) { fprintf(tf, "%d\n", tz); fclose(tf); }
        char out[80];
        int ol = snprintf(out, sizeof(out), "{\"ok\":true,\"ts\":%ld,\"tz\":%d}", (long)time(NULL), tz);
        send_resp(cfd, "200 OK", "application/json", out, (size_t)ol);
    } else if (strcmp(path, "/api/rec") == 0) {
        handle_rec_list(cfd, qs);
    } else if (strncmp(path, "/rec/", 5) == 0) {
        handle_rec_download(cfd, path + 5, qs, req);
    } else if (strcmp(path, "/api/rec_del") == 0) {
        handle_rec_delete(cfd, qs);
    } else if (strcmp(path, "/api/rec_del_batch") == 0 && strcmp(method, "POST") == 0) {
        handle_rec_delete_batch(cfd, req, n);
    } else if (strcmp(path, "/api/sd_format") == 0 && strcmp(method, "POST") == 0) {
        handle_sd_format(cfd);
    } else if (strcmp(path, "/api/wifi_scan") == 0) {
        handle_wifi_scan(cfd);
    } else if (strcmp(path, "/api/net_config") == 0) {
        handle_net_config(cfd);
    } else if (strcmp(path, "/api/logs") == 0) {
        handle_logs(cfd);
    } else if (strcmp(path, "/api/net_setup") == 0 && strcmp(method, "POST") == 0) {
        handle_net_setup(cfd, req, n);
        close(cfd);
        return;
    } else if (strcmp(path, "/api/status") == 0) {
        long total = 0, mfree = 0, up = 0;
        unsigned long long sd_mb = 0;
        FILE *mf = fopen("/proc/meminfo", "r");
        if (mf) {
            char line[128];
            while (fgets(line, sizeof(line), mf)) {
                sscanf(line, "MemTotal: %ld kB", &total);
                sscanf(line, "MemFree: %ld kB", &mfree);
            }
            fclose(mf);
        }
        FILE *uf = fopen("/proc/uptime", "r");
        if (uf) { double d = 0; if (fscanf(uf, "%lf", &d) == 1) up = (long)d; fclose(uf); }
        struct statvfs sv;
        if (statvfs("/tmp/sd", &sv) == 0) sd_mb = ((unsigned long long)sv.f_bavail * sv.f_frsize) / (1024ULL * 1024ULL);
        int eff_night = 0, eff_ir = 0;
        unsigned int ev_val = 0;
        FILE *nsf = fopen("/tmp/openfw_night_state", "r");
        if (nsf) {
            if (fscanf(nsf, "night=%d ir_led=%d ev=%u", &eff_night, &eff_ir, &ev_val) < 2) {}
            fclose(nsf);
        }
        int siren_on = (access("/tmp/openfw_siren_on", F_OK) == 0) ? 1 : 0;
        int privacy_on = (access("/tmp/openfw_privacy", F_OK) == 0) ? 1 : 0;
        double cur_pan = 178.0, cur_tilt = 14.0;
        int pfd = open("/dev/tmi8150b", O_RDONLY);
        if (pfd >= 0) {
            for (uint32_t m = 0; m < 2; ++m) {
                struct { int16_t ar; uint16_t ms; int32_t ts; int32_t pmin; int32_t pmax; int16_t ea; int8_t fw; uint8_t pad; uint32_t mid; } cap;
                struct { int32_t cs; uint16_t sp; uint8_t mv; uint8_t ca; int8_t dir; uint8_t pad[11]; uint32_t mid; } st;
                memset(&cap, 0, sizeof(cap)); cap.mid = m;
                memset(&st, 0, sizeof(st)); st.mid = m;
                if (ioctl(pfd, 0x4018de00, &cap) == 0 && ioctl(pfd, 0x4018de01, &st) == 0 && cap.ts > 0) {
                    double d = (double)st.cs * (double)cap.ar / (double)cap.ts;
                    if (m == 0) cur_pan = d; else cur_tilt = d;
                }
            }
            close(pfd);
        }
        int motion_on = 0;
        unsigned int motion_cnt = 0;
        FILE *msf = fopen("/tmp/openfw_motion_state", "r");
        if (msf) {
            if (fscanf(msf, "motion=%d count=%u", &motion_on, &motion_cnt) < 1) {}
            fclose(msf);
        }
        char r2_st[96] = "OFF";
        FILE *r2f = fopen("/tmp/openfw_r2_state", "r");
        if (r2f) {
            if (fgets(r2_st, sizeof(r2_st), r2f)) {
                size_t rl = strlen(r2_st);
                while (rl > 0 && (r2_st[rl-1] == '\n' || r2_st[rl-1] == '\r')) r2_st[--rl] = '\0';
            }
            fclose(r2f);
        }
        char tun_st[64] = "OFF";
        FILE *tf = fopen("/tmp/openfw_tunnel_state", "r");
        if (tf) {
            if (fgets(tun_st, sizeof(tun_st), tf)) {
                size_t tl = strlen(tun_st);
                while (tl > 0 && (tun_st[tl-1] == '\n' || tun_st[tl-1] == '\r')) tun_st[--tl] = '\0';
            }
            fclose(tf);
        }
        char out[640];
        int ol = snprintf(out, sizeof(out),
                          "{\"uptime\":%ld,\"ts\":%ld,\"mem_total_kb\":%ld,\"mem_free_kb\":%ld,\"sd_free_mb\":%llu,\"night\":%d,\"ir_led\":%d,\"ev\":%u,\"siren\":%d,\"privacy\":%d,\"pan\":%.1f,\"tilt\":%.1f,\"motion\":%d,\"motion_count\":%u,\"r2_status\":\"",
                          up, (long)time(NULL), total, mfree, sd_mb, eff_night, eff_ir, ev_val, siren_on, privacy_on, cur_pan, cur_tilt, motion_on, motion_cnt);
        size_t pos = (size_t)ol;
        write_json_escaped(out, sizeof(out) - 96, &pos, r2_st);
        pos += (size_t)snprintf(out + pos, sizeof(out) - pos, "\",\"tunnel_status\":\"");
        write_json_escaped(out, sizeof(out) - 4, &pos, tun_st);
        out[pos++] = '"';
        out[pos++] = '}';
        send_resp(cfd, "200 OK", "application/json", out, pos);
    } else {
        send_resp(cfd, "404 Not Found", "text/plain", "not found", 9);
    }
    close(cfd);
}

static void* watchdog_thread(void *arg) {
    (void)arg;
    if (access("/dev/watchdog", F_OK) != 0) {
        mknod("/dev/watchdog", S_IFCHR | 0600, makedev(10, 130));
    }
    int wfd = open("/dev/watchdog", O_WRONLY);
    if (wfd < 0) return NULL;
    fcntl(wfd, F_SETFD, FD_CLOEXEC);
    while (g_running) {
        if (write(wfd, "1", 1) < 0) {}
        sleep(4);
    }
    if (write(wfd, "V", 1) < 0) {}
    close(wfd);
    return NULL;
}

static void* client_thread(void *arg) {
    int cfd = (int)(intptr_t)arg;
    struct timeval tv = {2, 0};
    setsockopt(cfd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    handle_client(cfd);
    return NULL;
}

int main(int argc, char **argv) {
    int opt;
    while ((opt = getopt(argc, argv, "p:")) != -1) {
        if (opt == 'p') g_port = atoi(optarg);
    }
    signal(SIGINT, sig_handler);
    signal(SIGTERM, sig_handler);
    signal(SIGPIPE, SIG_IGN);

    int sfd = socket(AF_INET, SOCK_STREAM, 0);
    if (sfd < 0) { perror("socket"); return 1; }
    int yes = 1;
    setsockopt(sfd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port = htons((uint16_t)g_port);

    if (bind(sfd, (struct sockaddr*)&addr, sizeof(addr)) < 0) { perror("bind"); close(sfd); return 1; }
    if (listen(sfd, 16) < 0) { perror("listen"); close(sfd); return 1; }

    printf("[openfw_web] Listening on http://0.0.0.0:%d/\n", g_port);
    fflush(stdout);

    {
        pthread_t wtid;
        pthread_attr_t wattr;
        pthread_attr_init(&wattr);
        pthread_attr_setstacksize(&wattr, 64 * 1024);
        pthread_attr_setdetachstate(&wattr, PTHREAD_CREATE_DETACHED);
        if (pthread_create(&wtid, &wattr, watchdog_thread, NULL) != 0) {
            perror("watchdog_thread");
        }
        pthread_attr_destroy(&wattr);
    }

    while (g_running) {
        int cfd = accept(sfd, NULL, NULL);
        if (cfd < 0) continue;
        pthread_t tid;
        pthread_attr_t attr;
        pthread_attr_init(&attr);
        pthread_attr_setstacksize(&attr, 128 * 1024);
        pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
        if (pthread_create(&tid, &attr, client_thread, (void*)(intptr_t)cfd) != 0) {
            handle_client(cfd);
        }
        pthread_attr_destroy(&attr);
    }
    close(sfd);
    return 0;
}
