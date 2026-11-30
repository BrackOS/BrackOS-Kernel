#!/bin/sh
# Runs the real network stack (net, udp, dhcp, dns, tcp, http) on the host against a simulated
# peer: ARP, DHCP, DNS, ICMP and a small web server, with dropped packets to exercise retransmission.
set -e
cd "$(dirname "$0")/.."
gcc -g -O1 -fsanitize=address,undefined -Wno-unused-function -DNET_HOST_TEST \
    -iquote tests/shim -iquote src/net -iquote src/core -iquote src/memory -iquote src/arch -iquote src/input -iquote src/display \
    -o /tmp/net_host_test \
    tests/net_host_test.c src/net/net.c src/net/udp.c src/net/dhcp.c src/net/dns.c src/net/tcp.c src/net/http.c src/net/tls.c src/net/crypto.c
/tmp/net_host_test
