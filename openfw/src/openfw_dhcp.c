#include <arpa/inet.h>
#include <errno.h>
#include <net/if.h>
#include <net/route.h>
#include <netinet/in.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#define DHCP_CLIENT_PORT 68
#define DHCP_SERVER_PORT 67
#define DHCP_MAGIC 0x63825363U

#define DHCPDISCOVER 1
#define DHCPOFFER    2
#define DHCPREQUEST  3
#define DHCPACK      5

struct __attribute__((packed)) dhcp_pkt {
    uint8_t  op;
    uint8_t  htype;
    uint8_t  hlen;
    uint8_t  hops;
    uint32_t xid;
    uint16_t secs;
    uint16_t flags;
    uint32_t ciaddr;
    uint32_t yiaddr;
    uint32_t siaddr;
    uint32_t giaddr;
    uint8_t  chaddr[16];
    uint8_t  sname[64];
    uint8_t  file[128];
    uint32_t magic;
    uint8_t  options[312];
};

static int get_mac(const char *ifname, uint8_t mac[6]) {
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) return -1;
    struct ifreq ifr;
    memset(&ifr, 0, sizeof(ifr));
    snprintf(ifr.ifr_name, IFNAMSIZ, "%s", ifname);
    int rc = ioctl(fd, SIOCGIFHWADDR, &ifr);
    close(fd);
    if (rc < 0) return -1;
    memcpy(mac, ifr.ifr_hwaddr.sa_data, 6);
    return 0;
}

static int apply_net(const char *ifname, uint32_t ip, uint32_t mask, uint32_t gw, uint32_t dns) {
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) return -1;
    struct ifreq ifr;
    memset(&ifr, 0, sizeof(ifr));
    snprintf(ifr.ifr_name, IFNAMSIZ, "%s", ifname);

    struct sockaddr_in *sin = (struct sockaddr_in *)&ifr.ifr_addr;
    sin->sin_family = AF_INET;
    sin->sin_addr.s_addr = ip;
    if (ioctl(fd, SIOCSIFADDR, &ifr) < 0) { close(fd); return -1; }

    sin->sin_addr.s_addr = mask ? mask : htonl(0xFFFFFF00U);
    if (ioctl(fd, SIOCSIFNETMASK, &ifr) < 0) { close(fd); return -1; }

    if (ioctl(fd, SIOCGIFFLAGS, &ifr) == 0) {
        ifr.ifr_flags |= IFF_UP | IFF_RUNNING;
        ioctl(fd, SIOCSIFFLAGS, &ifr);
    }

    if (gw) {
        struct rtentry rt;
        memset(&rt, 0, sizeof(rt));
        ((struct sockaddr_in *)&rt.rt_dst)->sin_family = AF_INET;
        ((struct sockaddr_in *)&rt.rt_genmask)->sin_family = AF_INET;
        ((struct sockaddr_in *)&rt.rt_gateway)->sin_family = AF_INET;
        ((struct sockaddr_in *)&rt.rt_gateway)->sin_addr.s_addr = gw;
        rt.rt_flags = RTF_UP | RTF_GATEWAY;
        rt.rt_dev = (char *)ifname;
        ioctl(fd, SIOCADDRT, &rt);
    }
    close(fd);

    FILE *rf = fopen("/tmp/etc/resolv.conf", "w");
    if (!rf) rf = fopen("/etc/resolv.conf", "w");
    if (rf) {
        if (dns) {
            struct in_addr da = { dns };
            fprintf(rf, "nameserver %s\n", inet_ntoa(da));
        } else if (gw) {
            struct in_addr ga = { gw };
            fprintf(rf, "nameserver %s\n", inet_ntoa(ga));
        }
        fprintf(rf, "nameserver 1.1.1.1\nnameserver 8.8.8.8\n");
        fclose(rf);
    }
    return 0;
}

static void parse_opts(const uint8_t *opts, size_t len, uint8_t *msg_type,
                       uint32_t *srv_id, uint32_t *mask, uint32_t *gw, uint32_t *dns) {
    size_t i = 0;
    while (i < len) {
        uint8_t code = opts[i++];
        if (code == 0) continue;
        if (code == 255) break;
        if (i >= len) break;
        uint8_t olen = opts[i++];
        if (i + olen > len) break;
        if (code == 53 && olen >= 1) *msg_type = opts[i];
        else if (code == 54 && olen >= 4) memcpy(srv_id, &opts[i], 4);
        else if (code == 1 && olen >= 4) memcpy(mask, &opts[i], 4);
        else if (code == 3 && olen >= 4) memcpy(gw, &opts[i], 4);
        else if (code == 6 && olen >= 4) memcpy(dns, &opts[i], 4);
        i += olen;
    }
}

