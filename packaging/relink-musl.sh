#!/bin/sh
# Run on Alpine 3.23 x86_64 with the recorded musl/GCC toolchain installed.
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
out=${1:-ymtui-relinked}
# Replace lib/libasound.a in a copy of this directory to use a compatible modified ALSA.
${CC:-cc} -static -o "$out" "$here"/objects/*.o -L"$here/lib" \
  -Wl,--start-group -lcurl -lnghttp2 -lssl -lcrypto -lzstd -lbrotlidec \
  -lbrotlicommon -lz -lasound -lopus -Wl,--end-group -lm -ldl -lrt -pthread
