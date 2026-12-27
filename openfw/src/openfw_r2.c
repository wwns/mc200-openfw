#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <signal.h>
#include <unistd.h>
#include <dirent.h>
#include <time.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <netdb.h>
#include <arpa/inet.h>

#include "mbedtls/net_sockets.h"
#include "mbedtls/ssl.h"
#include "mbedtls/entropy.h"
#include "mbedtls/ctr_drbg.h"
#include "mbedtls/md.h"
#include "mbedtls/sha256.h"

static volatile int g_running = 1;
static void sig_handler(int s) { (void)s; g_running = 0; }

typedef struct {
    int enable;
    int mode; // 0=OFF, 1=All, 2=Motion-only
    char endpoint[256];
    char bucket[128];
    char prefix[96];
    char access_key[128];
    char secret_key[128];
    int snap_interval;
    int sched_enable;
    char sched_start[8];
    char sched_end[8];
    char sched_days[8];
    int delete_after_upload;
    int tz_offset_min;
} r2_cfg_t;

static void trim_str(char *s) {
    size_t len = strlen(s);
    while (len > 0 && (s[len - 1] == ' ' || s[len - 1] == '\t' || s[len - 1] == '\r' || s[len - 1] == '\n')) s[--len] = '\0';
    size_t lead = 0;
    while (s[lead] == ' ' || s[lead] == '\t') lead++;
    if (lead > 0) memmove(s, s + lead, len - lead + 1);
}

static void load_r2_cfg(r2_cfg_t *c) {
    memset(c, 0, sizeof(*c));
    c->mode = -1;
    c->snap_interval = 60;
    snprintf(c->sched_start, sizeof(c->sched_start), "00:00");
    snprintf(c->sched_end, sizeof(c->sched_end), "23:59");
    snprintf(c->sched_days, sizeof(c->sched_days), "1111111");
    c->tz_offset_min = 60;
    FILE *f = fopen("/tmp/sd/openfw.conf", "r");
    if (!f) return;
    char line[320];
    while (fgets(line, sizeof(line), f)) {
        if (line[0] == '#' || line[0] == '\n' || line[0] == '\r') continue;
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        char *k = line, *v = eq + 1;
        size_t vl = strlen(v);
        while (vl > 0 && (v[vl - 1] == '\n' || v[vl - 1] == '\r')) v[--vl] = '\0';
        if (strcmp(k, "r2_enable") == 0) c->enable = atoi(v) ? 1 : 0;
        else if (strcmp(k, "r2_mode") == 0) c->mode = atoi(v);
        else if (strcmp(k, "r2_endpoint") == 0) snprintf(c->endpoint, sizeof(c->endpoint), "%s", v);
        else if (strcmp(k, "r2_bucket") == 0) snprintf(c->bucket, sizeof(c->bucket), "%s", v);
        else if (strcmp(k, "r2_prefix") == 0) snprintf(c->prefix, sizeof(c->prefix), "%s", v);
        else if (strcmp(k, "r2_access_key") == 0) snprintf(c->access_key, sizeof(c->access_key), "%s", v);
        else if (strcmp(k, "r2_secret_key") == 0) snprintf(c->secret_key, sizeof(c->secret_key), "%s", v);
        else if (strcmp(k, "r2_snap_interval_sec") == 0) c->snap_interval = atoi(v);
        else if (strcmp(k, "r2_sched_enable") == 0) c->sched_enable = atoi(v) ? 1 : 0;
        else if (strcmp(k, "r2_sched_start") == 0) snprintf(c->sched_start, sizeof(c->sched_start), "%s", v);
        else if (strcmp(k, "r2_sched_end") == 0) snprintf(c->sched_end, sizeof(c->sched_end), "%s", v);
        else if (strcmp(k, "r2_sched_days") == 0) snprintf(c->sched_days, sizeof(c->sched_days), "%s", v);
        else if (strcmp(k, "r2_delete_after_upload") == 0) c->delete_after_upload = atoi(v) ? 1 : 0;
        else if (strcmp(k, "tz_offset_min") == 0) c->tz_offset_min = atoi(v);
    }
    fclose(f);
    trim_str(c->endpoint);
    trim_str(c->bucket);
    trim_str(c->prefix);
    trim_str(c->access_key);
    trim_str(c->secret_key);
    if (c->mode < 0 || c->mode > 3) c->mode = c->enable ? 1 : 0;
    if (c->snap_interval < 10) c->snap_interval = 60;
    FILE *tf = fopen("/tmp/openfw_tz_min", "r");
    if (tf) {
        int tz = c->tz_offset_min;
        if (fscanf(tf, "%d", &tz) == 1) c->tz_offset_min = tz;
        fclose(tf);
    }
}

