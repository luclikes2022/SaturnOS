#include "net.h"
#include "rtl8139.h"

// Default QEMU user-mode network IPs
static uint8_t my_ip[4]      = {10, 0, 2, 15};
static uint8_t gateway_ip[4] = {10, 0, 2, 2};
static uint8_t dns_ip[4]     = {10, 0, 2, 3};

static void (*net_idle_cb)(void) = 0;

void net_set_idle_callback(void (*cb)(void)) {
    net_idle_cb = cb;
}

static uint16_t htons(uint16_t v) {
    return (v << 8) | (v >> 8);
}

static void mem_copy(void *dst, const void *src, uint16_t len) {
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    for (uint16_t i = 0; i < len; i++) {
        d[i] = s[i];
    }
}

static int ip_equals(const uint8_t a[4], const uint8_t b[4]) {
    return a[0] == b[0] && a[1] == b[1] && a[2] == b[2] && a[3] == b[3];
}

static uint16_t checksum(const void *data, uint16_t len) {
    const uint16_t *ptr = (const uint16_t *)data;
    uint32_t sum = 0;
    while (len > 1) {
        sum += *ptr++;
        len -= 2;
    }
    if (len == 1) {
        sum += *(const uint8_t *)ptr;
    }
    while (sum >> 16) {
        sum = (sum & 0xFFFF) + (sum >> 16);
    }
    return (uint16_t)(~sum);
}

typedef struct __attribute__((packed)) {
    uint8_t  dst_mac[6];
    uint8_t  src_mac[6];
    uint16_t ethertype;
} eth_header_t;

typedef struct __attribute__((packed)) {
    uint16_t hw_type;
    uint16_t proto_type;
    uint8_t  hw_len;
    uint8_t  proto_len;
    uint16_t opcode;
    uint8_t  sender_mac[6];
    uint8_t  sender_ip[4];
    uint8_t  target_mac[6];
    uint8_t  target_ip[4];
} arp_packet_t;

typedef struct __attribute__((packed)) {
    uint8_t  ver_ihl;
    uint8_t  tos;
    uint16_t total_len;
    uint16_t id;
    uint16_t flags_frag;
    uint8_t  ttl;
    uint8_t  protocol;
    uint16_t checksum;
    uint8_t  src_ip[4];
    uint8_t  dst_ip[4];
} ipv4_header_t;

typedef struct __attribute__((packed)) {
    uint8_t  type;
    uint8_t  code;
    uint16_t checksum;
    uint16_t id;
    uint16_t seq;
} icmp_header_t;

typedef struct __attribute__((packed)) {
    uint16_t src_port;
    uint16_t dst_port;
    uint16_t length;
    uint16_t checksum;
} udp_header_t;

typedef struct __attribute__((packed)) {
    uint16_t id;
    uint16_t flags;
    uint16_t qdcount;
    uint16_t ancount;
    uint16_t nscount;
    uint16_t arcount;
} dns_header_t;

