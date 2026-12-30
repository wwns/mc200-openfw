#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <csignal>
#include <cstdint>
#include <cmath>
#include <deque>
#include <vector>
#include <pthread.h>
#include <unistd.h>
#include <fcntl.h>
#include <dirent.h>
#include <sys/ioctl.h>
#include <sys/time.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include "mp4_mux.h"

extern "C" {
#include <imp/imp_common.h>
#include <imp/imp_system.h>
#include <imp/imp_isp.h>
#include <imp/imp_framesource.h>
#include <imp/imp_encoder.h>
#include <imp/imp_osd.h>
#include <imp/imp_audio.h>
#include <imp/imp_ivs.h>
#include <imp/imp_ivs_move.h>
}

#include <liveMedia.hh>
#include <BasicUsageEnvironment.hh>
#include <GroupsockHelper.hh>
#include <H264VideoRTPSink.hh>
#include <H264VideoStreamDiscreteFramer.hh>
#include <SimpleRTPSink.hh>
#include <OnDemandServerMediaSubsession.hh>

struct NaluPacket {
    std::vector<uint8_t> data;
    struct timeval pts;
};

static volatile bool g_running = true;
static volatile bool g_snap_req = false;
static volatile bool g_reload_req = false;
static char g_watch_loop = 0;
static IMPSensorInfo g_sinfo;
static int g_fps = 25;
static int g_bitrate = 3072;
static int g_applied_fps = 25;
static int g_applied_bitrate = 3072;
static int g_width = 1920;
static int g_height = 1080;
static int g_port = 554;

// Dynamic runtime config from /tmp/sd/openfw.conf
static int g_brightness = 128;
static int g_contrast = 128;
static int g_saturation = 128;
static int g_sharpness = 128;
static int g_hflip = 0;
static int g_vflip = 0;
static int g_antiflicker = 50;
static int g_night_mode = 2;    // 0=Day, 1=Night, 2=Auto
static int g_ir_led_mode = 2;   // 0=Off, 1=On, 2=Auto
static uint32_t g_night_ev_on = 200000;
static uint32_t g_night_ev_off = 60000;
static int g_effective_night = 0;
static int g_effective_ir_led = 0;
static int g_mic_enable = 1;
static int g_mic_vol = 75;
static int g_spk_vol = 85;
static int g_siren_type = 0; // 0=Siren.g711, 1=Red_Alert.g711, 2=Emergency.g711, 3=motion_deteck_alarm.g711, 4=DualTone
static int g_motion_enable = 0;
static int g_motion_sense = 2;
static int g_motion_siren = 0;
static int g_target_track = 0;
static int g_privacy_mode = 0;
static int g_patrol_enable = 0;
static int g_mz_cnt = 1;
static int g_mz[3][6] = {{0,0,100,100,178,14},{10,10,50,50,178,14},{50,50,90,90,178,14}};
static int g_block_enable = 0;
static int g_bz[4] = {10, 10, 40, 40};
static int g_patrol_cnt = 0;
static int g_patrol_pts[4][2] = {{90, 35}, {150, 35}, {210, 35}, {270, 35}};
static IMPRgnHandle g_osd_rgn0 = INVHANDLE;
static IMPRgnHandle g_osd_rgn1 = INVHANDLE;
static int g_sd_rec_enable = 1;
static int g_sd_rec_mode = -1; // -1 = derive from sd_rec_enable; 0=OFF, 1=Continuous, 2=Motion-only
static int g_sd_post_motion_sec = 20;
static int g_sd_sched_enable = 0;
static char g_sd_sched_start[8] = "00:00";
static char g_sd_sched_end[8] = "23:59";
static char g_sd_sched_days[8] = "1111111";
static int g_tz_offset_min = 60;
static volatile time_t g_last_motion_ts = 0;
static int g_sd_seg_sec = 60;
static int g_sd_keep_free_mb = 500;

static void load_config(const char* path) {
    FILE* f = fopen(path, "r");
    if (!f) return;
    char line[256];
    while (fgets(line, sizeof(line), f)) {
        if (line[0] == '#' || line[0] == '\n' || line[0] == '\r') continue;
        char* eq = strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        char* k = line;
        char* v = eq + 1;
        size_t vl = strlen(v);
        while (vl > 0 && (v[vl - 1] == '\n' || v[vl - 1] == '\r')) v[--vl] = '\0';
        if (strcmp(k, "fps") == 0) g_fps = atoi(v);
        else if (strcmp(k, "bitrate") == 0) g_bitrate = atoi(v);
        else if (strcmp(k, "width") == 0) g_width = atoi(v);
        else if (strcmp(k, "height") == 0) g_height = atoi(v);
        else if (strcmp(k, "brightness") == 0) g_brightness = atoi(v);
        else if (strcmp(k, "contrast") == 0) g_contrast = atoi(v);
        else if (strcmp(k, "saturation") == 0) g_saturation = atoi(v);
        else if (strcmp(k, "sharpness") == 0) g_sharpness = atoi(v);
        else if (strcmp(k, "hflip") == 0) g_hflip = atoi(v);
        else if (strcmp(k, "vflip") == 0) g_vflip = atoi(v);
        else if (strcmp(k, "antiflicker") == 0) g_antiflicker = atoi(v);
        else if (strcmp(k, "night_mode") == 0) g_night_mode = atoi(v);
        else if (strcmp(k, "ir_led_mode") == 0) g_ir_led_mode = atoi(v);
        else if (strcmp(k, "night_ev_on") == 0) g_night_ev_on = (uint32_t)strtoul(v, nullptr, 10);
        else if (strcmp(k, "night_ev_off") == 0) g_night_ev_off = (uint32_t)strtoul(v, nullptr, 10);
        else if (strcmp(k, "mic_enable") == 0) g_mic_enable = atoi(v) ? 1 : 0;
        else if (strcmp(k, "mic_vol") == 0) g_mic_vol = atoi(v);
        else if (strcmp(k, "spk_vol") == 0) g_spk_vol = atoi(v);
        else if (strcmp(k, "siren_type") == 0) g_siren_type = atoi(v);
        else if (strcmp(k, "motion_enable") == 0) g_motion_enable = atoi(v) ? 1 : 0;
        else if (strcmp(k, "motion_sense") == 0) g_motion_sense = atoi(v);
        else if (strcmp(k, "motion_siren") == 0) g_motion_siren = atoi(v) ? 1 : 0;
        else if (strcmp(k, "target_track") == 0) g_target_track = atoi(v) ? 1 : 0;
        else if (strcmp(k, "privacy_mode") == 0) g_privacy_mode = atoi(v) ? 1 : 0;
        else if (strcmp(k, "patrol_enable") == 0) g_patrol_enable = atoi(v) ? 1 : 0;
        else if (strcmp(k, "patrol_cnt") == 0) g_patrol_cnt = atoi(v);
        else if (strncmp(k, "patrol_p", 8) == 0 && k[8] >= '1' && k[8] <= '4' && k[9] == '\0') {
            int pi = k[8] - '1';
            double pp = 178.0, pt = 35.0;
            if (sscanf(v, "%lf,%lf", &pp, &pt) >= 1) {
                g_patrol_pts[pi][0] = (int)(pp + 0.5);
                g_patrol_pts[pi][1] = (int)(pt + 0.5);
            }
        }
        else if (strcmp(k, "block_enable") == 0) g_block_enable = atoi(v) ? 1 : 0;
        else if (strcmp(k, "block_zone") == 0) {
            int x1 = 10, y1 = 10, x2 = 40, y2 = 40;
            if (sscanf(v, "%d,%d,%d,%d", &x1, &y1, &x2, &y2) == 4) {
                g_bz[0] = x1; g_bz[1] = y1; g_bz[2] = x2; g_bz[3] = y2;
            }
        }
        else if (strcmp(k, "motion_zone_cnt") == 0) g_mz_cnt = atoi(v);
        else if (strcmp(k, "motion_zone") == 0) {
            int x1 = 0, y1 = 0, x2 = 100, y2 = 100; double zp = 178.0, zt = 14.0;
            int n = sscanf(v, "%d,%d,%d,%d,%lf,%lf", &x1, &y1, &x2, &y2, &zp, &zt);
            if (n >= 4) { g_mz[0][0]=x1; g_mz[0][1]=y1; g_mz[0][2]=x2; g_mz[0][3]=y2; g_mz[0][4]=(int)(zp+0.5); g_mz[0][5]=(int)(zt+0.5); }
        } else if (strcmp(k, "motion_zone2") == 0) {
            int x1 = 10, y1 = 10, x2 = 50, y2 = 50; double zp = 178.0, zt = 14.0;
            int n = sscanf(v, "%d,%d,%d,%d,%lf,%lf", &x1, &y1, &x2, &y2, &zp, &zt);
            if (n >= 4) { g_mz[1][0]=x1; g_mz[1][1]=y1; g_mz[1][2]=x2; g_mz[1][3]=y2; g_mz[1][4]=(int)(zp+0.5); g_mz[1][5]=(int)(zt+0.5); }
        } else if (strcmp(k, "motion_zone3") == 0) {
            int x1 = 50, y1 = 50, x2 = 90, y2 = 90; double zp = 178.0, zt = 14.0;
            int n = sscanf(v, "%d,%d,%d,%d,%lf,%lf", &x1, &y1, &x2, &y2, &zp, &zt);
            if (n >= 4) { g_mz[2][0]=x1; g_mz[2][1]=y1; g_mz[2][2]=x2; g_mz[2][3]=y2; g_mz[2][4]=(int)(zp+0.5); g_mz[2][5]=(int)(zt+0.5); }
        }
        else if (strcmp(k, "sd_rec_enable") == 0) g_sd_rec_enable = atoi(v);
        else if (strcmp(k, "sd_rec_mode") == 0) g_sd_rec_mode = atoi(v);
        else if (strcmp(k, "sd_post_motion_sec") == 0) g_sd_post_motion_sec = atoi(v);
        else if (strcmp(k, "sd_sched_enable") == 0) g_sd_sched_enable = atoi(v) ? 1 : 0;
        else if (strcmp(k, "sd_sched_start") == 0) snprintf(g_sd_sched_start, sizeof(g_sd_sched_start), "%s", v);
        else if (strcmp(k, "sd_sched_end") == 0) snprintf(g_sd_sched_end, sizeof(g_sd_sched_end), "%s", v);
        else if (strcmp(k, "sd_sched_days") == 0) snprintf(g_sd_sched_days, sizeof(g_sd_sched_days), "%s", v);
        else if (strcmp(k, "tz_offset_min") == 0) g_tz_offset_min = atoi(v);
        else if (strcmp(k, "sd_seg_sec") == 0) g_sd_seg_sec = atoi(v);
        else if (strcmp(k, "sd_keep_free_mb") == 0) g_sd_keep_free_mb = atoi(v);
    }
    fclose(f);
    if (g_fps != 15 && g_fps != 25 && g_fps != 30) g_fps = 25;
    if (g_bitrate < 256) g_bitrate = 256;
    if (g_bitrate > 8192) g_bitrate = 8192;
    if (g_mic_vol < 0) g_mic_vol = 0; if (g_mic_vol > 100) g_mic_vol = 100;
    if (g_spk_vol < 0) g_spk_vol = 0; if (g_spk_vol > 100) g_spk_vol = 100;
    if (g_siren_type < 0 || g_siren_type > 4) g_siren_type = 0;
    if (g_motion_sense < 0) g_motion_sense = 0;
    if (g_motion_sense > 4) g_motion_sense = 4;
    if (g_mz_cnt < 1) g_mz_cnt = 1; if (g_mz_cnt > 3) g_mz_cnt = 3;
    for (int z = 0; z < 3; ++z) {
        if (g_mz[z][0] < 0) g_mz[z][0] = 0; if (g_mz[z][0] > 95) g_mz[z][0] = 95;
        if (g_mz[z][1] < 0) g_mz[z][1] = 0; if (g_mz[z][1] > 95) g_mz[z][1] = 95;
        if (g_mz[z][2] <= g_mz[z][0]) g_mz[z][2] = g_mz[z][0] + 5; if (g_mz[z][2] > 100) g_mz[z][2] = 100;
        if (g_mz[z][3] <= g_mz[z][1]) g_mz[z][3] = g_mz[z][1] + 5; if (g_mz[z][3] > 100) g_mz[z][3] = 100;
    }
    if (g_bz[0] < 0) g_bz[0] = 0; if (g_bz[0] > 95) g_bz[0] = 95;
    if (g_bz[1] < 0) g_bz[1] = 0; if (g_bz[1] > 95) g_bz[1] = 95;
    if (g_bz[2] <= g_bz[0]) g_bz[2] = g_bz[0] + 5; if (g_bz[2] > 100) g_bz[2] = 100;
    if (g_bz[3] <= g_bz[1]) g_bz[3] = g_bz[1] + 5; if (g_bz[3] > 100) g_bz[3] = 100;
    if (g_patrol_cnt < 0) g_patrol_cnt = 0;
    if (g_patrol_cnt > 4) g_patrol_cnt = 4;
    for (int pi = 0; pi < 4; ++pi) {
        if (g_patrol_pts[pi][0] < 10) g_patrol_pts[pi][0] = 10;
        if (g_patrol_pts[pi][0] > 330) g_patrol_pts[pi][0] = 330;
        if (g_patrol_pts[pi][1] < 0) g_patrol_pts[pi][1] = 0;
        if (g_patrol_pts[pi][1] > 70) g_patrol_pts[pi][1] = 70;
    }
    if (g_sd_rec_mode < 0 || g_sd_rec_mode > 2) g_sd_rec_mode = g_sd_rec_enable ? 1 : 0;
    if (g_sd_post_motion_sec < 5) g_sd_post_motion_sec = 5;
    if (g_sd_post_motion_sec > 300) g_sd_post_motion_sec = 300;
    if (g_sd_seg_sec < 10) g_sd_seg_sec = 60;
    if (g_sd_keep_free_mb < 100) g_sd_keep_free_mb = 500;
}