static void write_state(const char *msg) {
    FILE *f = fopen("/tmp/openfw_r2_state", "w");
    if (f) { fprintf(f, "%s\n", msg); fclose(f); }
}

static void to_hex(const uint8_t *in, size_t len, char *out) {
    static const char hx[] = "0123456789abcdef";
    for (size_t i = 0; i < len; ++i) {
        out[i * 2] = hx[(in[i] >> 4) & 0x0F];
        out[i * 2 + 1] = hx[in[i] & 0x0F];
    }
    out[len * 2] = '\0';
}

static void sha256_hex(const void *data, size_t len, char *out_hex) {
    uint8_t hash[32];
    mbedtls_sha256_context ctx;
    mbedtls_sha256_init(&ctx);
    mbedtls_sha256_starts_ret(&ctx, 0);
    mbedtls_sha256_update_ret(&ctx, (const unsigned char *)data, len);
    mbedtls_sha256_finish_ret(&ctx, hash);
    mbedtls_sha256_free(&ctx);
    to_hex(hash, 32, out_hex);
}

static int sha256_file(const char *path, size_t *out_sz, char *out_hex) {
    FILE *fp = fopen(path, "rb");
    if (!fp) return -1;
    mbedtls_sha256_context ctx;
    mbedtls_sha256_init(&ctx);
    mbedtls_sha256_starts_ret(&ctx, 0);
    uint8_t io_buf[16384];
    size_t total = 0, nr;
    while ((nr = fread(io_buf, 1, sizeof(io_buf), fp)) > 0) {
        mbedtls_sha256_update_ret(&ctx, io_buf, nr);
        total += nr;
    }
    int ferr = ferror(fp);
    fclose(fp);
    if (ferr || total == 0 || total > 64UL * 1024UL * 1024UL) {
        mbedtls_sha256_free(&ctx);
        return -1;
    }
    uint8_t hash[32];
    mbedtls_sha256_finish_ret(&ctx, hash);
    mbedtls_sha256_free(&ctx);
    to_hex(hash, 32, out_hex);
    *out_sz = total;
    return 0;
}

static void hmac_sha256(const uint8_t *key, size_t key_len, const void *data, size_t data_len, uint8_t *out) {
    const mbedtls_md_info_t *md = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
    mbedtls_md_hmac(md, key, key_len, (const unsigned char *)data, data_len, out);
}