static int arp_resolve(uint8_t target_ip[4], uint8_t out_mac[6]) {
    uint8_t frame[sizeof(eth_header_t) + sizeof(arp_packet_t)];
    eth_header_t *eth = (eth_header_t *)frame;
    arp_packet_t *arp = (arp_packet_t *)(frame + sizeof(eth_header_t));

    for (int i = 0; i < 6; i++) {
        eth->dst_mac[i]    = 0xFF;
        eth->src_mac[i]    = rtl_mac[i];
        arp->sender_mac[i] = rtl_mac[i];
        arp->target_mac[i] = 0x00;
    }
    eth->ethertype  = htons(0x0806);

    arp->hw_type    = htons(1);
    arp->proto_type = htons(0x0800);
    arp->hw_len     = 6;
    arp->proto_len  = 4;
    arp->opcode     = htons(1);
    mem_copy(arp->sender_ip, my_ip, 4);
    mem_copy(arp->target_ip, target_ip, 4);

    rtl8139_send_packet(frame, sizeof(frame));

    uint8_t rx[1600];
    for (uint32_t tries = 0; tries < 400000; tries++) {
        if (net_idle_cb && (tries % 2000) == 0) {
            net_idle_cb();
        }
        int len = rtl8139_receive_packet(rx, sizeof(rx));
        if (len >= (int)(sizeof(eth_header_t) + sizeof(arp_packet_t))) {
            eth_header_t *r_eth = (eth_header_t *)rx;
            if (r_eth->ethertype == htons(0x0806)) {
                arp_packet_t *r_arp = (arp_packet_t *)(rx + sizeof(eth_header_t));
                if (r_arp->opcode == htons(2) && ip_equals(r_arp->sender_ip, target_ip)) {
                    mem_copy(out_mac, r_arp->sender_mac, 6);
                    return 1;
                }
            }
        }
    }
    return 0;
}
int net_ping(uint8_t dst_ip[4]) {
    uint8_t next_hop_mac[6];

    uint8_t *arp_target = gateway_ip;
    if (dst_ip[0] == 10 && dst_ip[1] == 0 && dst_ip[2] == 2) {
        arp_target = dst_ip;
    }

    if (!arp_resolve(arp_target, next_hop_mac)) {
        return 0;
    }

    uint8_t payload[16] = "SATURN-OS PING!";
    uint16_t icmp_len = sizeof(icmp_header_t) + sizeof(payload);
    uint16_t ip_len   = sizeof(ipv4_header_t) + icmp_len;
    uint8_t frame[sizeof(eth_header_t) + sizeof(ipv4_header_t) + sizeof(icmp_header_t) + sizeof(payload)];

    eth_header_t  *eth  = (eth_header_t *)frame;
    ipv4_header_t *ip   = (ipv4_header_t *)(frame + sizeof(eth_header_t));
    icmp_header_t *icmp = (icmp_header_t *)(frame + sizeof(eth_header_t) + sizeof(ipv4_header_t));
    uint8_t       *data = frame + sizeof(eth_header_t) + sizeof(ipv4_header_t) + sizeof(icmp_header_t);

    mem_copy(eth->dst_mac, next_hop_mac, 6);
    mem_copy(eth->src_mac, rtl_mac, 6);
    eth->ethertype = htons(0x0800);

    ip->ver_ihl    = 0x45;
    ip->tos        = 0;
    ip->total_len  = htons(ip_len);
    ip->id         = htons(0x1234);
    ip->flags_frag = 0;
    ip->ttl        = 64;
    ip->protocol   = 1;
    ip->checksum   = 0;
    mem_copy(ip->src_ip, my_ip, 4);
    mem_copy(ip->dst_ip, dst_ip, 4);
    ip->checksum   = checksum(ip, sizeof(ipv4_header_t));

    icmp->type     = 8;
    icmp->code     = 0;
    icmp->checksum = 0;
    icmp->id       = htons(0x1990);
    icmp->seq      = htons(1);
    mem_copy(data, payload, sizeof(payload));
    icmp->checksum = checksum(icmp, icmp_len);

    rtl8139_send_packet(frame, sizeof(frame));

    uint8_t rx[1600];
    for (uint32_t tries = 0; tries < 500000; tries++) {
        if (net_idle_cb && (tries % 2000) == 0) {
            net_idle_cb();
        }
        int len = rtl8139_receive_packet(rx, sizeof(rx));
        if (len >= (int)(sizeof(eth_header_t) + sizeof(ipv4_header_t) + sizeof(icmp_header_t))) {
            eth_header_t *r_eth = (eth_header_t *)rx;
            if (r_eth->ethertype == htons(0x0800)) {
                ipv4_header_t *r_ip = (ipv4_header_t *)(rx + sizeof(eth_header_t));
                if (r_ip->protocol == 1 && ip_equals(r_ip->src_ip, dst_ip)) {
                    icmp_header_t *r_icmp = (icmp_header_t *)(rx + sizeof(eth_header_t) + sizeof(ipv4_header_t));
                    if (r_icmp->type == 0) {
                        return 1;
                    }
                }
            }
        }
    }
    return 0;
}

static uint16_t dns_encode_name(const char *domain, uint8_t *buf) {
    uint16_t pos = 0;
    uint16_t len_pos = 0;
    uint8_t count = 0;
    pos++;

    for (uint16_t i = 0; domain[i] != '\0'; i++) {
        if (domain[i] == '.') {
            buf[len_pos] = count;
            len_pos = pos++;
            count = 0;
        } else {
            buf[pos++] = (uint8_t)domain[i];
            count++;
        }
    }
    buf[len_pos] = count;
    buf[pos++] = 0;
    return pos;
}

static uint16_t dns_skip_name(const uint8_t *dns_start, uint16_t offset, uint16_t max_len) {
    while (offset < max_len) {
        uint8_t len = dns_start[offset];
        if (len == 0) {
            return offset + 1;
        }
        if ((len & 0xC0) == 0xC0) {
            return offset + 2;
        }
        offset += len + 1;
    }
    return offset;
}

