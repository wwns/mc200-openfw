#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <signal.h>
#include <unistd.h>
#include <time.h>
#include <errno.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <sys/select.h>
#include <netinet/in.h>
#include <arpa/inet.h>

#include "mbedtls/net_sockets.h"
#include "mbedtls/ssl.h"
#include "mbedtls/entropy.h"
#include "mbedtls/ctr_drbg.h"
#include "mbedtls/base64.h"

static volatile int g_running = 1;
static void sig_handler(int s) { (void)s; g_running = 0; }

typedef struct {
    int enable;
    char url[256];
    char token[128];
} tunnel_cfg_t;

static void trim_str(char *s) {
    size_t len = strlen(s);
    while (len > 0 && (s[len - 1] == ' ' || s[len - 1] == '\t' || s[len - 1] == '\r' || s[len - 1] == '\n')) s[--len] = '\0';
    size_t lead = 0;
    while (s[lead] == ' ' || s[lead] == '\t') lead++;
    if (lead > 0) memmove(s, s + lead, len - lead + 1);
}

static void write_state(const char *msg) {
    FILE *f = fopen("/tmp/openfw_tunnel_state", "w");
    if (f) { fprintf(f, "%s\n", msg); fclose(f); }
}

static void load_cfg(tunnel_cfg_t *c) {
    memset(c, 0, sizeof(*c));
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
        if (strcmp(k, "tunnel_enable") == 0) c->enable = atoi(v) ? 1 : 0;
        else if (strcmp(k, "tunnel_url") == 0) snprintf(c->url, sizeof(c->url), "%s", v);
        else if (strcmp(k, "tunnel_token") == 0) snprintf(c->token, sizeof(c->token), "%s", v);
    }
    fclose(f);
    trim_str(c->url);
    trim_str(c->token);
}

static int parse_ws_url(const char *url, char *host, size_t hsz, char *port, size_t psz, char *path, size_t pathsz) {
    const char *p = url;
    if (strncmp(p, "wss://", 6) == 0) p += 6;
    else if (strncmp(p, "https://", 8) == 0) p += 8;
    else if (strncmp(p, "ws://", 5) == 0 || strncmp(p, "http://", 7) == 0) return -1;
    if (!*p) return -1;

    const char *sl = strchr(p, '/');
    size_t hp_len = sl ? (size_t)(sl - p) : strlen(p);
    if (hp_len == 0 || hp_len >= hsz) return -1;

    char hp[256];
    snprintf(hp, sizeof(hp), "%.*s", (int)hp_len, p);
    char *col = strchr(hp, ':');
    if (col) {
        *col = '\0';
        snprintf(host, hsz, "%s", hp);
        snprintf(port, psz, "%s", col + 1);
    } else {
        snprintf(host, hsz, "%s", hp);
        snprintf(port, psz, "443");
    }
    if (sl && *sl) snprintf(path, pathsz, "%s", sl);
    else snprintf(path, pathsz, "/ws/cam");
    return (host[0] && port[0]) ? 0 : -1;
}

