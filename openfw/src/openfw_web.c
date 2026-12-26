#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <unistd.h>
#include <pthread.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/time.h>
#include <netinet/in.h>
#include <arpa/inet.h>

static int g_port = 80;
static volatile int g_running = 1;
static pthread_mutex_t g_cfg_lock = PTHREAD_MUTEX_INITIALIZER;

static void sig_handler(int s) { (void)s; g_running = 0; }

static const char INDEX_HTML[] =
"<!DOCTYPE html><html><head><meta charset='utf-8'>"
"<meta name='viewport' content='width=device-width,initial-scale=1'>"
"<title>OpenFW MC200</title>"
"<style>"
"body{font-family:system-ui,sans-serif;background:#111827;color:#f3f4f6;margin:0;padding:16px;}"
".wrap{max-width:940px;margin:0 auto;display:grid;gap:14px;}"
".card{background:#1f2937;border-radius:10px;padding:16px;box-shadow:0 2px 8px rgba(0,0,0,.3);}"
"h1{margin:0 0 6px;font-size:20px;} .muted{color:#9ca3af;font-size:13px;}"
".view{overflow:hidden;border-radius:8px;background:#000;position:relative;touch-action:none;cursor:grab;}"
".view.drag{cursor:grabbing;}"
"img{width:100%;max-height:420px;object-fit:contain;background:#000;display:block;transform-origin:center center;user-select:none;-webkit-user-drag:none;}"
".row{display:flex;flex-wrap:wrap;gap:10px;align-items:center;margin-top:10px;}"
".split{display:grid;grid-template-columns:240px 1fr;gap:14px;}"
"@media(max-width:720px){.split{grid-template-columns:1fr;}}"
"button{background:#2563eb;color:#fff;border:0;border-radius:6px;padding:8px 13px;cursor:pointer;font-weight:600;}"
"button:hover{background:#1d4ed8;} button.sec{background:#374151;} button.sec:hover{background:#4b5563;}"
"button.ok{background:#16a34a;} button.ok:hover{background:#15803d;}"
"button.warn{background:#dc2626;} button.warn:hover{background:#b91c1c;}"
".ptz{display:grid;grid-template-columns:repeat(3,64px);gap:6px;justify-content:center;}"
".grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(160px,1fr));gap:10px;margin-top:10px;}"
"label{display:flex;flex-direction:column;font-size:13px;color:#d1d5db;gap:4px;}"
"input[type=text],input[type=number],input[type=password],select{background:#111827;color:#fff;border:1px solid #374151;border-radius:6px;padding:6px 8px;}"
"</style></head><body><div class='wrap'>"
"<div class='card'><h1>Mercusys MC200 — OpenFW</h1>"
"<div class='muted' id='st'>Ladowanie statusu...</div></div>"
"<div class='card'><div class='view' id='view'><img id='cam' src='/snap.jpg' alt='Podglad'></div>"
"<div class='row'><button onclick='snap()'>Odswiez</button>"
"<button class='sec' id='autoBtn' onclick='toggleAuto()'>Podglad: ON</button>"
"<button class='sec' onclick='setNight(2)'>Tryb: Auto</button>"
"<button class='sec' onclick='setNight(0)'>Dzien</button>"
"<button class='sec' onclick='setNight(1)'>Noc B&W</button>"
"<button class='sec' id='sirenBtn' onclick='toggleSiren()'>Syrena: OFF</button></div>"
"<div class='row'><span class='muted' id='zoomLbl'>Zoom: 1.0x</span>"
"<input id='zoomRng' type='range' min='1' max='9' step='0.5' value='1' oninput='setZoom(this.value)' style='flex:1;min-width:140px;max-width:280px;'>"
"<button class='sec' onclick='resetZoom()'>Reset 1x</button></div></div>"
"<div class='split'>"
"<div class='card'><b>PTZ</b><div class='row' style='justify-content:center;'><div class='ptz'>"
"<div></div><button onclick='ptz(1,1)'>Gora</button><div></div>"
"<button onclick='ptz(0,1)'>Lewo</button><button class='ok' onclick='ptzCenter()'>Center</button><button onclick='ptz(0,-1)'>Prawo</button>"
"<div></div><button onclick='ptz(1,-1)'>Dol</button><div></div>"
"</div></div></div>"
"<div class='card'><b>Ustawienia kamery</b>"
"<div class='grid'>"
"<label>Jasnosc (0-255)<input id='brightness' type='number' min='0' max='255'></label>"
"<label>Kontrast (0-255)<input id='contrast' type='number' min='0' max='255'></label>"
"<label>Nasycenie (0-255)<input id='saturation' type='number' min='0' max='255'></label>"
"<label>Ostrosc (0-255)<input id='sharpness' type='number' min='0' max='255'></label>"
"<label>Odbicie H (0/1)<input id='hflip' type='number' min='0' max='1'></label>"
"<label>Obrot V (0/1)<input id='vflip' type='number' min='0' max='1'></label>"
"<label>Dzien / Noc<select id='night_mode'><option value='2'>Auto</option><option value='0'>Dzien</option><option value='1'>Noc</option></select></label>"
"<label>IR LED (GPIO 49)<select id='ir_led_mode'><option value='2'>Auto</option><option value='1'>Wlaczone</option><option value='0'>Wylaczone</option></select></label>"
"<label>Mikrofon (RTSP)<select id='mic_enable'><option value='1'>Wlaczony</option><option value='0'>Wylaczony</option></select></label>"
"<label>Czulosc mikrofonu (0-100)<input id='mic_vol' type='number' min='0' max='100'></label>"
"<label>Moc glosnika (0-100)<input id='spk_vol' type='number' min='0' max='100'></label>"
"<label>Dzwiek syreny<select id='siren_type'><option value='0'>Oryginalna (Siren)</option><option value='1'>Red Alert</option><option value='2'>Emergency</option><option value='3'>Alarm ruchu</option><option value='4'>Dwutonowa (880/1320Hz)</option></select></label>"
"</div><div class='row'><button onclick='saveCfg()'>Zapisz i zastosuj</button><span class='muted' id='msg'></span></div></div>"
"</div>"
"<div class='card'><b>SD i Cloudflare R2</b>"
"<div class='grid'>"
"<label>Zapis SD (0/1)<input id='sd_rec_enable' type='number' min='0' max='1'></label>"
"<label>Segment SD (sek)<input id='sd_seg_sec' type='number' min='10' max='600'></label>"
"<label>R2 wlaczony (0/1)<input id='r2_enable' type='number' min='0' max='1'></label>"
"<label>R2 Endpoint<input id='r2_endpoint' type='text' placeholder='https://xxx.r2.cloudflarestorage.com'></label>"
"<label>R2 Bucket<input id='r2_bucket' type='text'></label>"
"<label>R2 Access Key<input id='r2_access_key' type='text'></label>"
"<label>R2 Secret Key<input id='r2_secret_key' type='password'></label>"
"<label>R2 Snapshot (sek)<input id='r2_snap_interval_sec' type='number' min='10' max='3600'></label>"
"</div><div class='row'><button onclick='saveCfg()'>Zapisz i zastosuj</button></div></div>"
"</div><script>"
"let auto=true,sirenOn=false,zm=1,px=0,py=0,drag=false,sx=0,sy=0;"
"const camEl=document.getElementById('cam'),viewEl=document.getElementById('view');"
"function applyZoom(){if(zm<=1){zm=1;px=0;py=0;}const mx=(viewEl.clientWidth*(zm-1))/2,my=(viewEl.clientHeight*(zm-1))/2;"
"px=Math.max(-mx,Math.min(mx,px));py=Math.max(-my,Math.min(my,py));"
"camEl.style.transform='translate('+px+'px,'+py+'px) scale('+zm+')';"
"document.getElementById('zoomLbl').innerText='Zoom: '+zm.toFixed(1)+'x';"
"document.getElementById('zoomRng').value=String(zm);}"
"function setZoom(v){zm=Math.max(1,Math.min(9,parseFloat(v)||1));applyZoom();}"
"function resetZoom(){zm=1;px=0;py=0;applyZoom();}"
"viewEl.addEventListener('wheel',e=>{e.preventDefault();setZoom(zm+(e.deltaY<0?0.5:-0.5));},{passive:false});"
"viewEl.addEventListener('pointerdown',e=>{if(zm<=1)return;drag=true;sx=e.clientX-px;sy=e.clientY-py;viewEl.classList.add('drag');viewEl.setPointerCapture(e.pointerId);});"
"viewEl.addEventListener('pointermove',e=>{if(!drag)return;px=e.clientX-sx;py=e.clientY-sy;applyZoom();});"
"viewEl.addEventListener('pointerup',()=>{drag=false;viewEl.classList.remove('drag');});"
"viewEl.addEventListener('pointercancel',()=>{drag=false;viewEl.classList.remove('drag');});"
"const KEYS=['brightness','contrast','saturation','sharpness','hflip','vflip','night_mode','ir_led_mode','mic_enable','mic_vol','spk_vol','siren_type','sd_rec_enable','sd_seg_sec','r2_enable','r2_endpoint','r2_bucket','r2_access_key','r2_secret_key','r2_snap_interval_sec'];"
"function snap(){document.getElementById('cam').src='/snap.jpg?t='+Date.now();}"
"function toggleAuto(){auto=!auto;document.getElementById('autoBtn').innerText='Podglad: '+(auto?'ON':'OFF');}"
"setInterval(()=>{if(auto)snap();},1200);"
"function ptz(m,d){fetch('/api/ptz?motor='+m+'&dir='+d);}"
"function ptzStop(){fetch('/api/ptz?stop=1');}"
"function ptzCenter(){fetch('/api/ptz?center=1');}"
"function setNight(m){document.getElementById('night_mode').value=String(m);saveCfg();setTimeout(loadSt,400);}"
"function updateSirenBtn(){const b=document.getElementById('sirenBtn');b.innerText='Syrena: '+(sirenOn?'ON':'OFF');b.className=sirenOn?'warn':'sec';}"
"function toggleSiren(){fetch('/api/siren?on='+(sirenOn?0:1)).then(r=>r.json()).then(j=>{sirenOn=!!j.siren;updateSirenBtn();});}"
"function loadSt(){fetch('/api/status').then(r=>r.json()).then(j=>{"
"sirenOn=!!j.siren;updateSirenBtn();"
"document.getElementById('st').innerHTML='Uptime: '+j.uptime+'s | RAM: '+j.mem_free_kb+'/'+j.mem_total_kb+' KB | SD: '+j.sd_free_mb+' MB | Tryb: '+(j.night?'Noc':'Dzien')+' | IR LED: '+(j.ir_led?'ON':'OFF')+' (EV '+j.ev+') | RTSP: <code>rtsp://'+location.hostname+'/ch0</code>';});}"
"function loadCfg(){fetch('/api/config').then(r=>r.json()).then(c=>{KEYS.forEach(k=>{if(c[k]!==undefined&&document.getElementById(k))document.getElementById(k).value=c[k];});});}"
"function saveCfg(){const p=new URLSearchParams();KEYS.forEach(k=>{const el=document.getElementById(k);if(el)p.set(k,el.value);});"
"fetch('/api/set?'+p.toString()).then(r=>r.json()).then(j=>{document.getElementById('msg').innerText=j.ok?'Zapisano!':'Blad';});}"
"loadSt();loadCfg();setInterval(loadSt,5000);"
"</script></body></html>";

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
    struct stat st_before;
    time_t old_mt = 0;
    if (stat("/tmp/snap.jpg", &st_before) == 0) old_mt = st_before.st_mtime;
    signal_rtsp(SIGUSR1);
    for (int i = 0; i < 12; ++i) {
        usleep(40000);
        struct stat st_now;
        if (stat("/tmp/snap.jpg", &st_now) == 0 && (st_now.st_mtime > old_mt || old_mt == 0)) break;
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
            if (strcmp(k, "r2_secret_key") == 0 && vl > 0) v = "********";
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
    char keys[32][64], vals[32][192];
    int count = 0;

    pthread_mutex_lock(&g_cfg_lock);
    FILE *f = fopen("/tmp/sd/openfw.conf", "r");
    if (f) {
        char line[256];
        while (fgets(line, sizeof(line), f) && count < 32) {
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
        if (strcmp(kdec, "r2_secret_key") == 0 && strcmp(vdec, "********") == 0) continue;
        int found = 0;
        for (int i = 0; i < count; ++i) {
            if (strcmp(keys[i], kdec) == 0) {
                snprintf(vals[i], sizeof(vals[i]), "%s", vdec);
                found = 1;
                break;
            }
        }
        if (!found && count < 32) {
            snprintf(keys[count], sizeof(keys[count]), "%s", kdec);
            snprintf(vals[count], sizeof(vals[count]), "%s", vdec);
            count++;
        }
    }

    f = fopen("/tmp/sd/openfw.conf", "w");
    if (f) {
        fprintf(f, "# OpenFW MC200 Configuration\n");
        for (int i = 0; i < count; ++i) fprintf(f, "%s=%s\n", keys[i], vals[i]);
        fclose(f);
    }
    pthread_mutex_unlock(&g_cfg_lock);
    signal_rtsp(SIGUSR2);
    send_resp(fd, "200 OK", "application/json", "{\"ok\":true}", 11);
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
    } else if (strcmp(path, "/api/config") == 0) {
        handle_get_config(cfd);
    } else if (strcmp(path, "/api/set") == 0) {
        handle_set_config(cfd, qs);
    } else if (strcmp(path, "/api/ptz") == 0) {
        int stop = get_param_int(qs, "stop", 0);
        int center = get_param_int(qs, "center", 0);
        char cmd[128];
        if (stop) {
            snprintf(cmd, sizeof(cmd), "/tmp/sd/openfw_ptz estop >/dev/null 2>&1");
        } else if (center) {
            snprintf(cmd, sizeof(cmd), "/tmp/sd/openfw_ptz center >/dev/null 2>&1");
        } else {
            int m = get_param_int(qs, "motor", 0);
            int d = (get_param_int(qs, "dir", 1) >= 1) ? 1 : -1;
            if (m < 0 || m > 1) m = 0;
            int spd = 440;
            snprintf(cmd, sizeof(cmd), "/tmp/sd/openfw_ptz step %d %d 400 %d >/dev/null 2>&1", m, d, spd);
        }
        send_resp(cfd, "200 OK", "application/json", "{\"ok\":true}", 11);
        close(cfd);
        int rc = system(cmd);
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
        char cmd[96];
        snprintf(cmd, sizeof(cmd), "/tmp/sd/openfw_ircut %d >/dev/null 2>&1", mode);
        system(cmd);
        char out[64];
        int ol = snprintf(out, sizeof(out), "{\"ok\":true,\"mode\":%d}", mode);
        send_resp(cfd, "200 OK", "application/json", out, (size_t)ol);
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
        char out[240];
        int ol = snprintf(out, sizeof(out),
                          "{\"uptime\":%ld,\"mem_total_kb\":%ld,\"mem_free_kb\":%ld,\"sd_free_mb\":%llu,\"night\":%d,\"ir_led\":%d,\"ev\":%u,\"siren\":%d}",
                          up, total, mfree, sd_mb, eff_night, eff_ir, ev_val, siren_on);
        send_resp(cfd, "200 OK", "application/json", out, (size_t)ol);
    } else {
        send_resp(cfd, "404 Not Found", "text/plain", "not found", 9);
    }
    close(cfd);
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