int net_dns_resolve(const char *domain, uint8_t out_ip[4]) {
    uint8_t gw_mac[6];
    if (!arp_resolve(gateway_ip, gw_mac)) {
        return 0;
    }

    uint8_t frame[512];
    eth_header_t  *eth = (eth_header_t *)frame;
    ipv4_header_t *ip  = (ipv4_header_t *)(frame + sizeof(eth_header_t));
    udp_header_t  *udp = (udp_header_t *)(frame + sizeof(eth_header_t) + sizeof(ipv4_header_t));
    dns_header_t  *dns = (dns_header_t *)(frame + sizeof(eth_header_t) + sizeof(ipv4_header_t) + sizeof(udp_header_t));
    uint8_t       *q   = (uint8_t *)dns + sizeof(dns_header_t);

    uint16_t qname_len = dns_encode_name(domain, q);
    q[qname_len + 0] = 0x00; q[qname_len + 1] = 0x01;
    q[qname_len + 2] = 0x00; q[qname_len + 3] = 0x01;

    uint16_t dns_len = sizeof(dns_header_t) + qname_len + 4;
    uint16_t udp_len = sizeof(udp_header_t) + dns_len;
    uint16_t ip_len  = sizeof(ipv4_header_t) + udp_len;

    mem_copy(eth->dst_mac, gw_mac, 6);
    mem_copy(eth->src_mac, rtl_mac, 6);
    eth->ethertype = htons(0x0800);

    ip->ver_ihl    = 0x45;
    ip->tos        = 0;
    ip->total_len  = htons(ip_len);
    ip->id         = htons(0x4321);
    ip->flags_frag = 0;
    ip->ttl        = 64;
    ip->protocol   = 17;
    ip->checksum   = 0;
    mem_copy(ip->src_ip, my_ip, 4);
    mem_copy(ip->dst_ip, dns_ip, 4);
    ip->checksum   = checksum(ip, sizeof(ipv4_header_t));

    udp->src_port  = htons(49152);
    udp->dst_port  = htons(53);
    udp->length    = htons(udp_len);
    udp->checksum  = 0;

    dns->id        = htons(0xABCD);
    dns->flags     = htons(0x0100);
    dns->qdcount   = htons(1);
    dns->ancount   = 0;
    dns->nscount   = 0;
    dns->arcount   = 0;

    rtl8139_send_packet(frame, sizeof(eth_header_t) + ip_len);

    uint8_t rx[1600];
    uint16_t hdr_offset = sizeof(eth_header_t) + sizeof(ipv4_header_t) + sizeof(udp_header_t);

    for (uint32_t tries = 0; tries < 500000; tries++) {
        if (net_idle_cb && (tries % 2000) == 0) {
            net_idle_cb();
        }
        int len = rtl8139_receive_packet(rx, sizeof(rx));
        if (len >= (int)(hdr_offset + sizeof(dns_header_t))) {
            eth_header_t *r_eth = (eth_header_t *)rx;
            if (r_eth->ethertype != htons(0x0800)) continue;

            ipv4_header_t *r_ip = (ipv4_header_t *)(rx + sizeof(eth_header_t));
            if (r_ip->protocol != 17 || !ip_equals(r_ip->src_ip, dns_ip)) continue;

            uint8_t *dns_pkt = rx + hdr_offset;
            uint16_t dns_pkt_len = (uint16_t)(len - hdr_offset);
            dns_header_t *r_dns = (dns_header_t *)dns_pkt;

            if (r_dns->id == htons(0xABCD) && htons(r_dns->ancount) > 0) {
                uint16_t pos = sizeof(dns_header_t);
                pos = dns_skip_name(dns_pkt, pos, dns_pkt_len);
                pos += 4;

                uint16_t answers = htons(r_dns->ancount);
                for (uint16_t a = 0; a < answers && pos + 10 < dns_pkt_len; a++) {
                    pos = dns_skip_name(dns_pkt, pos, dns_pkt_len);
                    uint16_t rtype  = (dns_pkt[pos] << 8) | dns_pkt[pos + 1];
                    uint16_t rdlen  = (dns_pkt[pos + 8] << 8) | dns_pkt[pos + 9];
                    pos += 10;

                    if (rtype == 1 && rdlen == 4 && pos + 4 <= dns_pkt_len) {
                        mem_copy(out_ip, dns_pkt + pos, 4);
                        return 1;
                    }
                    pos += rdlen;
                }
            }
        }
    }
    return 0;
}