static int r2_put_common(const r2_cfg_t *cfg, const char *local_path, const uint8_t *mem_buf, size_t nr, const char *payload_hash, const char *object_key, const char *ctype, char *err_buf, size_t err_sz) {
    if (err_buf && err_sz > 0) err_buf[0] = '\0';

    char host[256];
    const char *hp = cfg->endpoint;
    if (strncmp(hp, "https://", 8) == 0) hp += 8;
    else if (strncmp(hp, "http://", 7) == 0) hp += 7;
    snprintf(host, sizeof(host), "%s", hp);
    char *slash = strchr(host, '/');
    if (slash) *slash = '\0';

    char uri[384];
    snprintf(uri, sizeof(uri), "/%s/%s", cfg->bucket, object_key);

    time_t now = time(NULL);
    struct tm gtm;
    gmtime_r(&now, &gtm);
    char amz_date[32], date_stamp[16];
    strftime(amz_date, sizeof(amz_date), "%Y%m%dT%H%M%SZ", &gtm);
    strftime(date_stamp, sizeof(date_stamp), "%Y%m%d", &gtm);

    char canon_req[1024];
    snprintf(canon_req, sizeof(canon_req),
             "PUT\n%s\n\nhost:%s\nx-amz-content-sha256:%s\nx-amz-date:%s\n\nhost;x-amz-content-sha256;x-amz-date\n%s",
             uri, host, payload_hash, amz_date, payload_hash);

    char canon_hash[65];
    sha256_hex(canon_req, strlen(canon_req), canon_hash);

    char str_to_sign[512];
    snprintf(str_to_sign, sizeof(str_to_sign),
             "AWS4-HMAC-SHA256\n%s\n%s/auto/s3/aws4_request\n%s",
             amz_date, date_stamp, canon_hash);

    uint8_t k_secret[160], k_date[32], k_region[32], k_service[32], k_signing[32], sig[32];
    int ksl = snprintf((char *)k_secret, sizeof(k_secret), "AWS4%s", cfg->secret_key);
    hmac_sha256(k_secret, (size_t)ksl, date_stamp, strlen(date_stamp), k_date);
    hmac_sha256(k_date, 32, "auto", 4, k_region);
    hmac_sha256(k_region, 32, "s3", 2, k_service);
    hmac_sha256(k_service, 32, "aws4_request", 12, k_signing);
    hmac_sha256(k_signing, 32, str_to_sign, strlen(str_to_sign), sig);

    char sig_hex[65];
    to_hex(sig, 32, sig_hex);

    char req_hdr[1536];
    int hlen = snprintf(req_hdr, sizeof(req_hdr),
                        "PUT %s HTTP/1.1\r\n"
                        "Host: %s\r\n"
                        "Content-Type: %s\r\n"
                        "Content-Length: %zu\r\n"
                        "x-amz-content-sha256: %s\r\n"
                        "x-amz-date: %s\r\n"
                        "Authorization: AWS4-HMAC-SHA256 Credential=%s/%s/auto/s3/aws4_request, SignedHeaders=host;x-amz-content-sha256;x-amz-date, Signature=%s\r\n"
                        "Connection: close\r\n\r\n",
                        uri, host, ctype, nr, payload_hash, amz_date, cfg->access_key, date_stamp, sig_hex);
    if (hlen < 0 || (size_t)hlen >= sizeof(req_hdr)) {
        if (err_buf && err_sz > 0) snprintf(err_buf, err_sz, "HDR_OVERFLOW");
        return -1;
    }

    mbedtls_net_context server_fd;
    mbedtls_ssl_context ssl;
    mbedtls_ssl_config conf;
    mbedtls_entropy_context entropy;
    mbedtls_ctr_drbg_context ctr_drbg;
    mbedtls_net_init(&server_fd);
    mbedtls_ssl_init(&ssl);
    mbedtls_ssl_config_init(&conf);
    mbedtls_entropy_init(&entropy);
    mbedtls_ctr_drbg_init(&ctr_drbg);

    int http_code = -1;
    int rc = mbedtls_ctr_drbg_seed(&ctr_drbg, mbedtls_entropy_func, &entropy, (const unsigned char *)"openfw_r2", 9);
    if (rc == 0) rc = mbedtls_net_connect(&server_fd, host, "443", MBEDTLS_NET_PROTO_TCP);
    if (rc != 0) {
        if (err_buf && err_sz > 0) snprintf(err_buf, err_sz, "DNS/TCP -0x%04X", (unsigned)(-rc));
        goto cleanup;
    }
    if (mbedtls_ssl_config_defaults(&conf, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT) != 0) {
        if (err_buf && err_sz > 0) snprintf(err_buf, err_sz, "TLS_CFG");
        goto cleanup;
    }
    mbedtls_ssl_conf_authmode(&conf, MBEDTLS_SSL_VERIFY_NONE);
    mbedtls_ssl_conf_rng(&conf, mbedtls_ctr_drbg_random, &ctr_drbg);
    if (mbedtls_ssl_setup(&ssl, &conf) != 0 || mbedtls_ssl_set_hostname(&ssl, host) != 0) {
        if (err_buf && err_sz > 0) snprintf(err_buf, err_sz, "TLS_SETUP");
        goto cleanup;
    }
    mbedtls_ssl_set_bio(&ssl, &server_fd, mbedtls_net_send, mbedtls_net_recv, NULL);
    int hs;
    while ((hs = mbedtls_ssl_handshake(&ssl)) != 0) {
        if (hs != MBEDTLS_ERR_SSL_WANT_READ && hs != MBEDTLS_ERR_SSL_WANT_WRITE) break;
    }
    if (hs != 0) {
        if (err_buf && err_sz > 0) snprintf(err_buf, err_sz, "TLS -0x%04X", (unsigned)(-hs));
        goto cleanup;
    }
    int off = 0, ok = 1;
    while (off < hlen) {
        int w = mbedtls_ssl_write(&ssl, (const unsigned char *)req_hdr + off, (size_t)(hlen - off));
        if (w > 0) off += w;
        else if (w != MBEDTLS_ERR_SSL_WANT_READ && w != MBEDTLS_ERR_SSL_WANT_WRITE) { ok = 0; break; }
    }
    if (ok && local_path) {
        FILE *fp = fopen(local_path, "rb");
        if (!fp) ok = 0;
        else {
            uint8_t io_buf[16384];
            size_t nread;
            while (ok && (nread = fread(io_buf, 1, sizeof(io_buf), fp)) > 0) {
                size_t boff = 0;
                while (boff < nread) {
                    int w = mbedtls_ssl_write(&ssl, io_buf + boff, nread - boff);
                    if (w > 0) boff += (size_t)w;
                    else if (w != MBEDTLS_ERR_SSL_WANT_READ && w != MBEDTLS_ERR_SSL_WANT_WRITE) { ok = 0; break; }
                }
            }
            fclose(fp);
        }
    } else if (ok && mem_buf) {
        size_t boff = 0;
        while (boff < nr) {
            size_t chunk = (nr - boff > 16384) ? 16384 : (nr - boff);
            int w = mbedtls_ssl_write(&ssl, mem_buf + boff, chunk);
            if (w > 0) boff += (size_t)w;
            else if (w != MBEDTLS_ERR_SSL_WANT_READ && w != MBEDTLS_ERR_SSL_WANT_WRITE) { ok = 0; break; }
        }
    }
    if (ok) {
        char resp[1024] = {0};
        int tot = 0;
        while (tot < (int)sizeof(resp) - 1) {
            int r = mbedtls_ssl_read(&ssl, (unsigned char *)resp + tot, sizeof(resp) - 1 - (size_t)tot);
            if (r > 0) tot += r;
            else break;
        }
        if (tot > 0) sscanf(resp, "HTTP/%*s %d", &http_code);
        if ((http_code < 200 || http_code >= 300) && err_buf && err_sz > 0) {
            const char *cs = strstr(resp, "<Code>");
            const char *ce = cs ? strstr(cs + 6, "</Code>") : NULL;
            if (cs && ce && ce > cs + 6 && (ce - (cs + 6)) < 48) {
                snprintf(err_buf, err_sz, "HTTP %d (%.*s)", http_code, (int)(ce - (cs + 6)), cs + 6);
            } else if (http_code > 0) {
                snprintf(err_buf, err_sz, "HTTP %d", http_code);
            } else {
                snprintf(err_buf, err_sz, "EMPTY_RESP");
            }
        }
    } else if (err_buf && err_sz > 0) {
        snprintf(err_buf, err_sz, "SSL_WRITE_ERR");
    }

cleanup:
    mbedtls_ssl_close_notify(&ssl);
    mbedtls_net_free(&server_fd);
    mbedtls_ssl_free(&ssl);
    mbedtls_ssl_config_free(&conf);
    mbedtls_ctr_drbg_free(&ctr_drbg);
    mbedtls_entropy_free(&entropy);
    return http_code;
}

