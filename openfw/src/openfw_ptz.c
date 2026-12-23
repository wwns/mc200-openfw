#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/ioctl.h>

#define TMI_CAP_IOCTL    0x4018de00
#define TMI_STATUS_IOCTL 0x4018de01
#define TMI_LIMIT_IOCTL  0x8018de02
#define TMI_CMD_IOCTL    0x8018de03
#define TMI_ESTOP        0x2000de04

struct tmi_motor_cap {
    int16_t  angle_range;   // offset 0: 340 (Pan), 70 (Tilt)
    uint16_t max_speed;     // offset 2: 440
    int32_t  total_steps;   // offset 4: 247580 (Pan), 50972 (Tilt)
    int32_t  phy_min_steps; // offset 8: 0
    int32_t  phy_max_steps; // offset 12: 247580 / 50972
    int16_t  end_angle;     // offset 16: 340 / -15
    int8_t   forward_dir;   // offset 18: -1 (Pan), +1 (Tilt)
    uint8_t  pad;           // offset 19
    uint32_t motor_id;      // offset 20 (input)
};

struct tmi_motor_limit {
    int32_t  min_steps;     // offset 0: in microsteps!
    int32_t  max_steps;     // offset 4: in microsteps!
    uint32_t pad[3];        // offset 8..19
    uint32_t motor_id;      // offset 20
};

struct tmi_motor_cmd {
    uint32_t cmd;           // offset 0: 0=cont, 1=abs, 2=rel, 3=stop, 4=cali, 5=quick_cali
    uint32_t flags;         // offset 4: bit0=wait
    uint16_t speed;         // offset 8: abs(speed) (1..440)
    uint16_t pad1;          // offset 10
    int32_t  delta_or_dir;  // offset 12: dir (+1/-1) for cont/cali, STEPS for abs/rel
    uint32_t val4;          // offset 16
    uint32_t motor_id;      // offset 20: 0=Pan(X), 1=Tilt(Y)
};

struct tmi_motor_status {
    int32_t  cur_steps;     // offset 0: in microsteps!
    uint16_t cur_speed;     // offset 4
    uint8_t  is_moving;     // offset 6
    uint8_t  is_cali;       // offset 7
    int8_t   dir;           // offset 8
    uint8_t  pad[11];       // offset 9..19
    uint32_t motor_id;      // offset 20
};

static int get_cap(int fd, uint32_t motor_id, struct tmi_motor_cap *cap) {
    memset(cap, 0, sizeof(*cap));
    cap->motor_id = motor_id;
    return ioctl(fd, TMI_CAP_IOCTL, cap);
}