static void set_gpio_out(int gpio, int val) {
    char path[64];
    snprintf(path, sizeof(path), "/sys/class/gpio/gpio%d/value", gpio);
    int fd = open(path, O_WRONLY);
    if (fd < 0) {
        int efd = open("/sys/class/gpio/export", O_WRONLY);
        if (efd >= 0) {
            char buf[16];
            int len = snprintf(buf, sizeof(buf), "%d", gpio);
            if (write(efd, buf, (size_t)len) < 0) {}
            close(efd);
        }
        char dpath[64];
        snprintf(dpath, sizeof(dpath), "/sys/class/gpio/gpio%d/direction", gpio);
        int dfd = open(dpath, O_WRONLY);
        if (dfd >= 0) {
            if (write(dfd, "out", 3) < 0) {}
            close(dfd);
        }
        fd = open(path, O_WRONLY);
    }
    if (fd >= 0) {
        if (write(fd, val ? "1" : "0", 1) < 0) {}
        close(fd);
    }
}

static void apply_night_hw(int night, int ir_led, uint32_t ev_val) {
    night = night ? 1 : 0;
    ir_led = (ir_led && !g_privacy_mode) ? 1 : 0;
    IMP_ISP_Tuning_SetISPRunningMode(night ? IMPISP_RUNNING_MODE_NIGHT : IMPISP_RUNNING_MODE_DAY);
    int ic_fd = open("/dev/tmi8150b_ir_cut", O_WRONLY);
    if (ic_fd >= 0) {
        if (write(ic_fd, &night, sizeof(int)) < 0) {}
        close(ic_fd);
    }
    set_gpio_out(49, ir_led);
    g_effective_night = night;
    g_effective_ir_led = ir_led;
    FILE* sf = fopen("/tmp/openfw_night_state", "w");
    if (sf) {
        fprintf(sf, "night=%d ir_led=%d ev=%u mode=%d ir_mode=%d\n",
                g_effective_night, g_effective_ir_led, ev_val, g_night_mode, g_ir_led_mode);
        fclose(sf);
    }
}

static int compute_ir_led(int night) {
    if (g_ir_led_mode == 0) return 0;
    if (g_ir_led_mode == 1) return 1;
    return night ? 1 : 0;
}

static void apply_block_zone() {
    struct { IMPRgnHandle rgn; int grp; int w; int h; } targets[2] = {
        { g_osd_rgn0, 0, g_width, g_height },
        { g_osd_rgn1, 1, 1280, 720 }
    };
    for (int i = 0; i < 2; ++i) {
        if (targets[i].rgn == INVHANDLE) continue;
        int l = ((g_bz[0] * targets[i].w) / 100) & ~1;
        int t = ((g_bz[1] * targets[i].h) / 100) & ~1;
        int w = (((g_bz[2] - g_bz[0]) * targets[i].w) / 100) & ~1;
        int h = (((g_bz[3] - g_bz[1]) * targets[i].h) / 100) & ~1;
        if (w < 8) w = 8;
        if (h < 8) h = 8;
        if (l + w > targets[i].w) w = (targets[i].w - l) & ~1;
        if (t + h > targets[i].h) h = (targets[i].h - t) & ~1;
        IMPOSDRgnAttr rattr;
        memset(&rattr, 0, sizeof(rattr));
        rattr.type = OSD_REG_COVER;
        rattr.fmt = PIX_FMT_BGRA;
        rattr.rect.p0.x = l;
        rattr.rect.p0.y = t;
        rattr.rect.p1.x = l + w - 1;
        rattr.rect.p1.y = t + h - 1;
        rattr.data.coverData.color = 0xff000000;
        IMP_OSD_SetRgnAttr(targets[i].rgn, &rattr);
        IMP_OSD_ShowRgn(targets[i].rgn, targets[i].grp, g_block_enable ? 1 : 0);
    }
}

static void apply_isp_settings() {
    IMP_ISP_Tuning_SetISPRunningMode(g_effective_night ? IMPISP_RUNNING_MODE_NIGHT : IMPISP_RUNNING_MODE_DAY);
    IMP_ISP_Tuning_SetBrightness((unsigned char)g_brightness);
    IMP_ISP_Tuning_SetContrast((unsigned char)g_contrast);
    IMP_ISP_Tuning_SetSaturation((unsigned char)g_saturation);
    IMP_ISP_Tuning_SetSharpness((unsigned char)g_sharpness);
    IMP_ISP_Tuning_SetISPHflip(g_hflip ? IMPISP_TUNING_OPS_MODE_ENABLE : IMPISP_TUNING_OPS_MODE_DISABLE);
    IMP_ISP_Tuning_SetISPVflip(g_vflip ? IMPISP_TUNING_OPS_MODE_ENABLE : IMPISP_TUNING_OPS_MODE_DISABLE);
    IMP_ISP_Tuning_SetAntiFlickerAttr(g_antiflicker == 60 ? IMPISP_ANTIFLICKER_60HZ : IMPISP_ANTIFLICKER_50HZ);
    IMP_ISP_Tuning_SetTemperStrength(g_effective_night ? 192 : 148);
    IMP_ISP_Tuning_SetSinterStrength(g_effective_night ? 180 : 136);
    apply_block_zone();
    if (g_fps != g_applied_fps) {
        int rc_isp = IMP_ISP_Tuning_SetSensorFPS(g_fps, 1);
        IMPEncoderFrmRate efps;
        efps.frmRateNum = g_fps;
        efps.frmRateDen = 1;
        int rc_enc = IMP_Encoder_SetChnFrmRate(0, &efps);
        printf("[openfw_rtsp] Live FPS -> %d (isp_rc=%d, enc_rc=%d)\n", g_fps, rc_isp, rc_enc);
        fflush(stdout);
        g_applied_fps = g_fps;
    }
    if (g_bitrate != g_applied_bitrate) {
        IMPEncoderAttrRcMode rc_mode;
        memset(&rc_mode, 0, sizeof(rc_mode));
        if (IMP_Encoder_GetChnAttrRcMode(0, &rc_mode) == 0) {
            if (rc_mode.rcMode == ENC_RC_MODE_SMART) rc_mode.attrH264Smart.maxBitRate = g_bitrate;
            else if (rc_mode.rcMode == ENC_RC_MODE_VBR) rc_mode.attrH264Vbr.maxBitRate = g_bitrate;
            else rc_mode.attrH264Cbr.outBitRate = g_bitrate;
            int rc_br = IMP_Encoder_SetChnAttrRcMode(0, &rc_mode);
            printf("[openfw_rtsp] Live Bitrate -> %d kbps (rc=%d)\n", g_bitrate, rc_br);
            fflush(stdout);
        }
        g_applied_bitrate = g_bitrate;
    }
}

class H264LiveSource;
class PcmaLiveSource;
static pthread_mutex_t g_q_mutex = PTHREAD_MUTEX_INITIALIZER;
static std::deque<NaluPacket> g_nalu_queue;
static H264LiveSource* g_active_source = nullptr;
static TaskScheduler* g_scheduler = nullptr;
static EventTriggerId g_trigger_id = 0;

static pthread_mutex_t g_aq_mutex = PTHREAD_MUTEX_INITIALIZER;
static std::deque<NaluPacket> g_audio_queue;
static PcmaLiveSource* g_active_audio_source = nullptr;
static EventTriggerId g_audio_trigger_id = 0;
static bool g_audio_ok = false;
static bool g_ivs_ok = false;
static IMPIVSInterface* g_ivs_iface = nullptr;
static volatile bool g_ivs_reload = false;

struct StockMoveParam {
    int sense[IMP_IVS_MOVE_MAX_ROI_CNT];
    int skipFrameCnt;
    IMPFrameInfo frameInfo;
    uint8_t frameInfo_extra[8];
    IMPRect roiRect[IMP_IVS_MOVE_MAX_ROI_CNT];
    int roiRectCnt;
};
static_assert(sizeof(StockMoveParam) == 1112, "StockMoveParam must be 1112 bytes");

static double g_roi_cx[36];
static double g_roi_cy[36];
static int g_ivs_active_rois = 0;

static double proj_coord(double pct, double f, double d_deg) {
    double a = atan((pct - 50.0) / f) + d_deg * 3.14159265358979323846 / 180.0;
    if (a <= -1.35) return -500.0;
    if (a >= 1.35) return 600.0;
    return 50.0 + f * tan(a);
}