static int r2_put_mem(const r2_cfg_t *cfg, const void *data, size_t len, const char *object_key, const char *ctype, char *err_buf, size_t err_sz) {
    char payload_hash[65];
    sha256_hex(data, len, payload_hash);
    return r2_put_common(cfg, NULL, (const uint8_t *)data, len, payload_hash, object_key, ctype, err_buf, err_sz);
}

static int r2_put_file(const r2_cfg_t *cfg, const char *local_path, const char *object_key, const char *ctype, char *err_buf, size_t err_sz) {
    struct stat st;
    if (stat(local_path, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0 && st.st_size <= 512 * 1024) {
        FILE *fp = fopen(local_path, "rb");
        if (fp) {
            uint8_t *buf = (uint8_t *)malloc((size_t)st.st_size);
            if (buf) {
                size_t nr = fread(buf, 1, (size_t)st.st_size, fp);
                fclose(fp);
                if (nr > 0) {
                    int rc = r2_put_mem(cfg, buf, nr, object_key, ctype, err_buf, err_sz);
                    free(buf);
                    return rc;
                }
                free(buf);
            } else {
                fclose(fp);
            }
        }
    }
    size_t sz = 0;
    char payload_hash[65];
    if (sha256_file(local_path, &sz, payload_hash) != 0) {
        if (err_buf && err_sz > 0) snprintf(err_buf, err_sz, "FILE_READ_ERR");
        return -1;
    }
    return r2_put_common(cfg, local_path, NULL, sz, payload_hash, object_key, ctype, err_buf, err_sz);
}

static int is_uploaded(const char *name) {
    FILE *f = fopen("/tmp/sd/r2_uploaded.txt", "r");
    if (!f) return 0;
    char line[128];
    int found = 0;
    while (fgets(line, sizeof(line), f)) {
        size_t l = strlen(line);
        while (l > 0 && (line[l - 1] == '\n' || line[l - 1] == '\r')) line[--l] = '\0';
        if (strcmp(line, name) == 0) { found = 1; break; }
    }
    fclose(f);
    return found;
}

static void mark_uploaded(const char *name) {
    FILE *f = fopen("/tmp/sd/r2_uploaded.txt", "a");
    if (f) { fprintf(f, "%s\n", name); fclose(f); }
}

static int is_schedule_active(time_t utc_now, int tz_min, int en, const char *start_s, const char *end_s, const char *days_s) {
    if (!en) return 1;
    time_t local_t = utc_now + (time_t)tz_min * 60;
    struct tm lt;
    gmtime_r(&local_t, &lt);
    int mon_idx = (lt.tm_wday == 0) ? 6 : (lt.tm_wday - 1);
    if (strlen(days_s) >= 7 && days_s[mon_idx] == '0') return 0;
    int sh = 0, sm = 0, eh = 23, em = 59;
    if (sscanf(start_s, "%d:%d", &sh, &sm) != 2) { sh = 0; sm = 0; }
    if (sscanf(end_s, "%d:%d", &eh, &em) != 2) { eh = 23; em = 59; }
    int cur_m = lt.tm_hour * 60 + lt.tm_min;
    int s_m = sh * 60 + sm;
    int e_m = eh * 60 + em;
    if (s_m <= e_m) return (cur_m >= s_m && cur_m <= e_m) ? 1 : 0;
    return (cur_m >= s_m || cur_m <= e_m) ? 1 : 0;
}

static void sntp_try_sync(void) {
    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    if (getaddrinfo("pool.ntp.org", "123", &hints, &res) != 0 || !res) return;
    int fd = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (fd >= 0) {
        struct timeval tv;
        tv.tv_sec = 2; tv.tv_usec = 0;
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        uint8_t pkt[48];
        memset(pkt, 0, sizeof(pkt));
        pkt[0] = 0x1B; // LI=0, VN=3, Mode=3 (client)
        if (sendto(fd, pkt, sizeof(pkt), 0, res->ai_addr, res->ai_addrlen) == sizeof(pkt)) {
            ssize_t r = recv(fd, pkt, sizeof(pkt), 0);
            if (r >= 48) {
                uint32_t sec = ((uint32_t)pkt[40] << 24) | ((uint32_t)pkt[41] << 16) | ((uint32_t)pkt[42] << 8) | pkt[43];
                if (sec > 2208988800UL) {
                    struct timeval stv;
                    stv.tv_sec = (time_t)(sec - 2208988800UL);
                    stv.tv_usec = 0;
                    settimeofday(&stv, NULL);
                }
            }
        }
        close(fd);
    }
    freeaddrinfo(res);
}

static void build_obj_key(const r2_cfg_t *cfg, const char *subpath, char *out, size_t out_sz) {
    const char *p = cfg->prefix;
    while (*p == '/') p++;
    if (*p) {
        size_t plen = strlen(p);
        while (plen > 0 && p[plen - 1] == '/') plen--;
        if (plen > 0) {
            snprintf(out, out_sz, "%.*s/%s", (int)plen, p, subpath);
            return;
        }
    }
    snprintf(out, out_sz, "%s", subpath);
}

int main(int argc, char **argv) {
    signal(SIGINT, sig_handler);
    signal(SIGTERM, sig_handler);
    signal(SIGPIPE, SIG_IGN);

    if (argc >= 2 && strcmp(argv[1], "--test") == 0) {
        r2_cfg_t cfg;
        load_r2_cfg(&cfg);
        if (!cfg.endpoint[0] || !cfg.bucket[0] || !cfg.access_key[0] || !cfg.secret_key[0]) {
            printf("{\"ok\":false,\"http\":0,\"error\":\"Brak konfiguracji R2\"}\n");
            return 1;
        }
        if (time(NULL) < 1767225600L) sntp_try_sync();
        char key[224], err[96];
        build_obj_key(&cfg, "ping.txt", key, sizeof(key));
        const char *msg = "openfw r2 test ok\n";
        int code = r2_put_mem(&cfg, msg, strlen(msg), key, "text/plain", err, sizeof(err));
        if (code >= 200 && code < 300) {
            printf("{\"ok\":true,\"http\":%d,\"key\":\"%s\"}\n", code, key);
            return 0;
        }
        printf("{\"ok\":false,\"http\":%d,\"error\":\"%s\"}\n", code, err[0] ? err : "UPLOAD_ERR");
        return 1;
    }

    time_t last_snap = 0;
    time_t last_ntp = 0;
    int backoff_sec = 5;
    while (g_running) {
        r2_cfg_t cfg;
        load_r2_cfg(&cfg);
        if ((!cfg.enable && cfg.mode == 0) || cfg.mode == 0 || !cfg.endpoint[0] || !cfg.bucket[0] || !cfg.access_key[0] || !cfg.secret_key[0]) {
            write_state("OFF");
            backoff_sec = 5;
            sleep(5);
            continue;
        }

        time_t now = time(NULL);
        if (now < 1767225600L || (now - last_ntp) >= 21600) {
            sntp_try_sync();
            now = time(NULL);
            last_ntp = now;
        }

        if (!is_schedule_active(now, cfg.tz_offset_min, cfg.sched_enable, cfg.sched_start, cfg.sched_end, cfg.sched_days)) {
            write_state("SCHED_WAIT");
            sleep(10);
            continue;
        }

        int motion_now = 0;
        long last_mot_ts = 0;
        FILE *mf = fopen("/tmp/openfw_motion_state", "r");
        if (mf) {
            unsigned int mc = 0;
            if (fscanf(mf, "motion=%d count=%u last_ts=%ld", &motion_now, &mc, &last_mot_ts) >= 1) {}
            fclose(mf);
        }
        int want_snap = (cfg.mode == 1 || cfg.mode == 3) || (cfg.mode == 2 && (motion_now || (last_mot_ts > 0 && (now - last_mot_ts) <= cfg.snap_interval)));

        if (want_snap && (now - last_snap >= cfg.snap_interval)) {
            const char *snap_src = (access("/dev/shm/live.jpg", R_OK) == 0) ? "/dev/shm/live.jpg" : "/tmp/snap.jpg";
            if (access(snap_src, R_OK) != 0) {
                FILE *pf = fopen("/tmp/openfw_rtsp.pid", "r");
                if (pf) {
                    int pid = 0;
                    if (fscanf(pf, "%d", &pid) == 1 && pid > 1) kill(pid, SIGUSR1);
                    fclose(pf);
                    usleep(250000);
                }
            }
            if (access(snap_src, R_OK) == 0) {
                time_t local_t = now + (time_t)cfg.tz_offset_min * 60;
                struct tm ltm;
                gmtime_r(&local_t, &ltm);
                char sub[96], key[224];
                snprintf(sub, sizeof(sub), "snapshots/snap_%04d%02d%02d_%02d%02d%02d.jpg",
                         ltm.tm_year + 1900, ltm.tm_mon + 1, ltm.tm_mday, ltm.tm_hour, ltm.tm_min, ltm.tm_sec);
                build_obj_key(&cfg, sub, key, sizeof(key));
                char err[96];
                int code = r2_put_file(&cfg, snap_src, key, "image/jpeg", err, sizeof(err));
                char st[128];
                if (code >= 200 && code < 300) {
                    snprintf(st, sizeof(st), "OK (%s)", sub);
                    last_snap = now;
                    backoff_sec = 5;
                } else {
                    snprintf(st, sizeof(st), "ERR %s (retry %ds)", err[0] ? err : "HTTP", backoff_sec);
                    if (backoff_sec < 60) backoff_sec = (backoff_sec == 5) ? 15 : 60;
                }
                write_state(st);
            }
        }

        DIR *d = (cfg.mode != 3) ? opendir("/tmp/sd/rec") : NULL;
        if (d) {
            struct dirent *ent;
            while (g_running && (ent = readdir(d)) != NULL) {
                int is_mot = (strncmp(ent->d_name, "MOT_", 4) == 0);
                int is_rec = (strncmp(ent->d_name, "REC_", 4) == 0);
                if (!is_mot && !is_rec) continue;
                if (cfg.mode == 2 && !is_mot) continue;
                if (is_uploaded(ent->d_name)) continue;
                char full[192];
                snprintf(full, sizeof(full), "/tmp/sd/rec/%s", ent->d_name);
                struct stat st;
                if (stat(full, &st) == 0 && S_ISREG(st.st_mode) && (now - st.st_mtime) >= 15) {
                    char sub[128], key[256];
                    snprintf(sub, sizeof(sub), "recordings/%s", ent->d_name);
                    build_obj_key(&cfg, sub, key, sizeof(key));
                    char err[96];
                    size_t nlen = strlen(ent->d_name);
                    const char *ctype = "video/h264";
                    if (nlen > 4 && strcmp(ent->d_name + nlen - 4, ".mp4") == 0) ctype = "video/mp4";
                    else if (nlen > 4 && strcmp(ent->d_name + nlen - 4, ".jpg") == 0) ctype = "image/jpeg";
                    int code = r2_put_file(&cfg, full, key, ctype, err, sizeof(err));
                    if (code >= 200 && code < 300) {
                        mark_uploaded(ent->d_name);
                        if (cfg.delete_after_upload) unlink(full);
                        char sbuf[96];
                        snprintf(sbuf, sizeof(sbuf), "OK (%s)", ent->d_name);
                        write_state(sbuf);
                        backoff_sec = 5;
                    } else {
                        char sbuf[128];
                        snprintf(sbuf, sizeof(sbuf), "ERR %s (retry %ds)", err[0] ? err : "HTTP", backoff_sec);
                        write_state(sbuf);
                        if (backoff_sec < 60) backoff_sec = (backoff_sec == 5) ? 15 : 60;
                    }
                    break; // one segment per cycle
                }
            }
            closedir(d);
        }
        sleep((unsigned int)backoff_sec);
    }
    return 0;
}
