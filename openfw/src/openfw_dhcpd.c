/*
 * Minimal DHCPv4 server for OpenFW SoftAP rescue mode (wlan1, 192.168.4.1).
 * Usage: openfw_dhcpd [ifname] [server_ip]
 */
#include <arpa/inet.h>
#include <errno.h>
#include <net/if.h>
#include <netinet/in.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define DHCP_SERVER_PORT 67
#define DHCP_CLIENT_PORT 68
#define DHCP_MAGIC       0x63825363U

#define DHCPDISCOVER 1
#define DHCPOFFER    2
#define DHCPREQUEST  3
#define DHCPACK      5
#define DHCPRELEASE  7

#define MAX_LEASES   16
#define POOL_START   100
#define POOL_END     150
#define LEASE_SECS   3600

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

struct lease_entry {
    uint8_t  mac[6];
    uint8_t  octet;
    time_t   expires;
};

static struct lease_entry g_leases[MAX_LEASES];

static uint32_t assign_ip(const uint8_t mac[6], uint32_t base_net) {
    time_t now = time(NULL);
    int free_idx = -1;
    for (int i = 0; i < MAX_LEASES; ++i) {
        if (g_leases[i].octet != 0 && memcmp(g_leases[i].mac, mac, 6) == 0) {
            g_leases[i].expires = now + LEASE_SECS;
            return htonl(ntohl(base_net) | g_leases[i].octet);
        }
        if (free_idx < 0 && (g_leases[i].octet == 0 || g_leases[i].expires < now)) {
            free_idx = i;
        }
    }
    if (free_idx < 0) free_idx = 0;
    uint8_t oct = (uint8_t)(POOL_START + (free_idx % (POOL_END - POOL_START + 1)));
    memcpy(g_leases[free_idx].mac, mac, 6);
    g_leases[free_idx].octet = oct;
    g_leases[free_idx].expires = now + LEASE_SECS;
    return htonl(ntohl(base_net) | oct);
}

static int parse_msg_type(const uint8_t *opts, size_t len, uint8_t *type_out) {
    size_t i = 0;
    *type_out = 0;
    while (i < len) {
        uint8_t tag = opts[i++];
        if (tag == 0) continue;
        if (tag == 255) break;
        if (i >= len) break;
        uint8_t olen = opts[i++];
        if (i + olen > len) break;
        if (tag == 53 && olen >= 1) *type_out = opts[i];
        i += olen;
    }
    return (*type_out != 0) ? 0 : -1;
}

static size_t build_reply(struct dhcp_pkt *rep, const struct dhcp_pkt *req,
                          uint8_t msg_type, uint32_t yiaddr, uint32_t srv_ip) {
    memset(rep, 0, sizeof(*rep));
    rep->op = 2; /* BOOTREPLY */
    rep->htype = 1;
    rep->hlen = 6;
    rep->xid = req->xid;
    rep->flags = req->flags;
    rep->yiaddr = yiaddr;
    rep->siaddr = srv_ip;
    memcpy(rep->chaddr, req->chaddr, 16);
    rep->magic = htonl(DHCP_MAGIC);

    uint8_t *o = rep->options;
    uint32_t mask = htonl(0xFFFFFF00U);
    uint32_t lease = htonl(LEASE_SECS);

    *o++ = 53; *o++ = 1; *o++ = msg_type;
    *o++ = 54; *o++ = 4; memcpy(o, &srv_ip, 4); o += 4;
    *o++ = 51; *o++ = 4; memcpy(o, &lease, 4); o += 4;
    *o++ = 1;  *o++ = 4; memcpy(o, &mask, 4); o += 4;
    *o++ = 3;  *o++ = 4; memcpy(o, &srv_ip, 4); o += 4;
    *o++ = 6;  *o++ = 4; memcpy(o, &srv_ip, 4); o += 4;
    *o++ = 255;

    return (size_t)((uint8_t *)o - (uint8_t *)rep);
}

int main(int argc, char **argv) {
    const char *ifname = (argc > 1) ? argv[1] : "wlan1";
    const char *srv_str = (argc > 2) ? argv[2] : "192.168.4.1";

    struct in_addr srv_addr;
    if (inet_aton(srv_str, &srv_addr) == 0) {
        fprintf(stderr, "Bad server IP: %s\n", srv_str);
        return 1;
    }
    uint32_t srv_ip = srv_addr.s_addr;
    uint32_t base_net = htonl(ntohl(srv_ip) & 0xFFFFFF00U);

    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) {
        perror("socket");
        return 1;
    }

    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    setsockopt(fd, SOL_SOCKET, SO_BROADCAST, &one, sizeof(one));

    struct ifreq ifr;
    memset(&ifr, 0, sizeof(ifr));
    snprintf(ifr.ifr_name, IFNAMSIZ, "%s", ifname);
    if (setsockopt(fd, SOL_SOCKET, SO_BINDTODEVICE, &ifr, sizeof(ifr)) < 0) {
        perror("SO_BINDTODEVICE");
    }

    struct sockaddr_in bind_addr;
    memset(&bind_addr, 0, sizeof(bind_addr));
    bind_addr.sin_family = AF_INET;
    bind_addr.sin_port = htons(DHCP_SERVER_PORT);
    bind_addr.sin_addr.s_addr = INADDR_ANY;
    if (bind(fd, (struct sockaddr *)&bind_addr, sizeof(bind_addr)) < 0) {
        perror("bind");
        close(fd);
        return 1;
    }

    printf("[openfw_dhcpd] Listening on %s (%s), pool .%d-.%d\n",
           ifname, srv_str, POOL_START, POOL_END);
    fflush(stdout);

    for (;;) {
        struct dhcp_pkt req, rep;
        struct sockaddr_in src;
        socklen_t slen = sizeof(src);
        ssize_t n = recvfrom(fd, &req, sizeof(req), 0, (struct sockaddr *)&src, &slen);
        if (n < (ssize_t)(sizeof(req) - sizeof(req.options))) continue;
        if (req.op != 1 || req.magic != htonl(DHCP_MAGIC)) continue;

        size_t opt_len = (size_t)n - (sizeof(req) - sizeof(req.options));
        uint8_t mtype = 0;
        if (parse_msg_type(req.options, opt_len, &mtype) != 0) continue;

        uint8_t reply_type = 0;
        if (mtype == DHCPDISCOVER) reply_type = DHCPOFFER;
        else if (mtype == DHCPREQUEST) reply_type = DHCPACK;
        else continue;

        uint32_t yiaddr = assign_ip(req.chaddr, base_net);
        size_t rlen = build_reply(&rep, &req, reply_type, yiaddr, srv_ip);

        struct sockaddr_in dst;
        memset(&dst, 0, sizeof(dst));
        dst.sin_family = AF_INET;
        dst.sin_port = htons(DHCP_CLIENT_PORT);
        dst.sin_addr.s_addr = INADDR_BROADCAST;

        sendto(fd, &rep, rlen, 0, (struct sockaddr *)&dst, sizeof(dst));
        struct in_addr ia;
        ia.s_addr = yiaddr;
        printf("[openfw_dhcpd] %s %02x:%02x:%02x:%02x:%02x:%02x -> %s\n",
               (reply_type == DHCPOFFER) ? "OFFER" : "ACK",
               req.chaddr[0], req.chaddr[1], req.chaddr[2],
               req.chaddr[3], req.chaddr[4], req.chaddr[5],
               inet_ntoa(ia));
        fflush(stdout);
    }
    return 0;
}