static void build_ivs_param_at(StockMoveParam* p, int /*cur_pan*/, int /*cur_tilt*/) {
    memset(p, 0, sizeof(*p));
    p->skipFrameCnt = 1;
    p->frameInfo.width = 640;
    p->frameInfo.height = 360;
    int idx = 0;
    for (int z = 0; z < g_mz_cnt && z < 3; ++z) {
        int p1x = g_mz[z][0];
        int p1y = g_mz[z][1];
        int p2x = g_mz[z][2];
        int p2y = g_mz[z][3];
        if (p1x < 0) p1x = 0; if (p1y < 0) p1y = 0;
        if (p2x > 100) p2x = 100; if (p2y > 100) p2y = 100;
        int x1 = (p1x * 640) / 100;
        int y1 = (p1y * 360) / 100;
        int x2 = (p2x * 640) / 100;
        int y2 = (p2y * 360) / 100;
        if (x2 - x1 < 32) { x2 = x1 + 32; if (x2 >= 640) { x2 = 639; x1 = x2 - 32; } }
        if (y2 - y1 < 24) { y2 = y1 + 24; if (y2 >= 360) { y2 = 359; y1 = y2 - 24; } }
        if (x2 >= 640) x2 = 639;
        if (y2 >= 360) y2 = 359;
        int w = x2 - x1;
        int h = y2 - y1;
        for (int r = 0; r < 3; ++r) {
            for (int c = 0; c < 4; ++c) {
                int rx1 = x1 + (c * w) / 4;
                int ry1 = y1 + (r * h) / 3;
                int rx2 = x1 + ((c + 1) * w) / 4;
                int ry2 = y1 + ((r + 1) * h) / 3;
                if (rx2 >= 640) rx2 = 639;
                if (ry2 >= 360) ry2 = 359;
                double cx_pct = (((rx1 + rx2) * 0.5) / 640.0) * 100.0;
                double cy_pct = (((ry1 + ry2) * 0.5) / 360.0) * 100.0;
                bool in_block = (g_block_enable && cx_pct >= g_bz[0] && cx_pct <= g_bz[2] && cy_pct >= g_bz[1] && cy_pct <= g_bz[3]);
                p->sense[idx] = in_block ? 0 : g_motion_sense;
                p->roiRect[idx].p0.x = rx1;
                p->roiRect[idx].p0.y = ry1;
                p->roiRect[idx].p1.x = rx2;
                p->roiRect[idx].p1.y = ry2;
                g_roi_cx[idx] = ((rx1 + rx2) * 0.5) / 640.0;
                g_roi_cy[idx] = ((ry1 + ry2) * 0.5) / 360.0;
                idx++;
            }
        }
    }
    g_ivs_active_rois = idx;
    if (idx == 0) {
        p->roiRectCnt = 1;
        p->sense[0] = g_motion_sense > 0 ? g_motion_sense : 1;
        p->roiRect[0].p0.x = 0; p->roiRect[0].p0.y = 0;
        p->roiRect[0].p1.x = 48; p->roiRect[0].p1.y = 36;
    } else {
        p->roiRectCnt = idx;
    }
}

static void build_ivs_param(StockMoveParam* p) {
    build_ivs_param_at(p, 178, 14);
}

static uint8_t linear2alaw(int16_t pcm_val) {
    int pcm = pcm_val;
    int mask;
    int seg;
    if (pcm >= 0) {
        mask = 0xD5;
    } else {
        mask = 0x55;
        pcm = -pcm - 1;
        if (pcm < 0) pcm = 32767;
    }
    static const int seg_end[8] = {0xFF, 0x1FF, 0x3FF, 0x7FF, 0xFFF, 0x1FFF, 0x3FFF, 0x7FFF};
    for (seg = 0; seg < 8; seg++) {
        if (pcm <= seg_end[seg]) break;
    }
    if (seg >= 8) return (uint8_t)(0x7F ^ mask);
    uint8_t aval = (uint8_t)(seg << 4);
    if (seg < 2) aval |= (uint8_t)((pcm >> 4) & 0x0F);
    else aval |= (uint8_t)((pcm >> (seg + 3)) & 0x0F);
    return (uint8_t)(aval ^ mask);
}

static int16_t alaw2linear(uint8_t a_val) {
    a_val ^= 0x55;
    int t = (a_val & 0x0F) << 4;
    int seg = (a_val & 0x70) >> 4;
    if (seg == 0) t += 8;
    else if (seg == 1) t += 0x108;
    else { t += 0x108; t <<= (seg - 1); }
    return (a_val & 0x80) ? (int16_t)t : (int16_t)(-t);
}

static void sig_handler(int) {
    g_running = false;
    g_watch_loop = 1;
}

static void sig_snap_handler(int) {
    g_snap_req = true;
}

static void sig_night_handler(int) {
    g_reload_req = true;
}

static void strip_start_code(const uint8_t* buf, uint32_t len, const uint8_t*& out, uint32_t& out_len) {
    if (len >= 4 && buf[0] == 0 && buf[1] == 0 && buf[2] == 0 && buf[3] == 1) {
        out = buf + 4;
        out_len = len - 4;
    } else if (len >= 3 && buf[0] == 0 && buf[1] == 0 && buf[2] == 1) {
        out = buf + 3;
        out_len = len - 3;
    } else {
        out = buf;
        out_len = len;
    }
}

class H264LiveSource : public FramedSource {
public:
    static H264LiveSource* createNew(UsageEnvironment& env) {
        return new H264LiveSource(env);
    }

    static void deliverFrame0(void* clientData) {
        pthread_mutex_lock(&g_q_mutex);
        H264LiveSource* src = (clientData == g_active_source) ? g_active_source : nullptr;
        pthread_mutex_unlock(&g_q_mutex);
        if (src) src->deliverFrame();
    }

protected:
    H264LiveSource(UsageEnvironment& env) : FramedSource(env) {
        pthread_mutex_lock(&g_q_mutex);
        g_nalu_queue.clear();
        g_active_source = this;
        pthread_mutex_unlock(&g_q_mutex);
        IMP_Encoder_RequestIDR(0);
    }

    ~H264LiveSource() override {
        pthread_mutex_lock(&g_q_mutex);
        if (g_active_source == this) g_active_source = nullptr;
        g_nalu_queue.clear();
        pthread_mutex_unlock(&g_q_mutex);
    }

    void doGetNextFrame() override {
        deliverFrame();
    }

private:
    void deliverFrame() {
        if (!isCurrentlyAwaitingData()) return;

        NaluPacket pkt;
        bool has_pkt = false;
        pthread_mutex_lock(&g_q_mutex);
        if (!g_nalu_queue.empty()) {
            pkt = std::move(g_nalu_queue.front());
            g_nalu_queue.pop_front();
            has_pkt = true;
        }
        pthread_mutex_unlock(&g_q_mutex);

        if (!has_pkt) return;

        if (pkt.data.size() > fMaxSize) {
            fFrameSize = fMaxSize;
            fNumTruncatedBytes = pkt.data.size() - fMaxSize;
        } else {
            fFrameSize = pkt.data.size();
            fNumTruncatedBytes = 0;
        }
        memcpy(fTo, pkt.data.data(), fFrameSize);
        fPresentationTime = pkt.pts;
        fDurationInMicroseconds = 0;
        FramedSource::afterGetting(this);
    }
};

class H264LiveSubsession : public OnDemandServerMediaSubsession {
public:
    static H264LiveSubsession* createNew(UsageEnvironment& env, Boolean reuseFirstSource) {
        return new H264LiveSubsession(env, reuseFirstSource);
    }

protected:
    H264LiveSubsession(UsageEnvironment& env, Boolean reuseFirstSource)
        : OnDemandServerMediaSubsession(env, reuseFirstSource), fAuxSDPLine(nullptr), fDummyRTPSink(nullptr), fDoneFlag(0) {}

    ~H264LiveSubsession() override {
        delete[] fAuxSDPLine;
    }

    FramedSource* createNewStreamSource(unsigned /*clientSessionId*/, unsigned& estBitrate) override {
        estBitrate = g_bitrate;
        H264LiveSource* src = H264LiveSource::createNew(envir());
        return H264VideoStreamDiscreteFramer::createNew(envir(), src);
    }

    RTPSink* createNewRTPSink(Groupsock* rtpGroupsock, unsigned char rtpPayloadTypeIfDynamic, FramedSource* /*inputSource*/) override {
        return H264VideoRTPSink::createNew(envir(), rtpGroupsock, rtpPayloadTypeIfDynamic);
    }

    char const* getAuxSDPLine(RTPSink* rtpSink, FramedSource* inputSource) override {
        if (fAuxSDPLine != nullptr) return fAuxSDPLine;
        if (fDummyRTPSink == nullptr) {
            fDummyRTPSink = rtpSink;
            fDummyRTPSink->startPlaying(*inputSource, afterPlayingDummy, this);
            checkForAuxSDPLine(this);
        }
        envir().taskScheduler().doEventLoop(&fDoneFlag);
        return fAuxSDPLine;
    }

private:
    static void afterPlayingDummy(void* clientData) {
        ((H264LiveSubsession*)clientData)->afterPlayingDummy1();
    }
    void afterPlayingDummy1() {
        envir().taskScheduler().unscheduleDelayedTask(nextTask());
        setDoneFlag();
    }
    static void checkForAuxSDPLine(void* clientData) {
        ((H264LiveSubsession*)clientData)->checkForAuxSDPLine1();
    }
    void checkForAuxSDPLine1() {
        nextTask() = nullptr;
        if (fDummyRTPSink != nullptr && fDummyRTPSink->auxSDPLine() != nullptr) {
            fAuxSDPLine = strDup(fDummyRTPSink->auxSDPLine());
            fDummyRTPSink = nullptr;
            setDoneFlag();
        } else {
            nextTask() = envir().taskScheduler().scheduleDelayedTask(100000, checkForAuxSDPLine, this);
        }
    }
    void setDoneFlag() { fDoneFlag = ~0; }

    char* fAuxSDPLine;
    RTPSink* fDummyRTPSink;
    char fDoneFlag;
};

class PcmaLiveSource : public FramedSource {
public:
    static PcmaLiveSource* createNew(UsageEnvironment& env) {
        return new PcmaLiveSource(env);
    }

    static void deliverFrame0(void* clientData) {
        pthread_mutex_lock(&g_aq_mutex);
        PcmaLiveSource* src = (clientData == g_active_audio_source) ? g_active_audio_source : nullptr;
        pthread_mutex_unlock(&g_aq_mutex);
        if (src) src->deliverFrame();
    }

protected:
    PcmaLiveSource(UsageEnvironment& env) : FramedSource(env) {
        pthread_mutex_lock(&g_aq_mutex);
        g_active_audio_source = this;
        g_audio_queue.clear();
        pthread_mutex_unlock(&g_aq_mutex);
    }

    ~PcmaLiveSource() override {
        pthread_mutex_lock(&g_aq_mutex);
        if (g_active_audio_source == this) g_active_audio_source = nullptr;
        pthread_mutex_unlock(&g_aq_mutex);
    }

    void doGetNextFrame() override {
        deliverFrame();
    }

private:
    void deliverFrame() {
        if (!isCurrentlyAwaitingData()) return;
        NaluPacket pkt;
        bool has_pkt = false;
        pthread_mutex_lock(&g_aq_mutex);
        if (!g_audio_queue.empty()) {
            pkt = std::move(g_audio_queue.front());
            g_audio_queue.pop_front();
            has_pkt = true;
        }
        pthread_mutex_unlock(&g_aq_mutex);
        if (!has_pkt) return;
        if (pkt.data.size() > fMaxSize) {
            fFrameSize = fMaxSize;
            fNumTruncatedBytes = pkt.data.size() - fMaxSize;
        } else {
            fFrameSize = pkt.data.size();
            fNumTruncatedBytes = 0;
        }
        memcpy(fTo, pkt.data.data(), fFrameSize);
        fPresentationTime = pkt.pts;
        fDurationInMicroseconds = (fFrameSize * 1000000U) / 8000U;
        FramedSource::afterGetting(this);
    }
};

class PcmaLiveSubsession : public OnDemandServerMediaSubsession {
public:
    static PcmaLiveSubsession* createNew(UsageEnvironment& env, Boolean reuseFirstSource) {
        return new PcmaLiveSubsession(env, reuseFirstSource);
    }

protected:
    PcmaLiveSubsession(UsageEnvironment& env, Boolean reuseFirstSource)
        : OnDemandServerMediaSubsession(env, reuseFirstSource) {}

