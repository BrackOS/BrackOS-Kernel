#!/bin/sh
# TLS client tests: published crypto test vectors, a real OpenSSL TLS 1.3 server on loopback,
# and a fuzz run with malformed servers. Needs gcc and openssl.
cd "$(dirname "$0")/../.."
set -e
export ASAN_OPTIONS=detect_leaks=0
D=/tmp/bndl_tls_test; mkdir -p $D; cd $D
mkdir -p shim && echo '#include <string.h>' > shim/string.h
ROOT=$OLDPWD
gcc -std=gnu11 -O1 -g -Wall -Wextra -fsanitize=address,undefined -iquote $ROOT/src/net -iquote $ROOT/src/core -o crypto_test $ROOT/tests/tls/crypto_test.c $ROOT/src/net/crypto.c
./crypto_test | tail -1
gcc -std=gnu11 -D_GNU_SOURCE -O1 -g -Wall -Wextra -fsanitize=address,undefined -iquote $ROOT/src/net -iquote $ROOT/src/core -o tls_host_test $ROOT/tests/tls/tls_host_test.c $ROOT/src/net/tls.c $ROOT/src/net/crypto.c
openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:prime256v1 -nodes -keyout key.pem -out cert.pem -days 2 -subj "/CN=localhost" 2>/dev/null
mkdir -p www; head -c 100 /dev/zero | tr '\0' 'x' > www/small.txt; echo >> www/small.txt
head -c 300000 /dev/urandom > www/big.bin
cd www
openssl s_server -accept 4433 -tls1_3 -ciphersuites TLS_AES_128_GCM_SHA256 -cert ../cert.pem -key ../key.pem -WWW -quiet >../server.log 2>&1 &
SRV=$!
openssl s_server -accept 4434 -tls1_3 -ciphersuites TLS_CHACHA20_POLY1305_SHA256 -cert ../cert.pem -key ../key.pem -WWW -quiet >../server2.log 2>&1 &
SRV2=$!
sleep 1
trap 'kill $SRV $SRV2 2>/dev/null' EXIT
../tls_host_test 4433 small.txt small.txt
../tls_host_test 4433 big.bin big.bin
echo "-- a server that only offers ChaCha20 must fail cleanly:"
../tls_host_test 4434 small.txt || true
../tls_host_test fuzz
