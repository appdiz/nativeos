#!/bin/bash
set -eu
cd "$(dirname "$0")"
tmp=$(mktemp -d)
trap 'if [[ -n ${pid:-} ]]; then kill "$pid" 2>/dev/null || :; fi; rm -rf "$tmp"' EXIT
gcc -I. -O2 -Wall -Wextra -Werror -fsanitize=address,undefined -no-pie tests/wifi/tpm.c -o "$tmp/check"
cd "$tmp"
swtpm socket --tpm2 --tpmstate dir=. --server type=unixio,path=sim.sock --flags not-need-init,startup-clear &
pid=$!
for i in {1..100}; do [[ -S sim.sock ]] && break; sleep .02; done
./check