    FramedSource* createNewStreamSource(unsigned /*clientSessionId*/, unsigned& estBitrate) override {
        estBitrate = 64;
        return PcmaLiveSource::createNew(envir());
    }

    RTPSink* createNewRTPSink(Groupsock* rtpGroupsock, unsigned char /*rtpPayloadTypeIfDynamic*/, FramedSource* /*inputSource*/) override {
        return SimpleRTPSink::createNew(envir(), rtpGroupsock, 8, 8000, "audio", "PCMA", 1, False, False);
    }
};

static int get_tz_min() {
    int tz = g_tz_offset_min;
    FILE* f = fopen("/tmp/openfw_tz_min", "r");
    if (f) {
        int v = 0;
        if (fscanf(f, "%d", &v) == 1) tz = v;
        fclose(f);
    }
    return tz;
}

static bool is_schedule_active(time_t utc_now, int tz_min, int en, const char* start_s, const char* end_s, const char* days_s) {
    if (!en) return true;
    time_t local_t = utc_now + (time_t)tz_min * 60;
    struct tm lt;
    gmtime_r(&local_t, &lt);
    int mon_idx = (lt.tm_wday == 0) ? 6 : (lt.tm_wday - 1);
    if (strlen(days_s) >= 7 && days_s[mon_idx] == '0') return false;
    int sh = 0, sm = 0, eh = 23, em = 59;
    if (sscanf(start_s, "%d:%d", &sh, &sm) != 2) { sh = 0; sm = 0; }
    if (sscanf(end_s, "%d:%d", &eh, &em) != 2) { eh = 23; em = 59; }
    int cur_m = lt.tm_hour * 60 + lt.tm_min;
    int s_m = sh * 60 + sm;
    int e_m = eh * 60 + em;
    if (s_m <= e_m) return cur_m >= s_m && cur_m <= e_m;
    return cur_m >= s_m || cur_m <= e_m; // overnight window e.g. 22:00-06:00
}

static void rotate_sd_recordings() {
    struct statvfs st;
    if (statvfs("/tmp/sd", &st) != 0) return;
    unsigned long long free_mb = ((unsigned long long)st.f_bavail * st.f_frsize) / (1024ULL * 1024ULL);
    if (free_mb >= (unsigned long long)g_sd_keep_free_mb) return;

    DIR* d = opendir("/tmp/sd/rec");
    if (!d) return;
    char oldest[256] = {0};
    struct dirent* ent;
    while ((ent = readdir(d)) != NULL) {
        if (strncmp(ent->d_name, "REC_", 4) != 0 && strncmp(ent->d_name, "MOT_", 4) != 0) continue;
        if (oldest[0] == '\0' || strcmp(ent->d_name, oldest) < 0) {
            snprintf(oldest, sizeof(oldest), "%s", ent->d_name);
        }
    }
    closedir(d);
    if (oldest[0] != '\0') {
        char full[300];
        snprintf(full, sizeof(full), "/tmp/sd/rec/%s", oldest);
        unlink(full);
    }
}

static void copy_rec_thumb(const char* mp4_path) {
    char jpg_path[144], tmp_path[160];
    snprintf(jpg_path, sizeof(jpg_path), "%s", mp4_path);
    char* dot = strrchr(jpg_path, '.');
    if (!dot) return;
    snprintf(dot, sizeof(jpg_path) - (size_t)(dot - jpg_path), ".jpg");
    if (access(jpg_path, F_OK) == 0) return;

    const char* src = "/dev/shm/live.jpg";
    if (access(src, R_OK) != 0) {
        g_snap_req = true;
        for (int w = 0; w < 25 && g_snap_req; ++w) usleep(20000);
        usleep(150000);
        src = "/tmp/snap.jpg";
    }
    FILE* in = fopen(src, "rb");
    if (!in) return;
    const char* sl = strrchr(jpg_path, '/');
    if (sl) {
        size_t dlen = (size_t)(sl - jpg_path + 1);
        snprintf(tmp_path, sizeof(tmp_path), "%.*s.tmp_%s", (int)dlen, jpg_path, sl + 1);
    } else {
        snprintf(tmp_path, sizeof(tmp_path), ".tmp_%s", jpg_path);
    }
    FILE* out = fopen(tmp_path, "wb");
    if (!out) { fclose(in); return; }
    uint8_t buf[8192];
    size_t nr;
    while ((nr = fread(buf, 1, sizeof(buf), in)) > 0) fwrite(buf, 1, nr, out);
    fclose(in);
    fflush(out);
    fclose(out);
    rename(tmp_path, jpg_path);
}

static bool is_idr_stream(const IMPEncoderStream& stream) {
    for (uint32_t i = 0; i < stream.packCount; ++i) {
        const uint8_t* raw = (const uint8_t*)(uintptr_t)stream.pack[i].virAddr;
        uint32_t raw_len = stream.pack[i].length;
        const uint8_t* nalu = nullptr;
        uint32_t nalu_len = 0;
        strip_start_code(raw, raw_len, nalu, nalu_len);
        if (nalu && nalu_len > 0 && ((nalu[0] & 0x1f) == 5 || (nalu[0] & 0x1f) == 7)) {
            return true;
        }
    }
    return false;
}

static bool is_sd_mounted() {
    struct stat st_tmp, st_sd;
    return (stat("/tmp", &st_tmp) == 0 && stat("/tmp/sd", &st_sd) == 0 && st_tmp.st_dev != st_sd.st_dev);
}

static void* encoder_thread_fn(void*) {
    mp4_mux_t* rec_mp4 = nullptr;
    char rec_fname[128] = {0};
    std::vector<uint8_t> rec_frame;
    time_t rec_start = 0;
    if (is_sd_mounted()) mkdir("/tmp/sd/rec", 0755);

    while (g_running) {
        if (IMP_Encoder_PollingStream(0, 1000) < 0) continue;

        IMPEncoderStream stream;
        memset(&stream, 0, sizeof(stream));
        if (IMP_Encoder_GetStream(0, &stream, 1) < 0) continue;

        if (g_privacy_mode) {
            if (rec_mp4) { copy_rec_thumb(rec_fname); mp4_close(rec_mp4); rec_mp4 = nullptr; }
            pthread_mutex_lock(&g_q_mutex);
            g_nalu_queue.clear();
            pthread_mutex_unlock(&g_q_mutex);
            IMP_Encoder_ReleaseStream(0, &stream);
            continue;
        }

        struct timeval now;
        gettimeofday(&now, nullptr);

        // SD recording (continuous or motion-triggered, schedule-gated)
        int rmode = (g_sd_rec_mode >= 0) ? g_sd_rec_mode : (g_sd_rec_enable ? 1 : 0);
        int tz_m = get_tz_min();
        bool sched_ok = is_schedule_active(now.tv_sec, tz_m, g_sd_sched_enable, g_sd_sched_start, g_sd_sched_end, g_sd_sched_days);
        bool mot_ok = (rmode == 2) && (g_last_motion_ts > 0) && ((now.tv_sec - g_last_motion_ts) <= g_sd_post_motion_sec);
        bool sd_ok = is_sd_mounted();
        if (sd_ok) mkdir("/tmp/sd/rec", 0755);
        bool want_rec = sd_ok && sched_ok && (rmode == 1 || mot_ok);
        if (want_rec) {
            bool idr = is_idr_stream(stream);
            if ((rec_mp4 == nullptr && idr) || (rec_mp4 != nullptr && (now.tv_sec - rec_start) >= g_sd_seg_sec && idr)) {
                if (rec_mp4) { copy_rec_thumb(rec_fname); mp4_close(rec_mp4); rec_mp4 = nullptr; }
                rotate_sd_recordings();
                time_t local_t = now.tv_sec + (time_t)tz_m * 60;
                struct tm tm_now;
                gmtime_r(&local_t, &tm_now);
                snprintf(rec_fname, sizeof(rec_fname), "/tmp/sd/rec/%s_%04d%02d%02d_%02d%02d%02d.mp4",
                         (rmode == 2) ? "MOT" : "REC",
                         tm_now.tm_year + 1900, tm_now.tm_mon + 1, tm_now.tm_mday,
                         tm_now.tm_hour, tm_now.tm_min, tm_now.tm_sec);
                rec_mp4 = mp4_open(rec_fname, (uint16_t)g_width, (uint16_t)g_height);
                if (rec_mp4) copy_rec_thumb(rec_fname);
                rec_start = now.tv_sec;
            }
            if (rec_mp4) {
                rec_frame.clear();
                for (uint32_t i = 0; i < stream.packCount; ++i) {
                    const uint8_t* p = (const uint8_t*)(uintptr_t)stream.pack[i].virAddr;
                    rec_frame.insert(rec_frame.end(), p, p + stream.pack[i].length);
                }
                uint64_t pts_us = (uint64_t)now.tv_sec * 1000000ULL + (uint64_t)now.tv_usec;
                mp4_write_annexb_frame(rec_mp4, rec_frame.data(), (uint32_t)rec_frame.size(), pts_us);
            }
        } else if (rec_mp4) {
            copy_rec_thumb(rec_fname);
            mp4_close(rec_mp4);
            rec_mp4 = nullptr;
        }

        H264LiveSource* target = nullptr;
        pthread_mutex_lock(&g_q_mutex);
        target = g_active_source;
        if (target != nullptr) {
            if (g_nalu_queue.size() > 30) {
                g_nalu_queue.clear();
            }
            for (uint32_t i = 0; i < stream.packCount; ++i) {
                const uint8_t* raw = (const uint8_t*)(uintptr_t)stream.pack[i].virAddr;
                uint32_t raw_len = stream.pack[i].length;
                const uint8_t* nalu = nullptr;
                uint32_t nalu_len = 0;
                strip_start_code(raw, raw_len, nalu, nalu_len);
                if (nalu && nalu_len > 0) {
                    NaluPacket pkt;
                    pkt.data.assign(nalu, nalu + nalu_len);
                    pkt.pts = now;
                    g_nalu_queue.push_back(std::move(pkt));
                }
            }
        }
        pthread_mutex_unlock(&g_q_mutex);

        if (target != nullptr && g_scheduler != nullptr && g_trigger_id != 0) {
            g_scheduler->triggerEvent(g_trigger_id, target);
        }

        IMP_Encoder_ReleaseStream(0, &stream);
    }
    if (rec_mp4) mp4_close(rec_mp4);
    return nullptr;
}

