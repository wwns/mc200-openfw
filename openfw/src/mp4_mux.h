#ifndef OPENFW_MP4_MUX_H
#define OPENFW_MP4_MUX_H

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

typedef struct {
    uint32_t offset;
    uint32_t size;
    uint32_t dur;
    uint8_t is_idr;
} mp4_sample_t;

typedef struct {
    FILE *fp;
    char path[160];
    char tmp_path[176];
    uint16_t width;
    uint16_t height;
    uint32_t timescale;
    long mdat_off;
    uint64_t mdat_end;
    uint8_t sps[128];
    uint16_t sps_len;
    uint8_t pps[128];
    uint16_t pps_len;
    mp4_sample_t *samples;
    uint32_t count;
    uint32_t cap;
    uint64_t last_pts_us;
    int has_pts;
} mp4_mux_t;

static inline void mp4_w16(FILE *fp, uint16_t v) {
    uint8_t b[2] = { (uint8_t)(v >> 8), (uint8_t)(v & 0xFF) };
    fwrite(b, 1, 2, fp);
}

static inline void mp4_w32(FILE *fp, uint32_t v) {
    uint8_t b[4] = { (uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)(v & 0xFF) };
    fwrite(b, 1, 4, fp);
}

static inline void mp4_wtag(FILE *fp, const char *t) {
    fwrite(t, 1, 4, fp);
}

static inline long mp4_box_begin(FILE *fp, const char *tag) {
    long pos = ftell(fp);
    mp4_w32(fp, 0);
    mp4_wtag(fp, tag);
    return pos;
}

static inline void mp4_box_end(FILE *fp, long pos) {
    long end = ftell(fp);
    uint32_t sz = (uint32_t)(end - pos);
    fseek(fp, pos, SEEK_SET);
    mp4_w32(fp, sz);
    fseek(fp, end, SEEK_SET);
}

static inline mp4_mux_t *mp4_open(const char *path, uint16_t width, uint16_t height) {
    char tmp_path[176];
    const char *sl = strrchr(path, '/');
    if (sl) {
        size_t dlen = (size_t)(sl - path + 1);
        snprintf(tmp_path, sizeof(tmp_path), "%.*s.tmp_%s", (int)dlen, path, sl + 1);
    } else {
        snprintf(tmp_path, sizeof(tmp_path), ".tmp_%s", path);
    }
    FILE *fp = fopen(tmp_path, "wb");
    if (!fp) return NULL;
    mp4_mux_t *m = (mp4_mux_t *)calloc(1, sizeof(mp4_mux_t));
    if (!m) { fclose(fp); unlink(tmp_path); return NULL; }
    m->fp = fp;
    snprintf(m->path, sizeof(m->path), "%s", path);
    snprintf(m->tmp_path, sizeof(m->tmp_path), "%s", tmp_path);
    m->width = width ? width : 1920;
    m->height = height ? height : 1080;
    m->timescale = 90000;

    long ftyp = mp4_box_begin(fp, "ftyp");
    mp4_wtag(fp, "isom");
    mp4_w32(fp, 0x00000200);
    mp4_wtag(fp, "isom");
    mp4_wtag(fp, "iso2");
    mp4_wtag(fp, "avc1");
    mp4_wtag(fp, "mp41");
    mp4_box_end(fp, ftyp);

    m->mdat_off = mp4_box_begin(fp, "mdat");
    m->mdat_end = (uint64_t)ftell(fp);
    return m;
}

static inline void mp4_add_nalu(mp4_mux_t *m, const uint8_t *nal, uint32_t len, uint32_t *frame_bytes, uint8_t *is_idr) {
    if (!nal || len == 0) return;
    uint8_t nt = nal[0] & 0x1F;
    if (nt == 7) {
        if (len <= sizeof(m->sps)) { memcpy(m->sps, nal, len); m->sps_len = (uint16_t)len; }
        return;
    }
    if (nt == 8) {
        if (len <= sizeof(m->pps)) { memcpy(m->pps, nal, len); m->pps_len = (uint16_t)len; }
        return;
    }
    if (nt == 9) return;
    if (nt == 5) *is_idr = 1;
    mp4_w32(m->fp, len);
    fwrite(nal, 1, len, m->fp);
    *frame_bytes += 4 + len;
}

