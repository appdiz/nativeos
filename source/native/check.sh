#!/bin/bash
set -eu
cd "$(dirname "$0")"
mkdir -p build
bash version.sh build
bash apps/build.sh build
bash dev/check.sh
rustc --edition 2021 --test tests/timers/offload_test.rs -o build/offload_test
build/offload_test
P=${EFI_PREFIX:-/usr}
I="$P/include/efi"
gcc -I. -O2 tests/network/samples.c -o build/sample
build/sample > build/regression.pcap
if command -v g++ >/dev/null; then
  g++ -std=c++17 -I. -O2 -ffunction-sections -fdata-sections -Wl,--gc-sections \
    -fsanitize=undefined,address -no-pie tests/wifi/quz.cpp -o build/quz_test
  build/quz_test
fi
# Host tests follow the same subsystem layout as the source. The VM
# harness and the capture generator have separate entry points.
for src in tests/{audio,gpu,network,cpu,memory,timers,ui,usb}/*_test.c; do
  t=${src##*/}
  t=${t%.c}
  # Driver tests include native.c. Discard unreachable UI callback tables
  # before ASan registers globals so isolated tests need no storage or EFI stubs.
  flags=()
  case "$t" in radio_test|iwl_transport_test|codec_test|hda_registry_test|usb_audio_test|ring_test|mouse_ring_test|endpoint_test|topology_test|multiplex_test|io_test|cache_test|latency_test) flags=(-flto);; esac
  gcc "${flags[@]}" -I. -Ibuild -I"$I" -I"$I/x86_64" -DGNU_EFI_USE_MS_ABI -O2 -fshort-wchar \
  -ffunction-sections -fdata-sections -Wl,--gc-sections \
  -fsanitize=undefined,address -no-pie "$src" -o "build/$t"
  "build/$t" build/regression.pcap
done
bash design/check.sh --suite