static void* jpeg_thread_fn(void*) {
    int auto_tick = 0;
    int debounce_cnt = 0;
    int pending_night = -1;
    uint32_t last_ev = 0;

    // Apply initial Day/Night + IR LED state
    if (g_night_mode == 0 || g_night_mode == 1) {
        apply_night_hw(g_night_mode, compute_ir_led(g_night_mode), 0);
    } else {
        apply_night_hw(0, compute_ir_led(0), 0);
    }

    while (g_running) {
        if (g_reload_req) {
            g_reload_req = false;
            load_config("/tmp/sd/openfw.conf");
            FILE* nf = fopen("/tmp/openfw_night", "r");
            if (nf) {
                if (fscanf(nf, "%d", &g_night_mode) != 1) {}
                fclose(nf);
                unlink("/tmp/openfw_night");
            }
            if (g_night_mode == 0 || g_night_mode == 1) {
                apply_night_hw(g_night_mode, compute_ir_led(g_night_mode), last_ev);
                debounce_cnt = 0;
                pending_night = -1;
            } else {
                apply_night_hw(g_effective_night, compute_ir_led(g_effective_night), last_ev);
            }
            apply_isp_settings();
            g_ivs_reload = true;
            if (g_audio_ok) {
                IMP_AI_SetVol(0, 0, g_mic_vol);
                IMP_AI_SetVolMute(0, 0, g_mic_enable ? 0 : 1);
            }
            printf("[openfw_rtsp] Config reloaded (night_mode=%d, ir_led_mode=%d, mic=%d, mic_vol=%d, spk_vol=%d, siren_type=%d, bri=%d, sd_rec=%d)\n",
                   g_night_mode, g_ir_led_mode, g_mic_enable, g_mic_vol, g_spk_vol, g_siren_type, g_brightness, g_sd_rec_enable);
            fflush(stdout);
        }

        if (++auto_tick >= 100) { // every ~2s
            auto_tick = 0;
            IMPISPEVAttr ev;
            memset(&ev, 0, sizeof(ev));
            if (IMP_ISP_Tuning_GetEVAttr(&ev) == 0) {
                last_ev = ev.ev;
                if (g_night_mode == 2) {
                    int want_night = g_effective_night;
                    if (!g_effective_night && ev.ev >= g_night_ev_on) want_night = 1;
                    else if (g_effective_night && ev.ev <= g_night_ev_off) want_night = 0;

                    if (want_night != g_effective_night) {
                        if (pending_night == want_night) debounce_cnt++;
                        else { pending_night = want_night; debounce_cnt = 1; }
                        if (debounce_cnt >= 3) { // ~6s stable
                            printf("[openfw_rtsp] Auto Day/Night -> %s (ev=%u)\n",
                                   want_night ? "NIGHT" : "DAY", ev.ev);
                            fflush(stdout);
                            apply_night_hw(want_night, compute_ir_led(want_night), ev.ev);
                            debounce_cnt = 0;
                            pending_night = -1;
                        }
                    } else {
                        debounce_cnt = 0;
                        pending_night = -1;
                        FILE* sf = fopen("/tmp/openfw_night_state", "w");
                        if (sf) {
                            fprintf(sf, "night=%d ir_led=%d ev=%u mode=%d ir_mode=%d\n",
                                    g_effective_night, g_effective_ir_led, last_ev, g_night_mode, g_ir_led_mode);
                            fclose(sf);
                        }
                    }
                } else {
                    FILE* sf = fopen("/tmp/openfw_night_state", "w");
                    if (sf) {
                        fprintf(sf, "night=%d ir_led=%d ev=%u mode=%d ir_mode=%d\n",
                                g_effective_night, g_effective_ir_led, last_ev, g_night_mode, g_ir_led_mode);
                        fclose(sf);
                    }
                }
            }
        }
        static bool recv1_on = false;
        if (g_privacy_mode) {
            if (recv1_on) { IMP_Encoder_StopRecvPic(1); recv1_on = false; }
            unlink("/dev/shm/live.jpg");
            unlink("/tmp/snap.jpg");
            g_snap_req = false;
            usleep(100000);
            continue;
        }
        struct stat mst;
        bool mjpeg_want = (stat("/tmp/openfw_mjpeg_req", &mst) == 0 && (time(nullptr) - mst.st_mtime) <= 3);

        if (mjpeg_want && !recv1_on) {
            if (IMP_Encoder_StartRecvPic(1) == 0) recv1_on = true;
        } else if (!mjpeg_want && recv1_on) {
            IMP_Encoder_StopRecvPic(1);
            recv1_on = false;
        }

        if (recv1_on) {
            if (IMP_Encoder_PollingStream(1, 80) == 0) {
                IMPEncoderStream stream;
                memset(&stream, 0, sizeof(stream));
                if (IMP_Encoder_GetStream(1, &stream, 1) == 0) {
                    FILE* fp = fopen("/dev/shm/live.jpg.tmp", "wb");
                    if (fp) {
                        for (uint32_t i = 0; i < stream.packCount; ++i) {
                            fwrite((const void*)(uintptr_t)stream.pack[i].virAddr, 1, stream.pack[i].length, fp);
                        }
                        fclose(fp);
                        rename("/dev/shm/live.jpg.tmp", "/dev/shm/live.jpg");
                    }
                    if (g_snap_req) {
                        g_snap_req = false;
                        FILE* sp = fopen("/tmp/snap.jpg.tmp", "wb");
                        if (sp) {
                            for (uint32_t i = 0; i < stream.packCount; ++i) {
                                fwrite((const void*)(uintptr_t)stream.pack[i].virAddr, 1, stream.pack[i].length, sp);
                            }
                            fclose(sp);
                            rename("/tmp/snap.jpg.tmp", "/tmp/snap.jpg");
                        }
                    }
                    IMP_Encoder_ReleaseStream(1, &stream);
                }
            }
            usleep(35000);
            continue;
        }

        if (!g_snap_req) {
            usleep(20000);
            continue;
        }
        g_snap_req = false;
        if (IMP_Encoder_StartRecvPic(1) < 0) continue;
        if (IMP_Encoder_PollingStream(1, 1000) == 0) {
            IMPEncoderStream stream;
            memset(&stream, 0, sizeof(stream));
            if (IMP_Encoder_GetStream(1, &stream, 1) == 0) {
                FILE* fp = fopen("/tmp/snap.jpg.tmp", "wb");
                if (fp) {
                    for (uint32_t i = 0; i < stream.packCount; ++i) {
                        fwrite((const void*)(uintptr_t)stream.pack[i].virAddr, 1, stream.pack[i].length, fp);
                    }
                    fclose(fp);
                    rename("/tmp/snap.jpg.tmp", "/tmp/snap.jpg");
                }
                IMP_Encoder_ReleaseStream(1, &stream);
            }
        }
        IMP_Encoder_StopRecvPic(1);
    }
    return nullptr;
}

static int init_imp() {
    memset(&g_sinfo, 0, sizeof(g_sinfo));
    strcpy(g_sinfo.name, "sc2331");
    g_sinfo.cbus_type = TX_SENSOR_CONTROL_INTERFACE_I2C;
    strcpy(g_sinfo.i2c.type, "sc2331");
    g_sinfo.i2c.addr = 0x30;

    printf("[imp] 1:ISP_Open\n");
    if (IMP_ISP_Open() < 0) { fprintf(stderr, "[imp] IMP_ISP_Open failed\n"); return -1; }
    printf("[imp] 2:AddSensor\n");
    if (IMP_ISP_AddSensor(&g_sinfo) < 0) { fprintf(stderr, "[imp] IMP_ISP_AddSensor failed\n"); return -1; }
    printf("[imp] 3:EnableSensor\n");
    if (IMP_ISP_EnableSensor() < 0) { fprintf(stderr, "[imp] IMP_ISP_EnableSensor failed\n"); return -1; }
    printf("[imp] 4:System_Init\n");
    if (IMP_System_Init() < 0) { fprintf(stderr, "[imp] IMP_System_Init failed\n"); return -1; }
    printf("[imp] 5:EnableTuning\n");
    if (IMP_ISP_EnableTuning() < 0) { fprintf(stderr, "[imp] IMP_ISP_EnableTuning failed\n"); return -1; }
    printf("[imp] 6:Tuning_Set\n");
    printf("[imp] 6a:Bypass\n");
    IMP_ISP_Tuning_SetISPBypass(IMPISP_TUNING_OPS_MODE_ENABLE);
    printf("[imp] 6b:WB\n");
    IMPISPWB wb = {ISP_CORE_WB_MODE_AUTO, 0, 0};
    IMP_ISP_Tuning_SetWB(&wb);
    g_applied_fps = g_fps;
    g_applied_bitrate = g_bitrate;
    printf("[imp] 6c:ISP\n");
    apply_isp_settings();
    IMP_ISP_Tuning_SetAeComp(128);
    IMP_ISP_Tuning_SetMaxAgain(160);
    IMP_ISP_Tuning_SetMaxDgain(80);
    uint8_t defog = 128;
    IMP_ISP_Tuning_SetDefog_Strength(&defog);
    IMP_ISP_Tuning_SetDPC_Strength(128);
    IMP_ISP_Tuning_SetDRC_Strength(140);
    IMP_ISP_Tuning_SetHiLightDepress(2);
    printf("[imp] 6d:FPS\n");
    IMP_ISP_Tuning_SetSensorFPS(g_fps, 1);

    IMPFSChnAttr fs;
    memset(&fs, 0, sizeof(fs));
    fs.pixFmt = PIX_FMT_NV12;
    fs.outFrmRateNum = g_fps;
    fs.outFrmRateDen = 1;
    fs.nrVBs = 2;
    fs.type = FS_PHY_CHANNEL;
    fs.picWidth = g_width;
    fs.picHeight = g_height;
    if (g_width != 1920 || g_height != 1080) {
        fs.scaler.enable = 1;
        fs.scaler.outwidth = g_width;
        fs.scaler.outheight = g_height;
    }

    printf("[imp] 7:FS0_Enc0\n");
    if (IMP_FrameSource_CreateChn(0, &fs) < 0) { fprintf(stderr, "[imp] FS0 CreateChn failed\n"); return -1; }
    if (IMP_FrameSource_SetChnAttr(0, &fs) < 0) { fprintf(stderr, "[imp] FS0 SetChnAttr failed\n"); return -1; }

    if (IMP_Encoder_CreateGroup(0) < 0) { fprintf(stderr, "[imp] Enc CreateGroup failed\n"); return -1; }
    IMPEncoderCHNAttr enc;
    memset(&enc, 0, sizeof(enc));
    enc.encAttr.enType = PT_H264;
    enc.encAttr.profile = 2; /* High Profile */
    enc.encAttr.picWidth = g_width;
    enc.encAttr.picHeight = g_height;
    enc.rcAttr.outFrmRate.frmRateNum = g_fps;
    enc.rcAttr.outFrmRate.frmRateDen = 1;
    enc.rcAttr.maxGop = g_fps;
    enc.rcAttr.attrRcMode.rcMode = ENC_RC_MODE_SMART;
    enc.rcAttr.attrRcMode.attrH264Smart.maxQp = 36;
    enc.rcAttr.attrRcMode.attrH264Smart.minQp = 16;
    enc.rcAttr.attrRcMode.attrH264Smart.staticTime = 2;
    enc.rcAttr.attrRcMode.attrH264Smart.maxBitRate = g_bitrate;
    enc.rcAttr.attrRcMode.attrH264Smart.iBiasLvl = 0;
    enc.rcAttr.attrRcMode.attrH264Smart.changePos = 80;
    enc.rcAttr.attrRcMode.attrH264Smart.qualityLvl = 2;
    enc.rcAttr.attrRcMode.attrH264Smart.frmQPStep = 3;
    enc.rcAttr.attrRcMode.attrH264Smart.gopQPStep = 15;
    enc.rcAttr.attrRcMode.attrH264Smart.gopRelation = false;

    if (IMP_Encoder_CreateChn(0, &enc) < 0) { fprintf(stderr, "[imp] Enc0 CreateChn failed\n"); return -1; }
    if (IMP_Encoder_RegisterChn(0, 0) < 0) { fprintf(stderr, "[imp] Enc0 RegisterChn failed\n"); return -1; }

    IMPCell fs_cell = {DEV_ID_FS, 0, 0};
    IMPCell osd_cell = {DEV_ID_OSD, 0, 0};
    IMPCell enc_cell = {DEV_ID_ENC, 0, 0};
    bool osd0_ok = false;
    if (IMP_OSD_CreateGroup(0) == 0) {
        g_osd_rgn0 = IMP_OSD_CreateRgn(nullptr);
        if (g_osd_rgn0 != INVHANDLE) {
            IMPOSDGrpRgnAttr gr;
            memset(&gr, 0, sizeof(gr));
            gr.show = 0;
            gr.layer = 0;
            if (IMP_OSD_RegisterRgn(g_osd_rgn0, 0, &gr) == 0 &&
                IMP_System_Bind(&fs_cell, &osd_cell) == 0 &&
                IMP_System_Bind(&osd_cell, &enc_cell) == 0 &&
                IMP_OSD_Start(0) == 0) {
                osd0_ok = true;
            }
        }
    }
    if (!osd0_ok) {
        g_osd_rgn0 = INVHANDLE;
        if (IMP_System_Bind(&fs_cell, &enc_cell) < 0) { fprintf(stderr, "[imp] Bind0 failed\n"); return -1; }
    }

    if (IMP_FrameSource_EnableChn(0) < 0) { fprintf(stderr, "[imp] FS0 EnableChn failed\n"); return -1; }
    if (IMP_Encoder_StartRecvPic(0) < 0) { fprintf(stderr, "[imp] Enc0 StartRecvPic failed\n"); return -1; }
    printf("[imp] 8:FS1_Jpeg\n");

    // Channel 1: 1280x720 on-demand JPEG snapshot / MJPEG (flicker-free with double-buffered UI)
    IMPFSChnAttr fs1;
    memset(&fs1, 0, sizeof(fs1));
    fs1.pixFmt = PIX_FMT_NV12;
    fs1.outFrmRateNum = 10;
    fs1.outFrmRateDen = 1;
    fs1.nrVBs = 1;
    fs1.type = FS_PHY_CHANNEL;
    fs1.picWidth = 1280;
    fs1.picHeight = 720;
    fs1.scaler.enable = 1;
    fs1.scaler.outwidth = 1280;
    fs1.scaler.outheight = 720;
    if (IMP_FrameSource_CreateChn(1, &fs1) == 0 && IMP_FrameSource_SetChnAttr(1, &fs1) == 0) {
        if (IMP_Encoder_CreateGroup(1) == 0) {
            IMPEncoderCHNAttr jenc;
            memset(&jenc, 0, sizeof(jenc));
            jenc.encAttr.enType = PT_JPEG;
            jenc.encAttr.profile = 0;
            jenc.encAttr.picWidth = fs1.picWidth;
            jenc.encAttr.picHeight = fs1.picHeight;
            if (IMP_Encoder_CreateChn(1, &jenc) == 0 && IMP_Encoder_RegisterChn(1, 1) == 0) {
                IMPCell fs1_cell = {DEV_ID_FS, 1, 0};
                IMPCell osd1_cell = {DEV_ID_OSD, 1, 0};
                IMPCell enc1_cell = {DEV_ID_ENC, 1, 0};
                bool osd1_ok = false;
                if (IMP_OSD_CreateGroup(1) == 0) {
                    g_osd_rgn1 = IMP_OSD_CreateRgn(nullptr);
                    if (g_osd_rgn1 != INVHANDLE) {
                        IMPOSDGrpRgnAttr gr1;
                        memset(&gr1, 0, sizeof(gr1));
                        gr1.show = 0;
                        gr1.layer = 0;
                        if (IMP_OSD_RegisterRgn(g_osd_rgn1, 1, &gr1) == 0 &&
                            IMP_System_Bind(&fs1_cell, &osd1_cell) == 0 &&
                            IMP_System_Bind(&osd1_cell, &enc1_cell) == 0 &&
                            IMP_OSD_Start(1) == 0) {
                            osd1_ok = true;
                        }
                    }
                }
                if (!osd1_ok) {
                    g_osd_rgn1 = INVHANDLE;
                    if (IMP_System_Bind(&fs1_cell, &enc1_cell) == 0) IMP_FrameSource_EnableChn(1);
                } else {
                    IMP_FrameSource_EnableChn(1);
                }
            }
        }
    }
    apply_block_zone();
    // Channel 2: 640x360 IVS Motion Detection
    printf("[imp] 9:IVS\n");
    IMPFSChnAttr fs2;
    memset(&fs2, 0, sizeof(fs2));
    fs2.pixFmt = PIX_FMT_NV12;
    fs2.outFrmRateNum = 15;
    fs2.outFrmRateDen = 1;
    fs2.nrVBs = 1;
    fs2.type = FS_PHY_CHANNEL;
    fs2.picWidth = 640;
    fs2.picHeight = 360;
    fs2.scaler.enable = 1;
    fs2.scaler.outwidth = 640;
    fs2.scaler.outheight = 360;
    if (IMP_FrameSource_CreateChn(2, &fs2) == 0 && IMP_FrameSource_SetChnAttr(2, &fs2) == 0) {
        if (IMP_IVS_CreateGroup(0) == 0) {
            StockMoveParam mparam;
            build_ivs_param(&mparam);
            g_ivs_iface = IMP_IVS_CreateMoveInterface((IMP_IVS_MoveParam*)&mparam);
            if (g_ivs_iface && IMP_IVS_CreateChn(0, g_ivs_iface) == 0 && IMP_IVS_RegisterChn(0, 0) == 0) {
                IMPCell fs2_cell = {DEV_ID_FS, 2, 0};
                IMPCell ivs_cell = {DEV_ID_IVS, 0, 0};
                if (IMP_System_Bind(&fs2_cell, &ivs_cell) == 0 &&
                    IMP_FrameSource_EnableChn(2) == 0 &&
                    IMP_IVS_StartRecvPic(0) == 0) {
                    g_ivs_ok = true;
                    printf("[openfw_rtsp] IVS Motion enabled (640x360, sense=%d, zones=%d).\n",
                           g_motion_sense, g_mz_cnt);
                    fflush(stdout);
                }
            }
        }
    }
    if (!g_ivs_ok) {
        fprintf(stderr, "[openfw_rtsp] IVS Motion init skipped/failed.\n");
    }
    return 0;
}