static void local_http_get(const char *path, char *resp_body, size_t rsz) {
    if (resp_body && rsz > 0) resp_body[0] = '\0';
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return;
    struct timeval tv = { 2, 0 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_port = htons(80);
    sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (connect(fd, (struct sockaddr *)&sa, sizeof(sa)) == 0) {
        char req[256];
        int rl = snprintf(req, sizeof(req), "GET %s HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n", path);
        if (rl > 0) send(fd, req, (size_t)rl, 0);
        if (resp_body && rsz > 1) {
            char buf[1024];
            size_t tot = 0;
            ssize_t n;
            while (tot < sizeof(buf) - 1 && (n = recv(fd, buf + tot, sizeof(buf) - 1 - tot, 0)) > 0) {
                tot += (size_t)n;
            }
            buf[tot] = '\0';
            const char *b = strstr(buf, "\r\n\r\n");
            if (b) snprintf(resp_body, rsz, "%s", b + 4);
        }
    }
    close(fd);
}

static int ssl_write_all(mbedtls_ssl_context *ssl, const uint8_t *buf, size_t len) {
    size_t off = 0;
    while (off < len && g_running) {
        int w = mbedtls_ssl_write(ssl, buf + off, len - off);
        if (w > 0) off += (size_t)w;
        else if (w != MBEDTLS_ERR_SSL_WANT_READ && w != MBEDTLS_ERR_SSL_WANT_WRITE) return -1;
        else usleep(5000);
    }
    return (off == len) ? 0 : -1;
}

static int ws_send_frame(mbedtls_ssl_context *ssl, mbedtls_ctr_drbg_context *drbg, uint8_t opcode, const uint8_t *data, size_t len) {
    uint8_t hdr[14];
    size_t hlen = 0;
    hdr[0] = (uint8_t)(0x80 | (opcode & 0x0F));
    if (len < 126) {
        hdr[1] = (uint8_t)(0x80 | len);
        hlen = 2;
    } else if (len <= 65535) {
        hdr[1] = (uint8_t)(0x80 | 126);
        hdr[2] = (uint8_t)((len >> 8) & 0xFF);
        hdr[3] = (uint8_t)(len & 0xFF);
        hlen = 4;
    } else {
        hdr[1] = (uint8_t)(0x80 | 127);
        for (int i = 0; i < 4; i++) hdr[2 + i] = 0;
        hdr[6] = (uint8_t)((len >> 24) & 0xFF);
        hdr[7] = (uint8_t)((len >> 16) & 0xFF);
        hdr[8] = (uint8_t)((len >> 8) & 0xFF);
        hdr[9] = (uint8_t)(len & 0xFF);
        hlen = 10;
    }
    uint8_t mask[4] = { 0x12, 0x34, 0x56, 0x78 };
    mbedtls_ctr_drbg_random(drbg, mask, 4);
    memcpy(hdr + hlen, mask, 4);
    hlen += 4;

    if (ssl_write_all(ssl, hdr, hlen) != 0) return -1;
    if (len == 0) return 0;

    uint8_t chunk[8192];
    size_t off = 0;
    while (off < len) {
        size_t n = (len - off > sizeof(chunk)) ? sizeof(chunk) : (len - off);
        for (size_t i = 0; i < n; i++) chunk[i] = data[off + i] ^ mask[(off + i) & 3];
        if (ssl_write_all(ssl, chunk, n) != 0) return -1;
        off += n;
    }
    return 0;
}

static int json_get_int(const char *js, const char *key, int defv) {
    char pat[48];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(js, pat);
    if (!p) return defv;
    p = strchr(p + strlen(pat), ':');
    if (!p) return defv;
    p++;
    while (*p == ' ' || *p == '\t') p++;
    return atoi(p);
}

static void handle_ws_text(mbedtls_ssl_context *ssl, mbedtls_ctr_drbg_context *drbg, const char *msg, int *live_on, time_t *live_until) {
    if (strstr(msg, "\"cmd\":\"live\"") || strstr(msg, "\"cmd\": \"live\"")) {
        int on = json_get_int(msg, "on", 1);
        *live_on = on ? 1 : 0;
        if (*live_on) *live_until = time(NULL) + 45;
        return;
    }
    char api[160] = {0};
    if (strstr(msg, "\"cmd\":\"ptz\"")) {
        int m = json_get_int(msg, "motor", 0);
        int d = json_get_int(msg, "dir", 1);
        snprintf(api, sizeof(api), "/api/ptz?motor=%d&dir=%d", m ? 1 : 0, (d >= 1) ? 1 : -1);
    } else if (strstr(msg, "\"cmd\":\"center\"")) {
        snprintf(api, sizeof(api), "/api/ptz?center=1");
    } else if (strstr(msg, "\"cmd\":\"siren\"")) {
        int on = json_get_int(msg, "on", 0);
        snprintf(api, sizeof(api), "/api/siren?on=%d", on ? 1 : 0);
    } else if (strstr(msg, "\"cmd\":\"privacy\"")) {
        int on = json_get_int(msg, "on", 0);
        snprintf(api, sizeof(api), "/api/set?privacy_mode=%d", on ? 1 : 0);
    } else if (strstr(msg, "\"cmd\":\"night\"")) {
        int mode = json_get_int(msg, "mode", 2);
        if (mode < 0 || mode > 2) mode = 2;
        snprintf(api, sizeof(api), "/api/set?night_mode=%d", mode);
    } else if (strstr(msg, "\"cmd\":\"status\"")) {
        snprintf(api, sizeof(api), "/api/status");
    }
    if (api[0]) {
        char body[512];
        local_http_get(api, body, sizeof(body));
        if (strstr(api, "/api/status") == NULL) {
            usleep(350000);
            local_http_get("/api/status", body, sizeof(body));
        }
        if (body[0] == '{') {
            ws_send_frame(ssl, drbg, 0x1, (const uint8_t *)body, strlen(body));
        }
    }
}

static void touch_mjpeg_req(void) {
    FILE *f = fopen("/tmp/openfw_mjpeg_req", "w");
    if (f) { fprintf(f, "1\n"); fclose(f); }
}

static int run_tunnel_session(const tunnel_cfg_t *cfg) {
    char host[192], port[16], path[192];
    if (parse_ws_url(cfg->url, host, sizeof(host), port, sizeof(port), path, sizeof(path)) != 0) {
        write_state("ERR BAD_URL");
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

    int rc = mbedtls_ctr_drbg_seed(&ctr_drbg, mbedtls_entropy_func, &entropy, (const unsigned char *)"openfw_tun", 10);
    if (rc == 0) rc = mbedtls_net_connect(&server_fd, host, port, MBEDTLS_NET_PROTO_TCP);
    if (rc != 0) {
        write_state("ERR DNS/TCP");
        goto cleanup;
    }
    if (mbedtls_ssl_config_defaults(&conf, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT) != 0) {
        write_state("ERR TLS_CFG");
        goto cleanup;
    }
    mbedtls_ssl_conf_authmode(&conf, MBEDTLS_SSL_VERIFY_NONE);
    mbedtls_ssl_conf_rng(&conf, mbedtls_ctr_drbg_random, &ctr_drbg);
    if (mbedtls_ssl_setup(&ssl, &conf) != 0 || mbedtls_ssl_set_hostname(&ssl, host) != 0) {
        write_state("ERR TLS_SETUP");
        goto cleanup;
    }
    mbedtls_ssl_set_bio(&ssl, &server_fd, mbedtls_net_send, mbedtls_net_recv, NULL);
    int hs;
    while ((hs = mbedtls_ssl_handshake(&ssl)) != 0) {
        if (hs != MBEDTLS_ERR_SSL_WANT_READ && hs != MBEDTLS_ERR_SSL_WANT_WRITE) break;
    }
    if (hs != 0) {
        write_state("ERR TLS");
        goto cleanup;
    }

    uint8_t rnd[16];
    mbedtls_ctr_drbg_random(&ctr_drbg, rnd, sizeof(rnd));
    unsigned char ws_key[64];
    size_t ws_klen = 0;
    mbedtls_base64_encode(ws_key, sizeof(ws_key), &ws_klen, rnd, sizeof(rnd));

    char req[1024];
    int rlen = snprintf(req, sizeof(req),
                        "GET %s HTTP/1.1\r\n"
                        "Host: %s\r\n"
                        "Upgrade: websocket\r\n"
                        "Connection: Upgrade\r\n"
                        "Sec-WebSocket-Key: %s\r\n"
                        "Sec-WebSocket-Version: 13\r\n"
                        "Authorization: Bearer %s\r\n\r\n",
                        path, host, ws_key, cfg->token);
    if (rlen <= 0 || (size_t)rlen >= sizeof(req) || ssl_write_all(&ssl, (const uint8_t *)req, (size_t)rlen) != 0) {
        write_state("ERR WS_SEND");
        goto cleanup;
    }

    char hresp[1024] = {0};
    int htot = 0;
    while (htot < (int)sizeof(hresp) - 1) {
        int r = mbedtls_ssl_read(&ssl, (unsigned char *)hresp + htot, sizeof(hresp) - 1 - (size_t)htot);
        if (r > 0) {
            htot += r;
            hresp[htot] = '\0';
            if (strstr(hresp, "\r\n\r\n")) break;
        } else if (r != MBEDTLS_ERR_SSL_WANT_READ && r != MBEDTLS_ERR_SSL_WANT_WRITE) {
            break;
        }
    }
    if (!strstr(hresp, "101 ")) {
        int code = 0;
        sscanf(hresp, "HTTP/%*s %d", &code);
        char st[48];
        snprintf(st, sizeof(st), "ERR WS HTTP %d", code);
        write_state(st);
        goto cleanup;
    }

    write_state("CONNECTED");
    mbedtls_net_set_nonblock(&server_fd);

    int live_on = 0;
    time_t live_until = 0;
    time_t last_ping = time(NULL);
    time_t last_mjpeg_touch = 0;
    time_t last_alert_ts = 0;
    time_t last_alert_chk = 0;
    long last_mtime_nsec = -1;
    time_t last_mtime_sec = -1;
    uint64_t last_frame_ms = 0;

    uint8_t rx[4096];
    size_t rx_len = 0;

    while (g_running) {
        tunnel_cfg_t cur;
        load_cfg(&cur);
        if (!cur.enable || strcmp(cur.url, cfg->url) != 0 || strcmp(cur.token, cfg->token) != 0) break;

        time_t now = time(NULL);
        if (live_on && now > live_until) live_on = 0;
        if (live_on && (now - last_mjpeg_touch) >= 1) {
            touch_mjpeg_req();
            last_mjpeg_touch = now;
        }

        if (live_on) {
            struct timespec ts_now;
            clock_gettime(CLOCK_MONOTONIC, &ts_now);
            uint64_t now_ms = (uint64_t)ts_now.tv_sec * 1000ULL + (uint64_t)(ts_now.tv_nsec / 1000000L);
            struct stat st;
            if ((now_ms - last_frame_ms) >= 200 && stat("/dev/shm/live.jpg", &st) == 0 && st.st_size > 1024 && st.st_size <= 384 * 1024) {
                if (st.st_mtime != last_mtime_sec || st.st_mtim.tv_nsec != last_mtime_nsec) {
                    FILE *jf = fopen("/dev/shm/live.jpg", "rb");
                    if (jf) {
                        uint8_t *jbuf = (uint8_t *)malloc((size_t)st.st_size);
                        if (jbuf) {
                            size_t nr = fread(jbuf, 1, (size_t)st.st_size, jf);
                            if (nr > 1024) {
                                if (ws_send_frame(&ssl, &ctr_drbg, 0x2, jbuf, nr) != 0) {
                                    free(jbuf);
                                    fclose(jf);
                                    break;
                                }
                                last_mtime_sec = st.st_mtime;
                                last_mtime_nsec = st.st_mtim.tv_nsec;
                                last_frame_ms = now_ms;
                            }
                            free(jbuf);
                        }
                        fclose(jf);
                    }
                }
            }
        }

        if ((now - last_alert_chk) >= 1) {
            last_alert_chk = now;
            if ((now - last_alert_ts) >= 30 && access("/tmp/openfw_privacy", F_OK) != 0) {
                int mot_now = 0;
                unsigned int mc = 0;
                FILE *mf = fopen("/tmp/openfw_motion_state", "r");
                if (mf) {
                    if (fscanf(mf, "motion=%d count=%u", &mot_now, &mc) >= 1 && mot_now == 1) {
                        char alert_msg[128];
                        int al = snprintf(alert_msg, sizeof(alert_msg),
                                          "{\"type\":\"alert\",\"motion\":1,\"count\":%u,\"ts\":%ld}",
                                          mc, (long)now);
                        if (al > 0 && ws_send_frame(&ssl, &ctr_drbg, 0x1, (const uint8_t *)alert_msg, (size_t)al) == 0) {
                            last_alert_ts = now;
                        }
                    }
                    fclose(mf);
                }
            }
        }

        if ((now - last_ping) >= 20) {
            if (ws_send_frame(&ssl, &ctr_drbg, 0x9, NULL, 0) != 0) break;
            last_ping = now;
        }

        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(server_fd.fd, &rfds);
        struct timeval tv;
        tv.tv_sec = 0;
        tv.tv_usec = live_on ? 50000 : 250000;
        int sel = select(server_fd.fd + 1, &rfds, NULL, NULL, &tv);
        if (sel > 0 || mbedtls_ssl_get_bytes_avail(&ssl) > 0) {
            int r = mbedtls_ssl_read(&ssl, rx + rx_len, sizeof(rx) - rx_len);
            if (r > 0) {
                rx_len += (size_t)r;
                while (rx_len >= 2) {
                    uint8_t op = rx[0] & 0x0F;
                    uint64_t plen = rx[1] & 0x7F;
                    size_t hdr_sz = 2;
                    if (plen == 126) {
                        if (rx_len < 4) break;
                        plen = ((uint64_t)rx[2] << 8) | rx[3];
                        hdr_sz = 4;
                    } else if (plen == 127) {
                        if (rx_len < 10) break;
                        plen = ((uint64_t)rx[6] << 24) | ((uint64_t)rx[7] << 16) | ((uint64_t)rx[8] << 8) | rx[9];
                        hdr_sz = 10;
                    }
                    if (rx[1] & 0x80) hdr_sz += 4;
                    if (plen > sizeof(rx) - hdr_sz) { rx_len = 0; break; }
                    if (rx_len < hdr_sz + plen) break;

                    uint8_t *payload = rx + hdr_sz;
                    if (op == 0x8) {
                        goto cleanup;
                    } else if (op == 0x9) {
                        ws_send_frame(&ssl, &ctr_drbg, 0xA, payload, (size_t)plen);
                    } else if (op == 0x1 && plen < sizeof(rx) - hdr_sz) {
                        char msg[1024];
                        size_t ml = (plen < sizeof(msg) - 1) ? (size_t)plen : (sizeof(msg) - 1);
                        memcpy(msg, payload, ml);
                        msg[ml] = '\0';
                        handle_ws_text(&ssl, &ctr_drbg, msg, &live_on, &live_until);
                    }
                    size_t frame_sz = hdr_sz + (size_t)plen;
                    memmove(rx, rx + frame_sz, rx_len - frame_sz);
                    rx_len -= frame_sz;
                }
            } else if (r != MBEDTLS_ERR_SSL_WANT_READ && r != MBEDTLS_ERR_SSL_WANT_WRITE) {
                break;
            }
        }
    }

cleanup:
    mbedtls_ssl_close_notify(&ssl);
    mbedtls_net_free(&server_fd);
    mbedtls_ssl_free(&ssl);
    mbedtls_ssl_config_free(&conf);
    mbedtls_ctr_drbg_free(&ctr_drbg);
    mbedtls_entropy_free(&entropy);
    return 0;
}

int main(void) {
    signal(SIGINT, sig_handler);
    signal(SIGTERM, sig_handler);
    signal(SIGPIPE, SIG_IGN);

    int backoff = 3;
    while (g_running) {
        tunnel_cfg_t cfg;
        load_cfg(&cfg);
        if (!cfg.enable || !cfg.url[0] || !cfg.token[0]) {
            write_state("OFF");
            backoff = 3;
            sleep(3);
            continue;
        }
        write_state("CONNECTING");
        run_tunnel_session(&cfg);
        sleep((unsigned int)backoff);
        if (backoff < 30) backoff = (backoff == 3) ? 10 : 30;
    }
    return 0;
}