static inline void mp4_write_annexb_frame(mp4_mux_t *m, const uint8_t *buf, uint32_t len, uint64_t pts_us) {
    if (!m || !m->fp || !buf || len < 4) return;
    uint32_t frame_off = (uint32_t)ftell(m->fp);
    uint32_t frame_bytes = 0;
    uint8_t is_idr = 0;

    uint32_t i = 0;
    int prev_start = -1;
    while (i + 3 <= len) {
        int sc_len = 0;
        if (i + 4 <= len && buf[i] == 0 && buf[i + 1] == 0 && buf[i + 2] == 0 && buf[i + 3] == 1) sc_len = 4;
        else if (buf[i] == 0 && buf[i + 1] == 0 && buf[i + 2] == 1) sc_len = 3;
        if (sc_len > 0) {
            if (prev_start >= 0 && (uint32_t)prev_start < i) {
                mp4_add_nalu(m, buf + prev_start, i - (uint32_t)prev_start, &frame_bytes, &is_idr);
            }
            i += (uint32_t)sc_len;
            prev_start = (int)i;
            continue;
        }
        i++;
    }
    if (prev_start >= 0 && (uint32_t)prev_start < len) {
        mp4_add_nalu(m, buf + prev_start, len - (uint32_t)prev_start, &frame_bytes, &is_idr);
    }

    if (frame_bytes == 0) return;
    m->mdat_end = (uint64_t)ftell(m->fp);

    if (m->count >= m->cap) {
        uint32_t ncap = m->cap ? (m->cap * 2) : 512;
        mp4_sample_t *ns = (mp4_sample_t *)realloc(m->samples, (size_t)ncap * sizeof(mp4_sample_t));
        if (!ns) return;
        m->samples = ns;
        m->cap = ncap;
    }

    if (m->has_pts && m->count > 0 && pts_us > m->last_pts_us) {
        uint64_t d_us = pts_us - m->last_pts_us;
        uint32_t ticks = (uint32_t)((d_us * 90ULL) / 1000ULL);
        if (ticks < 900) ticks = 900;
        if (ticks > 90000) ticks = 90000;
        m->samples[m->count - 1].dur = ticks;
    }
    m->last_pts_us = pts_us;
    m->has_pts = 1;

    mp4_sample_t *s = &m->samples[m->count++];
    s->offset = frame_off;
    s->size = frame_bytes;
    s->dur = 3600; // default 25fps tick until next frame updates it
    s->is_idr = is_idr;
}

