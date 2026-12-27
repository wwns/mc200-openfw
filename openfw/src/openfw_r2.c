#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <signal.h>
#include <unistd.h>
#include <dirent.h>
#include <time.h>
#include <sys/stat.h>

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
    char endpoint[256];
    char bucket[128];
    char access_key[128];
    char secret_key[128];
    int snap_interval;
} r2_cfg_t;

static void load_r2_cfg(r2_cfg_t *c) {
    memset(c, 0, sizeof(*c));
    c->snap_interval = 60;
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
        else if (strcmp(k, "r2_endpoint") == 0) snprintf(c->endpoint, sizeof(c->endpoint), "%s", v);
        else if (strcmp(k, "r2_bucket") == 0) snprintf(c->bucket, sizeof(c->bucket), "%s", v);
        else if (strcmp(k, "r2_access_key") == 0) snprintf(c->access_key, sizeof(c->access_key), "%s", v);
        else if (strcmp(k, "r2_secret_key") == 0) snprintf(c->secret_key, sizeof(c->secret_key), "%s", v);
        else if (strcmp(k, "r2_snap_interval_sec") == 0) c->snap_interval = atoi(v);
    }
    fclose(f);
    if (c->snap_interval < 10) c->snap_interval = 60;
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

static void hmac_sha256(const uint8_t *key, size_t key_len, const void *data, size_t data_len, uint8_t *out) {
    const mbedtls_md_info_t *md = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
    mbedtls_md_hmac(md, key, key_len, (const unsigned char *)data, data_len, out);
}