static void deinit_imp() {
    if (g_ivs_ok) {
        IMP_IVS_StopRecvPic(0);
        IMP_FrameSource_DisableChn(2);
        IMPCell fs2_cell = {DEV_ID_FS, 2, 0};
        IMPCell ivs_cell = {DEV_ID_IVS, 0, 0};
        IMP_System_UnBind(&fs2_cell, &ivs_cell);
        IMP_IVS_UnRegisterChn(0);
        IMP_IVS_DestroyChn(0);
        if (g_ivs_iface) IMP_IVS_DestroyMoveInterface(g_ivs_iface);
        IMP_IVS_DestroyGroup(0);
        IMP_FrameSource_DestroyChn(2);
        g_ivs_ok = false;
    }
    IMP_Encoder_StopRecvPic(1);
    IMP_FrameSource_DisableChn(1);
    IMPCell fs1_cell = {DEV_ID_FS, 1, 0};
    IMPCell enc1_cell = {DEV_ID_ENC, 1, 0};
    IMP_System_UnBind(&fs1_cell, &enc1_cell);
    IMP_Encoder_UnRegisterChn(1);
    IMP_Encoder_DestroyChn(1);
    IMP_Encoder_DestroyGroup(1);
    IMP_FrameSource_DestroyChn(1);
    IMP_Encoder_StopRecvPic(0);
    IMP_FrameSource_DisableChn(0);
    IMPCell fs_cell = {DEV_ID_FS, 0, 0};
    IMPCell enc_cell = {DEV_ID_ENC, 0, 0};
    IMP_System_UnBind(&fs_cell, &enc_cell);
    IMP_Encoder_UnRegisterChn(0);
    IMP_Encoder_DestroyChn(0);
    IMP_Encoder_DestroyGroup(0);
    IMP_FrameSource_DestroyChn(0);
    IMP_System_Exit();
    IMP_ISP_DisableSensor();
    IMP_ISP_DelSensor(&g_sinfo);
    IMP_ISP_Close();
}

static int init_audio() {
    IMPAudioIOAttr attr;
    memset(&attr, 0, sizeof(attr));
    attr.samplerate = AUDIO_SAMPLE_RATE_8000;
    attr.bitwidth = AUDIO_BIT_WIDTH_16;
    attr.soundmode = AUDIO_SOUND_MODE_MONO;
    attr.frmNum = 20;
    attr.numPerFrm = 320;
    attr.chnCnt = 1;
    if (IMP_AI_SetPubAttr(0, &attr) != 0) return -1;
    if (IMP_AI_Enable(0) != 0) return -1;
    IMPAudioIChnParam chnParam;
    memset(&chnParam, 0, sizeof(chnParam));
    chnParam.usrFrmDepth = 20;
    if (IMP_AI_SetChnParam(0, 0, &chnParam) != 0) return -1;
    if (IMP_AI_EnableChn(0, 0) != 0) return -1;
    IMP_AI_SetVol(0, 0, g_mic_vol);
    IMP_AI_SetGain(0, 0, 25);
    IMP_AI_SetVolMute(0, 0, g_mic_enable ? 0 : 1);
    return 0;
}

static void deinit_audio() {
    if (!g_audio_ok) return;
    IMP_AI_DisableChn(0, 0);
    IMP_AI_Disable(0);
    g_audio_ok = false;
}

static void* audio_thread_fn(void*) {
    std::vector<uint8_t> alaw_buf;
    while (g_running && g_audio_ok) {
        if (IMP_AI_PollingFrame(0, 0, 500) != 0) continue;
        IMPAudioFrame frm;
        memset(&frm, 0, sizeof(frm));
        if (IMP_AI_GetFrame(0, 0, &frm, BLOCK) != 0) continue;

        int samples = frm.len / 2;
        if (samples > 0 && frm.virAddr) {
            alaw_buf.resize((size_t)samples);
            if (!g_mic_enable || g_privacy_mode) {
                memset(alaw_buf.data(), 0xD5, (size_t)samples); // G.711 A-law silence
            } else {
                const int16_t* pcm = (const int16_t*)frm.virAddr;
                for (int i = 0; i < samples; ++i) {
                    alaw_buf[i] = linear2alaw(pcm[i]);
                }
            }
            struct timeval now;
            gettimeofday(&now, nullptr);
            NaluPacket apkt;
            apkt.data = alaw_buf;
            apkt.pts = now;

            pthread_mutex_lock(&g_aq_mutex);
            PcmaLiveSource* target = g_active_audio_source;
            if (target) {
                if (g_audio_queue.size() > 30) g_audio_queue.pop_front();
                g_audio_queue.push_back(std::move(apkt));
            }
            pthread_mutex_unlock(&g_aq_mutex);

            if (target && g_scheduler && g_audio_trigger_id) {
                g_scheduler->triggerEvent(g_audio_trigger_id, target);
            }
        }
        IMP_AI_ReleaseFrame(0, 0, &frm);
    }
    return nullptr;
}