int main(int argc, char **argv) {
    const char *ifname = (argc >= 2) ? argv[1] : "wlan0";
    uint8_t mac[6];
    if (get_mac(ifname, mac) < 0) {
        perror("get_mac");
        return 1;
    }

    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) { perror("socket"); return 1; }

    int yes = 1;
    setsockopt(fd, SOL_SOCKET, SO_BROADCAST, &yes, sizeof(yes));
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
    setsockopt(fd, SOL_SOCKET, SO_BINDTODEVICE, ifname, (socklen_t)strlen(ifname) + 1);
    struct timeval tv = {2, 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    struct sockaddr_in bind_addr;
    memset(&bind_addr, 0, sizeof(bind_addr));
    bind_addr.sin_family = AF_INET;
    bind_addr.sin_port = htons(DHCP_CLIENT_PORT);
    bind_addr.sin_addr.s_addr = INADDR_ANY;
    if (bind(fd, (struct sockaddr *)&bind_addr, sizeof(bind_addr)) < 0) {
        perror("bind");
        close(fd);
        return 1;
    }

    struct sockaddr_in dst_addr;
    memset(&dst_addr, 0, sizeof(dst_addr));
    dst_addr.sin_family = AF_INET;
    dst_addr.sin_port = htons(DHCP_SERVER_PORT);
    dst_addr.sin_addr.s_addr = INADDR_BROADCAST;

    srand((unsigned)(time(NULL) ^ getpid()));
    uint32_t xid = ((uint32_t)rand() << 16) ^ (uint32_t)rand();

    uint32_t offered_ip = 0, srv_id = 0, mask = 0, gw = 0, dns = 0;
    for (int attempt = 0; attempt < 5 && !offered_ip; ++attempt) {
        struct dhcp_pkt pkt;
        memset(&pkt, 0, sizeof(pkt));
        pkt.op = 1;
        pkt.htype = 1;
        pkt.hlen = 6;
        pkt.xid = xid;
        pkt.flags = htons(0x8000);
        memcpy(pkt.chaddr, mac, 6);
        pkt.magic = htonl(DHCP_MAGIC);
        size_t o = 0;
        pkt.options[o++] = 53; pkt.options[o++] = 1; pkt.options[o++] = DHCPDISCOVER;
        pkt.options[o++] = 55; pkt.options[o++] = 3; pkt.options[o++] = 1; pkt.options[o++] = 3; pkt.options[o++] = 6;
        pkt.options[o++] = 255;

        sendto(fd, &pkt, sizeof(pkt) - sizeof(pkt.options) + o, 0, (struct sockaddr *)&dst_addr, sizeof(dst_addr));

        struct dhcp_pkt rx;
        ssize_t n = recvfrom(fd, &rx, sizeof(rx), 0, NULL, NULL);
        if (n >= (ssize_t)(sizeof(rx) - sizeof(rx.options)) && rx.op == 2 && rx.xid == xid && ntohl(rx.magic) == DHCP_MAGIC) {
            uint8_t mtype = 0;
            size_t olen = (size_t)n - (sizeof(rx) - sizeof(rx.options));
            parse_opts(rx.options, olen, &mtype, &srv_id, &mask, &gw, &dns);
            if (mtype == DHCPOFFER && rx.yiaddr != 0) {
                offered_ip = rx.yiaddr;
                break;
            }
        }
    }

    if (!offered_ip) {
        fprintf(stderr, "[openfw_dhcp] No DHCPOFFER on %s\n", ifname);
        close(fd);
        return 1;
    }

    uint32_t ack_ip = 0;
    for (int attempt = 0; attempt < 4 && !ack_ip; ++attempt) {
        struct dhcp_pkt pkt;
        memset(&pkt, 0, sizeof(pkt));
        pkt.op = 1;
        pkt.htype = 1;
        pkt.hlen = 6;
        pkt.xid = xid;
        pkt.flags = htons(0x8000);
        memcpy(pkt.chaddr, mac, 6);
        pkt.magic = htonl(DHCP_MAGIC);
        size_t o = 0;
        pkt.options[o++] = 53; pkt.options[o++] = 1; pkt.options[o++] = DHCPREQUEST;
        pkt.options[o++] = 50; pkt.options[o++] = 4; memcpy(&pkt.options[o], &offered_ip, 4); o += 4;
        if (srv_id) {
            pkt.options[o++] = 54; pkt.options[o++] = 4; memcpy(&pkt.options[o], &srv_id, 4); o += 4;
        }
        pkt.options[o++] = 55; pkt.options[o++] = 3; pkt.options[o++] = 1; pkt.options[o++] = 3; pkt.options[o++] = 6;
        pkt.options[o++] = 255;

        sendto(fd, &pkt, sizeof(pkt) - sizeof(pkt.options) + o, 0, (struct sockaddr *)&dst_addr, sizeof(dst_addr));

        struct dhcp_pkt rx;
        ssize_t n = recvfrom(fd, &rx, sizeof(rx), 0, NULL, NULL);
        if (n >= (ssize_t)(sizeof(rx) - sizeof(rx.options)) && rx.op == 2 && rx.xid == xid && ntohl(rx.magic) == DHCP_MAGIC) {
            uint8_t mtype = 0;
            size_t olen = (size_t)n - (sizeof(rx) - sizeof(rx.options));
            parse_opts(rx.options, olen, &mtype, &srv_id, &mask, &gw, &dns);
            if (mtype == DHCPACK && rx.yiaddr != 0) {
                ack_ip = rx.yiaddr;
                break;
            }
        }
    }
    close(fd);

    if (!ack_ip) {
        fprintf(stderr, "[openfw_dhcp] No DHCPACK on %s\n", ifname);
        return 1;
    }

    if (apply_net(ifname, ack_ip, mask, gw, dns) < 0) {
        perror("apply_net");
        return 1;
    }

    struct in_addr ia = { ack_ip };
    printf("[openfw_dhcp] %s -> %s\n", ifname, inet_ntoa(ia));
    return 0;
}