static int r2_put_file(const r2_cfg_t *cfg, const char *local_path, const char *object_key, const char *ctype) {
    FILE *fp = fopen(local_path, "rb");
    if (!fp) return -1;
    fseek(fp, 0, SEEK_END);
    long sz = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (sz <= 0 || sz > 24 * 1024 * 1024) { fclose(fp); return -1; }
    uint8_t *buf = (uint8_t *)malloc((size_t)sz);
    if (!buf) { fclose(fp); return -1; }
    size_t nr = fread(buf, 1, (size_t)sz, fp);
    fclose(fp);
    if (nr != (size_t)sz) { free(buf); return -1; }

    char host[256];
    const char *hp = cfg->endpoint;
    if (strncmp(hp, "https://", 8) == 0) hp += 8;
    else if (strncmp(hp, "http://", 7) == 0) hp += 7;
    snprintf(host, sizeof(host), "%s", hp);
    char *slash = strchr(host, '/');
    if (slash) *slash = '\0';

    char uri[384];
    snprintf(uri, sizeof(uri), "/%s/%s", cfg->bucket, object_key);

    char payload_hash[65];
    sha256_hex(buf, nr, payload_hash);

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
    if (mbedtls_ctr_drbg_seed(&ctr_drbg, mbedtls_entropy_func, &entropy, (const unsigned char *)"openfw_r2", 9) == 0 &&
        mbedtls_net_connect(&server_fd, host, "443", MBEDTLS_NET_PROTO_TCP) == 0 &&
        mbedtls_ssl_config_defaults(&conf, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT) == 0) {
        mbedtls_ssl_conf_authmode(&conf, MBEDTLS_SSL_VERIFY_NONE);
        mbedtls_ssl_conf_rng(&conf, mbedtls_ctr_drbg_random, &ctr_drbg);
        if (mbedtls_ssl_setup(&ssl, &conf) == 0 && mbedtls_ssl_set_hostname(&ssl, host) == 0) {
            mbedtls_ssl_set_bio(&ssl, &server_fd, mbedtls_net_send, mbedtls_net_recv, NULL);
            int hs;
            while ((hs = mbedtls_ssl_handshake(&ssl)) != 0) {
                if (hs != MBEDTLS_ERR_SSL_WANT_READ && hs != MBEDTLS_ERR_SSL_WANT_WRITE) break;
            }
            if (hs == 0) {
                int off = 0, ok = 1;
                while (off < hlen) {
                    int w = mbedtls_ssl_write(&ssl, (const unsigned char *)req_hdr + off, (size_t)(hlen - off));
                    if (w > 0) off += w;
                    else if (w != MBEDTLS_ERR_SSL_WANT_READ && w != MBEDTLS_ERR_SSL_WANT_WRITE) { ok = 0; break; }
                }
                size_t boff = 0;
                while (ok && boff < nr) {
                    size_t chunk = (nr - boff > 16384) ? 16384 : (nr - boff);
                    int w = mbedtls_ssl_write(&ssl, buf + boff, chunk);
                    if (w > 0) boff += (size_t)w;
                    else if (w != MBEDTLS_ERR_SSL_WANT_READ && w != MBEDTLS_ERR_SSL_WANT_WRITE) { ok = 0; break; }
                }
                if (ok) {
                    char resp[512] = {0};
                    int r = mbedtls_ssl_read(&ssl, (unsigned char *)resp, sizeof(resp) - 1);
                    if (r > 0) sscanf(resp, "HTTP/%*s %d", &http_code);
                }
            }
        }
    }

    mbedtls_ssl_close_notify(&ssl);
    mbedtls_net_free(&server_fd);
    mbedtls_ssl_free(&ssl);
    mbedtls_ssl_config_free(&conf);
    mbedtls_ctr_drbg_free(&ctr_drbg);
    mbedtls_entropy_free(&entropy);
    free(buf);
    return http_code;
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

int main(void) {
    signal(SIGINT, sig_handler);
    signal(SIGTERM, sig_handler);
    signal(SIGPIPE, SIG_IGN);

    time_t last_snap = 0;
    while (g_running) {
        r2_cfg_t cfg;
        load_r2_cfg(&cfg);
        if (!cfg.enable || !cfg.endpoint[0] || !cfg.bucket[0] || !cfg.access_key[0] || !cfg.secret_key[0]) {
            write_state("OFF");
            sleep(5);
            continue;
        }

        time_t now = time(NULL);
        if (now - last_snap >= cfg.snap_interval) {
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
                struct tm ltm;
                localtime_r(&now, &ltm);
                char key[128];
                snprintf(key, sizeof(key), "snapshots/snap_%04d%02d%02d_%02d%02d%02d.jpg",
                         ltm.tm_year + 1900, ltm.tm_mon + 1, ltm.tm_mday, ltm.tm_hour, ltm.tm_min, ltm.tm_sec);
                int code = r2_put_file(&cfg, snap_src, key, "image/jpeg");
                char st[96];
                if (code >= 200 && code < 300) {
                    snprintf(st, sizeof(st), "OK (%s)", key);
                    last_snap = now;
                } else {
                    snprintf(st, sizeof(st), "ERR HTTP %d", code);
                }
                write_state(st);
            }
        }

        DIR *d = opendir("/tmp/sd/rec");
        if (d) {
            struct dirent *ent;
            while (g_running && (ent = readdir(d)) != NULL) {
                if (strncmp(ent->d_name, "REC_", 4) != 0) continue;
                if (is_uploaded(ent->d_name)) continue;
                char full[192];
                snprintf(full, sizeof(full), "/tmp/sd/rec/%s", ent->d_name);
                struct stat st;
                if (stat(full, &st) == 0 && S_ISREG(st.st_mode) && (now - st.st_mtime) >= 15) {
                    char key[160];
                    snprintf(key, sizeof(key), "recordings/%s", ent->d_name);
                    int code = r2_put_file(&cfg, full, key, "video/h264");
                    if (code >= 200 && code < 300) {
                        mark_uploaded(ent->d_name);
                        char sbuf[96];
                        snprintf(sbuf, sizeof(sbuf), "OK (%s)", ent->d_name);
                        write_state(sbuf);
                    }
                    break; // one segment per cycle
                }
            }
            closedir(d);
        }
        sleep(5);
    }
    return 0;
}