static void* siren_thread_fn(void*) {
    int16_t buf[320];
    while (g_running) {
        if (access("/tmp/openfw_siren_on", F_OK) != 0) {
            usleep(100000);
            continue;
        }
        IMPAudioIOAttr attr;
        memset(&attr, 0, sizeof(attr));
        attr.samplerate = AUDIO_SAMPLE_RATE_8000;
        attr.bitwidth = AUDIO_BIT_WIDTH_16;
        attr.soundmode = AUDIO_SOUND_MODE_MONO;
        attr.frmNum = 20;
        attr.numPerFrm = 320;
        attr.chnCnt = 1;
        if (IMP_AO_SetPubAttr(0, &attr) != 0) { usleep(200000); continue; }
        if (IMP_AO_Enable(0) != 0) { usleep(200000); continue; }
        if (IMP_AO_EnableChn(0, 0) != 0) { IMP_AO_Disable(0); usleep(200000); continue; }
        int last_vol = -1;

        static const char* const g711_paths[4] = {
            "/sp_rom/lib/audio/Siren.g711",
            "/sp_rom/lib/audio/Red_Alert.g711",
            "/sp_rom/lib/audio/Emergency.g711",
            "/sp_rom/lib/audio/motion_deteck_alarm.g711",
        };
        int cur_type = g_siren_type;
        FILE* af = (cur_type >= 0 && cur_type < 4) ? fopen(g711_paths[cur_type], "rb") : nullptr;

        int f = 0;
        while (g_running && access("/tmp/openfw_siren_on", F_OK) == 0) {
            if (g_spk_vol != last_vol) {
                last_vol = g_spk_vol;
                IMP_AO_SetVol(0, 0, last_vol);
            }
            if (g_siren_type != cur_type) {
                if (af) { fclose(af); af = nullptr; }
                cur_type = g_siren_type;
                if (cur_type >= 0 && cur_type < 4) af = fopen(g711_paths[cur_type], "rb");
            }
            if (af) {
                uint8_t abuf[320];
                size_t nr = fread(abuf, 1, sizeof(abuf), af);
                if (nr < sizeof(abuf)) {
                    rewind(af);
                    if (nr == 0) nr = fread(abuf, 1, sizeof(abuf), af);
                }
                for (size_t i = 0; i < nr; ++i) buf[i] = alaw2linear(abuf[i]);
                for (size_t i = nr; i < 320; ++i) buf[i] = 0;
            } else {
                double freq = ((f / 5) % 2 == 0) ? 880.0 : 1320.0;
                for (int i = 0; i < 320; ++i) {
                    double t = (double)((f % 10) * 320 + i) / 8000.0;
                    buf[i] = (int16_t)(18000.0 * sin(2.0 * 3.14159265 * freq * t));
                }
                ++f;
            }
            IMPAudioFrame frm;
            memset(&frm, 0, sizeof(frm));
            frm.bitwidth = AUDIO_BIT_WIDTH_16;
            frm.soundmode = AUDIO_SOUND_MODE_MONO;
            frm.virAddr = (uint32_t*)buf;
            frm.len = sizeof(buf);
            IMP_AO_SendFrame(0, 0, &frm, BLOCK);
        }
        if (af) fclose(af);
        usleep(120000);
        IMP_AO_DisableChn(0, 0);
        IMP_AO_Disable(0);
    }
    return nullptr;
}

static int64_t now_ms() {
    struct timeval tv;
    gettimeofday(&tv, nullptr);
    return (int64_t)tv.tv_sec * 1000LL + (tv.tv_usec / 1000LL);
}

static void ptz_cont(int ptz_fd, uint32_t motor_id, int dir, uint16_t speed) {
    if (ptz_fd < 0 || dir == 0) return;
    struct {
        uint32_t cmd; uint32_t flags; uint16_t speed; uint16_t pad1;
        int32_t delta_or_dir; uint32_t val4; uint32_t motor_id;
    } msg;
    memset(&msg, 0, sizeof(msg));
    msg.cmd = 0; // continuous
    msg.flags = 0;
    msg.speed = speed > 440 ? 440 : speed;
    msg.delta_or_dir = (dir > 0) ? 1 : -1;
    msg.motor_id = motor_id;
    ioctl(ptz_fd, 0x8018de03, &msg);
}

static void ptz_stop(int ptz_fd, uint32_t motor_id) {
    if (ptz_fd < 0) return;
    struct {
        uint32_t cmd; uint32_t flags; uint16_t speed; uint16_t pad1;
        int32_t delta_or_dir; uint32_t val4; uint32_t motor_id;
    } msg;
    memset(&msg, 0, sizeof(msg));
    msg.cmd = 3; // stop
    msg.motor_id = motor_id;
    ioctl(ptz_fd, 0x8018de03, &msg);
}

static void ivs_flush_frames(int n) {
    for (int i = 0; i < n; ++i) {
        if (IMP_IVS_PollingResult(0, 200) == 0) {
            IMP_IVS_MoveOutput* o = nullptr;
            if (IMP_IVS_GetResult(0, (void**)&o) == 0 && o) {
                IMP_IVS_ReleaseResult(0, (void*)o);
            }
        }
    }
}

static void ptz_abs_frac(int ptz_fd, uint32_t motor_id, int num, int den, uint16_t speed, uint32_t wait) {
    if (ptz_fd < 0 || den <= 0) return;
    struct {
        int16_t angle_range; uint16_t max_speed; int32_t total_steps;
        int32_t phy_min; int32_t phy_max; int16_t end_angle;
        int8_t fwd; uint8_t pad; uint32_t motor_id;
    } cap;
    memset(&cap, 0, sizeof(cap));
    cap.motor_id = motor_id;
    if (ioctl(ptz_fd, 0x4018de00, &cap) < 0 || cap.total_steps <= 0) return;
    int32_t target = (int32_t)(((int64_t)cap.total_steps * num) / den);
    struct {
        uint32_t cmd; uint32_t flags; uint16_t speed; uint16_t pad1;
        int32_t delta_or_dir; uint32_t val4; uint32_t motor_id;
    } msg;
    memset(&msg, 0, sizeof(msg));
    msg.cmd = 1; // abs_move
    msg.flags = wait ? 1 : 0;
    msg.speed = speed > cap.max_speed ? cap.max_speed : speed;
    msg.delta_or_dir = target;
    msg.motor_id = motor_id;
    ioctl(ptz_fd, 0x8018de03, &msg);
}

static void ptz_get_deg(int ptz_fd, int* pan_deg, int* tilt_deg) {
    if (ptz_fd < 0) return;
    for (uint32_t m = 0; m < 2; ++m) {
        struct {
            int16_t angle_range; uint16_t max_speed; int32_t total_steps;
            int32_t phy_min; int32_t phy_max; int16_t end_angle;
            int8_t fwd; uint8_t pad; uint32_t motor_id;
        } cap;
        struct {
            int32_t cur_steps; uint16_t cur_speed; uint8_t is_moving; uint8_t is_cali;
            int8_t dir; uint8_t pad[11]; uint32_t motor_id;
        } st;
        memset(&cap, 0, sizeof(cap)); cap.motor_id = m;
        memset(&st, 0, sizeof(st)); st.motor_id = m;
        if (ioctl(ptz_fd, 0x4018de00, &cap) == 0 && ioctl(ptz_fd, 0x4018de01, &st) == 0 && cap.total_steps > 0) {
            int d = (int)((int64_t)st.cur_steps * cap.angle_range / cap.total_steps);
            if (m == 0 && pan_deg) *pan_deg = d;
            if (m == 1 && tilt_deg) *tilt_deg = d;
        }
    }
}

