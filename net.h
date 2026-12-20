#ifndef NET_H
#define NET_H

#include <stdint.h>

void net_set_idle_callback(void (*cb)(void));
int  net_ping(uint8_t dst_ip[4]);
int  net_dns_resolve(const char *domain, uint8_t out_ip[4]);

#endif