static inline void mp4_close(mp4_mux_t *m) {
    if (!m) return;
    FILE *fp = m->fp;
    if (!fp) { free(m->samples); free(m); return; }

    if (m->count == 0 || m->sps_len < 4 || m->pps_len == 0) {
        fclose(fp);
        unlink(m->tmp_path);
        free(m->samples);
        free(m);
        return;
    }

    uint32_t mdat_sz = (uint32_t)(m->mdat_end - (uint64_t)m->mdat_off);
    fseek(fp, m->mdat_off, SEEK_SET);
    mp4_w32(fp, mdat_sz);
    fseek(fp, (long)m->mdat_end, SEEK_SET);

    uint32_t total_dur = 0;
    uint32_t idr_cnt = 0;
    for (uint32_t i = 0; i < m->count; i++) {
        total_dur += m->samples[i].dur;
        if (m->samples[i].is_idr) idr_cnt++;
    }

    static const uint8_t identity_mat[36] = {
        0x00,0x01,0x00,0x00, 0,0,0,0, 0,0,0,0,
        0,0,0,0, 0x00,0x01,0x00,0x00, 0,0,0,0,
        0,0,0,0, 0,0,0,0, 0x40,0x00,0x00,0x00
    };

    long moov = mp4_box_begin(fp, "moov");

    // mvhd
    long mvhd = mp4_box_begin(fp, "mvhd");
    mp4_w32(fp, 0); // version/flags
    mp4_w32(fp, 0); mp4_w32(fp, 0); // ctime, mtime
    mp4_w32(fp, m->timescale);
    mp4_w32(fp, total_dur);
    mp4_w32(fp, 0x00010000); // rate 1.0
    mp4_w16(fp, 0x0100);     // volume 1.0
    mp4_w16(fp, 0);
    mp4_w32(fp, 0); mp4_w32(fp, 0);
    fwrite(identity_mat, 1, 36, fp);
    for (int i = 0; i < 6; i++) mp4_w32(fp, 0);
    mp4_w32(fp, 2); // next_track_id
    mp4_box_end(fp, mvhd);

    // trak
    long trak = mp4_box_begin(fp, "trak");

    // tkhd
    long tkhd = mp4_box_begin(fp, "tkhd");
    mp4_w32(fp, 0x00000003); // enabled | in_movie
    mp4_w32(fp, 0); mp4_w32(fp, 0);
    mp4_w32(fp, 1); // track_id
    mp4_w32(fp, 0);
    mp4_w32(fp, total_dur);
    mp4_w32(fp, 0); mp4_w32(fp, 0);
    mp4_w16(fp, 0); mp4_w16(fp, 0); mp4_w16(fp, 0); mp4_w16(fp, 0);
    fwrite(identity_mat, 1, 36, fp);
    mp4_w32(fp, (uint32_t)m->width << 16);
    mp4_w32(fp, (uint32_t)m->height << 16);
    mp4_box_end(fp, tkhd);

    // mdia
    long mdia = mp4_box_begin(fp, "mdia");
    long mdhd = mp4_box_begin(fp, "mdhd");
    mp4_w32(fp, 0);
    mp4_w32(fp, 0); mp4_w32(fp, 0);
    mp4_w32(fp, m->timescale);
    mp4_w32(fp, total_dur);
    mp4_w16(fp, 0x55C4); // und
    mp4_w16(fp, 0);
    mp4_box_end(fp, mdhd);

    long hdlr = mp4_box_begin(fp, "hdlr");
    mp4_w32(fp, 0);
    mp4_w32(fp, 0);
    mp4_wtag(fp, "vide");
    mp4_w32(fp, 0); mp4_w32(fp, 0); mp4_w32(fp, 0);
    fwrite("VideoHandler\0", 1, 13, fp);
    mp4_box_end(fp, hdlr);

    long minf = mp4_box_begin(fp, "minf");
    long vmhd = mp4_box_begin(fp, "vmhd");
    mp4_w32(fp, 1);
    mp4_w16(fp, 0); mp4_w16(fp, 0); mp4_w16(fp, 0); mp4_w16(fp, 0);
    mp4_box_end(fp, vmhd);

    long dinf = mp4_box_begin(fp, "dinf");
    long dref = mp4_box_begin(fp, "dref");
    mp4_w32(fp, 0);
    mp4_w32(fp, 1);
    long url = mp4_box_begin(fp, "url ");
    mp4_w32(fp, 1);
    mp4_box_end(fp, url);
    mp4_box_end(fp, dref);
    mp4_box_end(fp, dinf);

    long stbl = mp4_box_begin(fp, "stbl");

    // stsd -> avc1 -> avcC
    long stsd = mp4_box_begin(fp, "stsd");
    mp4_w32(fp, 0);
    mp4_w32(fp, 1);
    long avc1 = mp4_box_begin(fp, "avc1");
    for (int i = 0; i < 6; i++) { uint8_t z = 0; fwrite(&z, 1, 1, fp); }
    mp4_w16(fp, 1); // data_reference_index
    mp4_w16(fp, 0); mp4_w16(fp, 0);
    mp4_w32(fp, 0); mp4_w32(fp, 0); mp4_w32(fp, 0);
    mp4_w16(fp, m->width);
    mp4_w16(fp, m->height);
    mp4_w32(fp, 0x00480000); // 72 dpi
    mp4_w32(fp, 0x00480000);
    mp4_w32(fp, 0);
    mp4_w16(fp, 1);
    uint8_t compname[32] = {0};
    fwrite(compname, 1, 32, fp);
    mp4_w16(fp, 0x0018); // depth 24
    mp4_w16(fp, 0xFFFF);

    long avcc = mp4_box_begin(fp, "avcC");
    uint8_t cfg[7] = { 1, m->sps[1], m->sps[2], m->sps[3], 0xFF, 0xE1 };
    fwrite(cfg, 1, 6, fp);
    mp4_w16(fp, m->sps_len);
    fwrite(m->sps, 1, m->sps_len, fp);
    uint8_t num_pps = 1;
    fwrite(&num_pps, 1, 1, fp);
    mp4_w16(fp, m->pps_len);
    fwrite(m->pps, 1, m->pps_len, fp);
    if (m->sps[1] == 100 || m->sps[1] == 110 || m->sps[1] == 122 || m->sps[1] == 144) {
        uint8_t ext[4] = { 0xFD, 0xF8, 0xF8, 0x00 };
        fwrite(ext, 1, 4, fp);
    }
    mp4_box_end(fp, avcc);
    mp4_box_end(fp, avc1);
    mp4_box_end(fp, stsd);

    // stts (run-length)
    long stts = mp4_box_begin(fp, "stts");
    mp4_w32(fp, 0);
    long stts_cnt_pos = ftell(fp);
    mp4_w32(fp, 0);
    uint32_t stts_entries = 0, run_cnt = 0, run_dur = m->samples[0].dur;
    for (uint32_t i = 0; i < m->count; i++) {
        if (m->samples[i].dur == run_dur) {
            run_cnt++;
        } else {
            mp4_w32(fp, run_cnt);
            mp4_w32(fp, run_dur);
            stts_entries++;
            run_dur = m->samples[i].dur;
            run_cnt = 1;
        }
    }
    if (run_cnt > 0) {
        mp4_w32(fp, run_cnt);
        mp4_w32(fp, run_dur);
        stts_entries++;
    }
    long stts_end = ftell(fp);
    fseek(fp, stts_cnt_pos, SEEK_SET);
    mp4_w32(fp, stts_entries);
    fseek(fp, stts_end, SEEK_SET);
    mp4_box_end(fp, stts);

    // stss (sync samples)
    if (idr_cnt > 0) {
        long stss = mp4_box_begin(fp, "stss");
        mp4_w32(fp, 0);
        mp4_w32(fp, idr_cnt);
        for (uint32_t i = 0; i < m->count; i++) {
            if (m->samples[i].is_idr) mp4_w32(fp, i + 1);
        }
        mp4_box_end(fp, stss);
    }

    // stsc (1 sample per chunk)
    long stsc = mp4_box_begin(fp, "stsc");
    mp4_w32(fp, 0);
    mp4_w32(fp, 1);
    mp4_w32(fp, 1);
    mp4_w32(fp, 1);
    mp4_w32(fp, 1);
    mp4_box_end(fp, stsc);

    // stsz
    long stsz = mp4_box_begin(fp, "stsz");
    mp4_w32(fp, 0);
    mp4_w32(fp, 0);
    mp4_w32(fp, m->count);
    for (uint32_t i = 0; i < m->count; i++) mp4_w32(fp, m->samples[i].size);
    mp4_box_end(fp, stsz);

    // stco
    long stco = mp4_box_begin(fp, "stco");
    mp4_w32(fp, 0);
    mp4_w32(fp, m->count);
    for (uint32_t i = 0; i < m->count; i++) mp4_w32(fp, m->samples[i].offset);
    mp4_box_end(fp, stco);

    mp4_box_end(fp, stbl);
    mp4_box_end(fp, minf);
    mp4_box_end(fp, mdia);
    mp4_box_end(fp, trak);
    mp4_box_end(fp, moov);

    fflush(fp);
    fclose(fp);
    rename(m->tmp_path, m->path);
    free(m->samples);
    free(m);
}

#endif