int main(int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "Usage:\n  %s init\n  %s center\n  %s step <0|1> <1|-1> [ms] [speed]\n  %s cont <0|1> <1|-1> [speed]\n  %s rel <0|1> <deg> [speed]\n  %s status [0|1]\n  %s stop <0|1>\n  %s estop\n",
                argv[0], argv[0], argv[0], argv[0], argv[0], argv[0], argv[0], argv[0]);
        return 1;
    }
    int fd = open("/dev/tmi8150b", O_RDWR);
    if (fd < 0) { perror("open /dev/tmi8150b"); return 1; }

    struct tmi_motor_cmd msg;
    memset(&msg, 0, sizeof(msg));

    if (strcmp(argv[1], "step") == 0 && argc >= 4) {
        uint32_t mid = (uint32_t)atoi(argv[2]);
        int8_t dir = (atoi(argv[3]) >= 1) ? 1 : -1;
        int ms = (argc >= 5) ? atoi(argv[4]) : 400;
        uint16_t spd = (argc >= 6) ? (uint16_t)atoi(argv[5]) : 440;
        if (ms < 50) ms = 50;
        if (ms > 5000) ms = 5000;

        msg.cmd = 0;
        msg.motor_id = mid;
        msg.delta_or_dir = dir;
        msg.speed = spd;
        if (ioctl(fd, TMI_CMD_IOCTL, &msg) < 0) { perror("ioctl cont"); close(fd); return 1; }
        usleep((useconds_t)ms * 1000);
        memset(&msg, 0, sizeof(msg));
        msg.cmd = 3;
        msg.motor_id = mid;
        ioctl(fd, TMI_CMD_IOCTL, &msg);
        ioctl(fd, TMI_ESTOP, 0);
        printf("PTZ step motor=%u dir=%d ms=%d OK\n", mid, dir, ms);
    } else if (strcmp(argv[1], "cont") == 0 && argc >= 4) {
        msg.cmd = 0;
        msg.motor_id = (uint32_t)atoi(argv[2]);
        msg.delta_or_dir = (atoi(argv[3]) >= 1) ? 1 : -1;
        msg.speed = (argc >= 5) ? (uint16_t)atoi(argv[4]) : 440;
        if (ioctl(fd, TMI_CMD_IOCTL, &msg) < 0) { perror("ioctl cont"); close(fd); return 1; }
        printf("PTZ cont motor=%u dir=%d speed=%u OK\n", msg.motor_id, msg.delta_or_dir, msg.speed);
    } else if (strcmp(argv[1], "rel") == 0 && argc >= 4) {
        uint32_t mid = (uint32_t)atoi(argv[2]);
        int deg = atoi(argv[3]);
        struct tmi_motor_cap cap;
        if (get_cap(fd, mid, &cap) < 0) { perror("ioctl cap"); close(fd); return 1; }
        int32_t steps = (cap.angle_range > 0) ? (int32_t)((int64_t)deg * cap.total_steps / cap.angle_range) : deg;
        msg.cmd = 2;
        msg.flags = 1;
        msg.motor_id = mid;
        msg.delta_or_dir = steps;
        msg.speed = (argc >= 5) ? (uint16_t)atoi(argv[4]) : cap.max_speed;
        if (ioctl(fd, TMI_CMD_IOCTL, &msg) < 0) { perror("ioctl rel"); close(fd); return 1; }
        printf("PTZ rel motor=%u deg=%d steps=%d speed=%u OK\n", mid, deg, steps, msg.speed);
    } else if (strcmp(argv[1], "status") == 0) {
        for (uint32_t m = 0; m < 2; ++m) {
            if (argc >= 3 && (uint32_t)atoi(argv[2]) != m) continue;
            struct tmi_motor_cap cap;
            struct tmi_motor_status st;
            if (get_cap(fd, m, &cap) < 0) { perror("ioctl cap"); close(fd); return 1; }
            memset(&st, 0, sizeof(st));
            st.motor_id = m;
            if (ioctl(fd, TMI_STATUS_IOCTL, &st) < 0) { perror("ioctl status"); close(fd); return 1; }
            int deg = (cap.total_steps > 0) ? (int)((int64_t)st.cur_steps * cap.angle_range / cap.total_steps) : 0;
            printf("motor=%u steps=%d/%d deg=%d/%d speed=%u moving=%u cali=%u dir=%d fwd=%d\n",
                   m, st.cur_steps, cap.total_steps, deg, cap.angle_range,
                   st.cur_speed, st.is_moving, st.is_cali, st.dir, cap.forward_dir);
        }
    } else if (strcmp(argv[1], "stop") == 0) {
        msg.cmd = 3;
        msg.motor_id = (argc >= 3) ? (uint32_t)atoi(argv[2]) : 0;
        if (ioctl(fd, TMI_CMD_IOCTL, &msg) < 0) { perror("ioctl stop"); close(fd); return 1; }
        printf("PTZ stop motor=%u OK\n", msg.motor_id);
    } else if (strcmp(argv[1], "init") == 0) {
        for (uint32_t m = 0; m < 2; ++m) {
            struct tmi_motor_cap cap;
            if (get_cap(fd, m, &cap) < 0) { perror("ioctl cap"); close(fd); return 1; }
            struct tmi_motor_limit lim;
            memset(&lim, 0, sizeof(lim));
            lim.motor_id = m;
            lim.min_steps = 0;
            lim.max_steps = cap.total_steps;
            if (ioctl(fd, TMI_LIMIT_IOCTL, &lim) < 0) { perror("ioctl limit"); close(fd); return 1; }
            memset(&msg, 0, sizeof(msg));
            msg.cmd = 5; // quick_cali (exact stock startup)
            msg.flags = 1; // wait
            msg.motor_id = m;
            msg.delta_or_dir = -cap.forward_dir; // +1 Pan, -1 Tilt
            msg.speed = cap.max_speed;
            printf("PTZ quick_cali motor=%u total_steps=%d dir=%d speed=%u ...\n",
                   m, cap.total_steps, msg.delta_or_dir, msg.speed);
            fflush(stdout);
            if (ioctl(fd, TMI_CMD_IOCTL, &msg) < 0) { perror("ioctl quick_cali"); close(fd); return 1; }
            printf("PTZ motor=%u quick_cali done\n", m);
        }
    } else if (strcmp(argv[1], "center") == 0) {
        /* Stock factory-center angles from oem.config:
         *   Pan  (m=0): x_factory_angle=162 in 0..340 (ref=340, fwd=-1 -> 178 deg from endstop)
         *   Tilt (m=1): y_factory_angle=0   in -15..55 (ref=-15, fwd=1 -> 15 deg from endstop)
         */
        static const int32_t factory_offset_deg[2] = { 178, 15 };
        for (uint32_t m = 0; m < 2; ++m) {
            struct tmi_motor_cap cap;
            if (get_cap(fd, m, &cap) < 0) { perror("ioctl cap"); close(fd); return 1; }
            int32_t target = (cap.angle_range > 0)
                ? (int32_t)(((int64_t)cap.total_steps * factory_offset_deg[m]) / cap.angle_range)
                : (cap.total_steps / 2);
            memset(&msg, 0, sizeof(msg));
            msg.cmd = 1; // abs_move
            msg.flags = 1; // wait
            msg.motor_id = m;
            msg.delta_or_dir = target;
            msg.speed = cap.max_speed;
            if (ioctl(fd, TMI_CMD_IOCTL, &msg) < 0) { perror("ioctl center"); close(fd); return 1; }
            printf("PTZ center motor=%u target_steps=%d/%d OK\n", m, target, cap.total_steps);
        }
    } else if (strcmp(argv[1], "cali") == 0) {
        uint32_t mid = (argc >= 3) ? (uint32_t)atoi(argv[2]) : 0;
        struct tmi_motor_cap cap;
        if (get_cap(fd, mid, &cap) < 0) { perror("ioctl cap"); close(fd); return 1; }
        msg.cmd = 4;
        msg.flags = 1;
        msg.motor_id = mid;
        msg.delta_or_dir = -cap.forward_dir;
        msg.speed = (argc >= 4) ? (uint16_t)atoi(argv[3]) : cap.max_speed;
        if (ioctl(fd, TMI_CMD_IOCTL, &msg) < 0) { perror("ioctl cali"); close(fd); return 1; }
        printf("PTZ cali motor=%u speed=%u OK\n", msg.motor_id, msg.speed);
    } else if (strcmp(argv[1], "estop") == 0) {
        ioctl(fd, TMI_ESTOP, 0);
        printf("PTZ estop OK\n");
    } else {
        fprintf(stderr, "Unknown command\n");
        close(fd); return 1;
    }
    close(fd);
    return 0;
}