static void* ivs_thread_fn(void*) {
    unsigned int motion_count = 0;
    time_t last_motion_ts = 0;
    int64_t ignore_until_ms = 0;
    int pan_dir = 0, tilt_dir = 0;
    int64_t pan_stop_ms = 0, tilt_stop_ms = 0;
    bool auto_siren_active = false;
    int prev_privacy = 0;
    int pre_privacy_pan = 178, pre_privacy_tilt = 35;
    bool has_pre_privacy = false;
    bool scan_active = false;
    int scan_step = 0;
    int scan_hit_cnt = 0;
    int64_t scan_step_end_ms = 0;
    bool track_lock = false;
    bool tt_has_home = false;
    int tt_home_pan = 178, tt_home_tilt = 35;
    time_t tt_last_track_ts = 0;
    bool patrol_active = false;
    int patrol_idx = 0;
    int patrol_dir = 1;
    int64_t next_patrol_ms = 0;
    int ptz_fd = open("/dev/tmi8150b", O_RDWR);

    while (g_running && g_ivs_ok) {
        if (g_ivs_reload) {
            g_ivs_reload = false;
            StockMoveParam mparam;
            build_ivs_param(&mparam);
            IMP_IVS_SetParam(0, &mparam);
        }

        if (g_privacy_mode != prev_privacy) {
            if (pan_dir != 0) { ptz_stop(ptz_fd, 0); pan_dir = 0; }
            if (tilt_dir != 0) { ptz_stop(ptz_fd, 1); tilt_dir = 0; }
            if (ptz_fd < 0) ptz_fd = open("/dev/tmi8150b", O_RDWR);
            if (g_privacy_mode) {
                int cur_p = 178, cur_t = 35;
                ptz_get_deg(ptz_fd, &cur_p, &cur_t);
                if (cur_p >= 0 && cur_p <= 340) pre_privacy_pan = cur_p;
                if (cur_t >= 0 && cur_t <= 70) pre_privacy_tilt = cur_t;
                has_pre_privacy = true;
                FILE* pf = fopen("/tmp/openfw_privacy", "w");
                if (pf) { fprintf(pf, "1\n"); fclose(pf); }
                unlink("/dev/shm/live.jpg");
                unlink("/tmp/snap.jpg");
                scan_active = false;
                patrol_active = false;
                track_lock = false;
                tt_has_home = false;
                unlink("/tmp/openfw_siren_on");
                auto_siren_active = false;
                set_gpio_out(42, 0);
                set_gpio_out(43, 0);
                set_gpio_out(49, 0);
                g_effective_ir_led = 0;
                ptz_abs_frac(ptz_fd, 0, 178, 340, 440, 1);
                ptz_abs_frac(ptz_fd, 1, 0, 70, 440, 1);
            } else {
                unlink("/tmp/openfw_privacy");
                set_gpio_out(42, 1);
                set_gpio_out(43, 0);
                int want_ir = compute_ir_led(g_effective_night);
                set_gpio_out(49, want_ir);
                g_effective_ir_led = want_ir;
                int resume_p = has_pre_privacy ? pre_privacy_pan : 178;
                int resume_t = has_pre_privacy ? pre_privacy_tilt : 35;
                if (resume_t < 10) resume_t = 35;
                ptz_abs_frac(ptz_fd, 1, resume_t, 70, 440, 1);
                ptz_abs_frac(ptz_fd, 0, resume_p, 340, 440, 1);
                ivs_flush_frames(5);
                scan_active = false;
                scan_step = 0;
                scan_hit_cnt = 0;
                scan_step_end_ms = 0;
                ignore_until_ms = now_ms() + 1200;
                patrol_active = (g_patrol_enable != 0);
                next_patrol_ms = now_ms() + 15000;
                track_lock = false;
                tt_has_home = false;
            }
            prev_privacy = g_privacy_mode;
        }

        if (g_privacy_mode) {
            FILE* mf = fopen("/tmp/openfw_motion_state", "w");
            if (mf) { fprintf(mf, "motion=0 count=%u last_ts=%ld\n", motion_count, (long)last_motion_ts); fclose(mf); }
            usleep(250000);
            continue;
        }

        if (scan_active) {
            int64_t tms = now_ms();
            if (scan_step_end_ms == 0) {
                static const int scan_angles[6] = { 30, 90, 150, 210, 270, 320 };
                if (scan_step < 6) {
                    ptz_abs_frac(ptz_fd, 1, 35, 70, 440, 1);
                    ptz_abs_frac(ptz_fd, 0, scan_angles[scan_step], 340, 440, 1);
                    ivs_flush_frames(5);
                    scan_hit_cnt = 0;
                    ignore_until_ms = now_ms() + 1200;
                    scan_step_end_ms = now_ms() + 800;
                } else {
                    scan_active = false;
                    ptz_abs_frac(ptz_fd, 1, 35, 70, 440, 1);
                    ptz_abs_frac(ptz_fd, 0, 178, 340, 440, 1);
                    ivs_flush_frames(5);
                    ignore_until_ms = now_ms() + 1200;
                    patrol_active = (g_patrol_enable != 0);
                    patrol_idx = 0;
                    next_patrol_ms = now_ms() + 1500;
                    continue;
                }
            } else if (tms >= scan_step_end_ms) {
                scan_step++;
                scan_step_end_ms = 0;
                continue;
            }
        }

        if (!g_motion_enable && g_sd_rec_mode != 2 && !g_target_track && !scan_active && !patrol_active && !g_patrol_enable && !track_lock) {
            if (pan_dir != 0) { ptz_stop(ptz_fd, 0); pan_dir = 0; }
            if (tilt_dir != 0) { ptz_stop(ptz_fd, 1); tilt_dir = 0; }
            if (auto_siren_active) {
                unlink("/tmp/openfw_siren_on");
                auto_siren_active = false;
            }
            FILE* mf = fopen("/tmp/openfw_motion_state", "w");
            if (mf) { fprintf(mf, "motion=0 count=%u last_ts=%ld\n", motion_count, (long)last_motion_ts); fclose(mf); }
            usleep(250000);
            continue;
        }
        time_t now = time(nullptr);
        int64_t tms = now_ms();
        IMP_IVS_MoveOutput* out = nullptr;
        if (IMP_IVS_PollingResult(0, 150) == 0 && IMP_IVS_GetResult(0, (void**)&out) == 0 && out) {
            int roi_cnt = g_ivs_active_rois;
            if (roi_cnt > 36) roi_cnt = 36;
            int hits = 0;
            double sum_x = 0.0, sum_y = 0.0;
            if (tms >= ignore_until_ms) {
                for (int i = 0; i < roi_cnt; ++i) {
                    if (out->retRoi[i]) {
                        hits++;
                        sum_x += g_roi_cx[i];
                        sum_y += g_roi_cy[i];
                    }
                }
            }
            IMP_IVS_ReleaseResult(0, (void*)out);

            // Always complete full 360 scan on privacy exit without aborting on self-motion
            if (scan_active) {
                scan_hit_cnt = 0;
                hits = 0;
            }
            if (track_lock && (now - last_motion_ts) > 10) {
                track_lock = false;
            }
            if (hits > 0) {
                g_last_motion_ts = now;
                if (g_motion_enable) {
                    if (now - last_motion_ts >= 2) motion_count++;
                    last_motion_ts = now;
                    if (g_motion_siren && !auto_siren_active) {
                        FILE* sf = fopen("/tmp/openfw_siren_on", "w");
                        if (sf) { fprintf(sf, "1\n"); fclose(sf); }
                        auto_siren_active = true;
                    }
                }
                if (g_target_track || track_lock) {
                    if (ptz_fd < 0) ptz_fd = open("/dev/tmi8150b", O_RDWR);
                    if (g_target_track && !tt_has_home) {
                        tt_home_pan = 178; tt_home_tilt = 35;
                        ptz_get_deg(ptz_fd, &tt_home_pan, &tt_home_tilt);
                        tt_has_home = true;
                    }
                    tt_last_track_ts = now;
                    double avg_x = sum_x / hits;
                    double avg_y = sum_y / hits;
                    double dx = 0.5 - avg_x; // +left, -right
                    double dy = 0.5 - avg_y; // +up, -down
                    int want_pan = (dx > 0.09) ? 1 : (dx < -0.09 ? -1 : 0);
                    int want_tilt = (dy > 0.12) ? 1 : (dy < -0.12 ? -1 : 0);

                    if (want_pan != 0) {
                        uint16_t spd_x = (fabs(dx) > 0.22) ? 440 : 320;
                        if (pan_dir != want_pan) {
                            ptz_cont(ptz_fd, 0, want_pan, spd_x);
                            pan_dir = want_pan;
                        }
                        pan_stop_ms = tms + 280;
                    } else if (pan_dir != 0) {
                        ptz_stop(ptz_fd, 0);
                        pan_dir = 0;
                        ignore_until_ms = tms + 220;
                    }

                    if (want_tilt != 0) {
                        uint16_t spd_y = (fabs(dy) > 0.25) ? 380 : 260;
                        if (tilt_dir != want_tilt) {
                            ptz_cont(ptz_fd, 1, want_tilt, spd_y);
                            tilt_dir = want_tilt;
                        }
                        tilt_stop_ms = tms + 220;
                    } else if (tilt_dir != 0) {
                        ptz_stop(ptz_fd, 1);
                        tilt_dir = 0;
                        ignore_until_ms = tms + 220;
                    }
                }
            }
        }
        if (pan_dir != 0 && tms >= pan_stop_ms) { ptz_stop(ptz_fd, 0); pan_dir = 0; ignore_until_ms = tms + 220; }
        if (tilt_dir != 0 && tms >= tilt_stop_ms) { ptz_stop(ptz_fd, 1); tilt_dir = 0; ignore_until_ms = tms + 220; }

        if (!g_target_track) tt_has_home = false;
        if (tt_has_home && pan_dir == 0 && tilt_dir == 0 && (now - tt_last_track_ts) >= 30) {
            if (ptz_fd < 0) ptz_fd = open("/dev/tmi8150b", O_RDWR);
            ptz_abs_frac(ptz_fd, 1, tt_home_tilt, 70, 320, 1);
            ptz_abs_frac(ptz_fd, 0, tt_home_pan, 340, 320, 1);
            tt_has_home = false;
            ivs_flush_frames(5);
            ignore_until_ms = now_ms() + 1200;
            next_patrol_ms = now_ms() + 15000;
        }

        if (!scan_active && (patrol_active || g_patrol_enable) && !tt_has_home && pan_dir == 0 && tilt_dir == 0 &&
            (now - last_motion_ts) >= 5 && tms >= next_patrol_ms) {
            if (ptz_fd < 0) ptz_fd = open("/dev/tmi8150b", O_RDWR);
            int pan_deg = 178;
            int tilt_deg = 35;
            int n_pts = (g_patrol_cnt >= 1 && g_patrol_cnt <= 4) ? g_patrol_cnt : 3;
            if (patrol_idx >= n_pts) patrol_idx = n_pts - 1;
            if (patrol_idx < 0) patrol_idx = 0;
            if (g_patrol_cnt >= 1) {
                pan_deg = g_patrol_pts[patrol_idx][0];
                tilt_deg = g_patrol_pts[patrol_idx][1];
            } else {
                static const int sweep3[3] = { 90, 178, 265 };
                pan_deg = sweep3[patrol_idx];
                tilt_deg = 35;
            }
            if (n_pts > 1) {
                patrol_idx += patrol_dir;
                if (patrol_idx >= n_pts - 1) { patrol_idx = n_pts - 1; patrol_dir = -1; }
                else if (patrol_idx <= 0) { patrol_idx = 0; patrol_dir = 1; }
            }
            ptz_abs_frac(ptz_fd, 1, tilt_deg, 70, 320, 1);
            ptz_abs_frac(ptz_fd, 0, pan_deg, 340, 320, 1);
            ivs_flush_frames(5);
            ignore_until_ms = now_ms() + 1200;
            next_patrol_ms = now_ms() + 15000;
        }

        int active = (last_motion_ts > 0 && (now - last_motion_ts) <= 3) ? 1 : 0;
        if (!active && auto_siren_active) {
            unlink("/tmp/openfw_siren_on");
            auto_siren_active = false;
        }
        FILE* mf = fopen("/tmp/openfw_motion_state", "w");
        if (mf) { fprintf(mf, "motion=%d count=%u last_ts=%ld\n", active, motion_count, (long)last_motion_ts); fclose(mf); }
    }
    if (pan_dir != 0) ptz_stop(ptz_fd, 0);
    if (tilt_dir != 0) ptz_stop(ptz_fd, 1);
    if (ptz_fd >= 0) close(ptz_fd);
    return nullptr;
}

static void crash_handler(int sig) {
    fprintf(stderr, "[openfw_rtsp] FATAL signal=%d\n", sig);
    _exit(128 + sig);
}

int main(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    setvbuf(stderr, nullptr, _IONBF, 0);
    signal(SIGSEGV, crash_handler);
    signal(SIGABRT, crash_handler);
    signal(SIGBUS, crash_handler);
    signal(SIGILL, crash_handler);
    load_config("/tmp/sd/openfw.conf");
    int opt;
    while ((opt = getopt(argc, argv, "f:b:w:h:p:")) != -1) {
        if (opt == 'f') g_fps = atoi(optarg);
        else if (opt == 'b') g_bitrate = atoi(optarg);
        else if (opt == 'w') g_width = atoi(optarg);
        else if (opt == 'h') g_height = atoi(optarg);
        else if (opt == 'p') g_port = atoi(optarg);
    }

    signal(SIGINT, sig_handler);
    signal(SIGTERM, sig_handler);
    signal(SIGUSR1, sig_snap_handler);
    signal(SIGUSR2, sig_night_handler);
    signal(SIGPIPE, SIG_IGN);

    FILE* pidf = fopen("/tmp/openfw_rtsp.pid", "w");
    if (pidf) { fprintf(pidf, "%d\n", getpid()); fclose(pidf); }

    printf("[openfw_rtsp] Init IMP %dx%d @ %dfps, %dkbps...\n", g_width, g_height, g_fps, g_bitrate);
    if (init_imp() < 0) {
        fprintf(stderr, "[openfw_rtsp] IMP init failed!\n");
        return 1;
    }

    if (init_audio() == 0) {
        g_audio_ok = true;
        printf("[openfw_rtsp] Audio AI enabled (PCMA 8000Hz mono).\n");
    } else {
        fprintf(stderr, "[openfw_rtsp] Audio AI init failed (video-only mode).\n");
    }

    OutPacketBuffer::maxSize = 300000;
    g_scheduler = BasicTaskScheduler::createNew();
    UsageEnvironment* env = BasicUsageEnvironment::createNew(*g_scheduler);
    g_trigger_id = g_scheduler->createEventTrigger(H264LiveSource::deliverFrame0);
    g_audio_trigger_id = g_scheduler->createEventTrigger(PcmaLiveSource::deliverFrame0);

    RTSPServer* rtspServer = RTSPServer::createNew(*env, g_port);
    if (!rtspServer) {
        fprintf(stderr, "[openfw_rtsp] Failed to bind RTSP port %d: %s\n", g_port, env->getResultMsg());
        deinit_audio();
        deinit_imp();
        return 1;
    }

    ServerMediaSession* sms = ServerMediaSession::createNew(*env, "ch0", "ch0", "OpenFW MC200 Live");
    sms->addSubsession(H264LiveSubsession::createNew(*env, True));
    if (g_audio_ok) {
        sms->addSubsession(PcmaLiveSubsession::createNew(*env, True));
    }
    rtspServer->addServerMediaSession(sms);

    char* url = rtspServer->rtspURL(sms);
    printf("[openfw_rtsp] Streaming on %s\n", url);
    fflush(stdout);
    delete[] url;

    pthread_t enc_tid, jpg_tid, aud_tid, sir_tid, ivs_tid;
    pthread_create(&enc_tid, nullptr, encoder_thread_fn, nullptr);
    pthread_create(&jpg_tid, nullptr, jpeg_thread_fn, nullptr);
    if (g_audio_ok) pthread_create(&aud_tid, nullptr, audio_thread_fn, nullptr);
    pthread_create(&sir_tid, nullptr, siren_thread_fn, nullptr);
    if (g_ivs_ok) pthread_create(&ivs_tid, nullptr, ivs_thread_fn, nullptr);

    g_scheduler->doEventLoop(&g_watch_loop);

    g_running = false;
    unlink("/tmp/openfw_siren_on");
    pthread_join(enc_tid, nullptr);
    pthread_join(jpg_tid, nullptr);
    if (g_audio_ok) pthread_join(aud_tid, nullptr);
    pthread_join(sir_tid, nullptr);
    if (g_ivs_ok) pthread_join(ivs_tid, nullptr);
    Medium::close(rtspServer);
    env->reclaim();
    delete g_scheduler;
    deinit_audio();
    deinit_imp();
    printf("[openfw_rtsp] Clean exit.\n");
    return 0;
}
