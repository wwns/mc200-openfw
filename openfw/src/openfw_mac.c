/*
 * Read factory MAC from /dev/mtdblock1 (or /dev/mtd1) and apply to wlan0 via ioctl.
 */
#include <ctype.h>
#include <fcntl.h>
#include <net/if.h>
#include <net/if_arp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

static int hexval(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

int main(int argc, char **argv) {
    const char *ifname = (argc > 1) ? argv[1] : "wlan0";
    const char *devs[2] = { "/dev/mtdblock1", "/dev/mtd1" };
    unsigned char buf[10240];
    ssize_t n = 0;

    for (int i = 0; i < 2; ++i) {
        int fd = open(devs[i], O_RDONLY);
        if (fd >= 0) {
            n = read(fd, buf, sizeof(buf) - 1);
            close(fd);
            if (n > 0) break;
        }
    }
    if (n <= 0) {
        fprintf(stderr, "openfw_mac: cannot read mtd1\n");
        return 1;
    }
    buf[n] = '\0';

    /* Search binary-safe across NUL bytes for "mac":" */
    const char *needle = "\"mac\":\"";
    size_t nlen = strlen(needle);
    const char *found = NULL;
    for (ssize_t i = 0; i + (ssize_t)nlen + 17 <= n; ++i) {
        if (memcmp(buf + i, needle, nlen) == 0) {
            found = (const char *)(buf + i + nlen);
            break;
        }
    }
    if (!found) {
        fprintf(stderr, "openfw_mac: mac key not found in mtd1\n");
        return 1;
    }

    unsigned char mac[6];
    for (int i = 0; i < 6; ++i) {
        int h = hexval(found[i * 3]);
        int l = hexval(found[i * 3 + 1]);
        if (h < 0 || l < 0) {
            fprintf(stderr, "openfw_mac: invalid mac format\n");
            return 1;
        }
        mac[i] = (unsigned char)((h << 4) | l);
    }

    int s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s < 0) return 1;
    struct ifreq ifr;
    memset(&ifr, 0, sizeof(ifr));
    snprintf(ifr.ifr_name, IFNAMSIZ, "%s", ifname);

    if (ioctl(s, SIOCGIFFLAGS, &ifr) == 0 && (ifr.ifr_flags & IFF_UP)) {
        ifr.ifr_flags &= ~IFF_UP;
        ioctl(s, SIOCSIFFLAGS, &ifr);
    }

    memset(&ifr, 0, sizeof(ifr));
    snprintf(ifr.ifr_name, IFNAMSIZ, "%s", ifname);
    ifr.ifr_hwaddr.sa_family = ARPHRD_ETHER;
    memcpy(ifr.ifr_hwaddr.sa_data, mac, 6);
    if (ioctl(s, SIOCSIFHWADDR, &ifr) < 0) {
        perror("SIOCSIFHWADDR");
        close(s);
        return 1;
    }

    printf("[openfw_mac] %s -> %02x:%02x:%02x:%02x:%02x:%02x\n",
           ifname, mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    close(s);
    return 0;
}
