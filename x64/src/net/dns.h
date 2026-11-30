#ifndef DNS_H
#define DNS_H

#include <stdint.h>

/* DNS client (A records over UDP). Returns 0 = ok, -1 = no server / no answer,
 * -2 = name does not exist (or has no IPv4 address), -3 = malformed name, -4 = interrupted. */
int dns_resolve(const char *name, uint8_t out[4]);

/* A dotted address is used as it is; anything else goes through dns_resolve() */
int net_resolve(const char *name, uint8_t out[4]);

#endif
