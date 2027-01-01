#!/bin/sh
set -eu
version=$1
apk add --no-cache curl build-base pkgconf openssl-dev openssl-libs-static zlib-dev zlib-static brotli-dev brotli-static zstd-dev zstd-static nghttp2-dev nghttp2-static linux-headers ca-certificates binutils file
work=/tmp/ymtui-static-deps
prefix=$work/install
mkdir -p "$work"
cd "$work"
curl -fsSL --retry 3 https://downloads.xiph.org/releases/opus/opus-1.5.2.tar.gz -o opus.tar.gz
curl -fsSL --retry 3 https://www.alsa-project.org/files/pub/lib/alsa-lib-1.2.14.tar.bz2 -o alsa.tar.bz2
curl -fsSL --retry 3 https://curl.se/download/curl-8.23.0.tar.xz -o curl.tar.xz
printf '%s\n' '65c1d2f78b9f2fb20082c38cbe47c951ad5839345876e46941612ee87f9a7ce1  opus.tar.gz' 'be9c88a0b3604367dd74167a2b754a35e142f670292ae47a2fdef27a2ee97a32  alsa.tar.bz2' '8dadd7d2536a314f982ad05a651b713f426bf7d02cc2c76cffb9796f2218e6c5  curl.tar.xz' | sha256sum -c -
tar xf opus.tar.gz; tar xf alsa.tar.bz2; tar xf curl.tar.xz
(cd opus-1.5.2 && ./configure --prefix="$prefix" --disable-shared --enable-static --disable-doc --disable-extra-programs && make -j"$(nproc)" && make install)
(cd alsa-lib-1.2.14 && ./configure --prefix="$prefix" --with-configdir=/usr/share/alsa --disable-shared --enable-static --disable-python && make -j"$(nproc)" && make install)
# Keep the HTTPS/HTTP2, TLS and compression features needed by the app, without
# the distro libcurl's unrelated LGPL IDN/PSL dependencies.
(cd curl-8.23.0 && PKG_CONFIG='pkg-config --static' ./configure --prefix="$prefix" \
  --disable-shared --enable-static --with-openssl --with-zlib --with-brotli --with-zstd \
  --with-nghttp2 --without-libpsl --without-libidn2 --without-libssh2 --without-libssh \
  --without-ngtcp2 --without-nghttp3 --disable-ares --disable-ldap --disable-ldaps \
  --without-gssapi --with-ca-bundle=/etc/ssl/certs/ca-certificates.crt LDFLAGS=-static && \
  make -j"$(nproc)" && make install)
export PKG_CONFIG_PATH="$prefix/lib/pkgconfig"
cd /tmp/ymtui-build
flags="-I$prefix/include -DMA_NO_RUNTIME_LINKING -DMA_ENABLE_ONLY_SPECIFIC_BACKENDS -DMA_ENABLE_ALSA"
libs="$(pkg-config --static --libs libcurl alsa opus)"
make CC=cc CPPFLAGS="$flags" LDFLAGS=-static LDLIBS="$libs" -j"$(nproc)"
make CC=cc CPPFLAGS="$flags" LDFLAGS=-static LDLIBS="$libs" check
./ymtui --help
file ymtui
readelf -l ymtui > /tmp/ymtui-program-headers
readelf -d ymtui > /tmp/ymtui-dynamic-headers
! grep -q INTERP /tmp/ymtui-program-headers
! grep -q NEEDED /tmp/ymtui-dynamic-headers
strip --strip-unneeded ymtui
./ymtui --help

name="ymtui-${version}-linux-x86_64-musl"
relink=/tmp/$name-relink
binary=/tmp/$name
mkdir -p "$binary/licenses" "$relink/objects" "$relink/lib" "$relink/sources"
cp ymtui README LICENSE "$binary/"
cp "$work/opus-1.5.2/COPYING" "$binary/licenses/OPUS"
cp "$work/alsa-lib-1.2.14/COPYING" "$binary/licenses/ALSA"
cp "$work/curl-8.23.0/COPYING" "$binary/licenses/CURL"
# Capture exact package versions used by this build, including runtime/toolchain.
apk info -vv > "$binary/ALPINE-PACKAGES.txt"
"$prefix/bin/curl" --version > "$binary/CURL-FEATURES.txt"
ver() {
  awk -v p="$1-" 'index($1,p)==1 && substr($1,length(p)+1,1) ~ /[0-9]/ {v=substr($1,length(p)+1); sub(/-r[0-9]+$/,"",v); print v; exit}' "$binary/ALPINE-PACKAGES.txt"
}
notice() {
  curl -fsSL --retry 3 "$2" -o "$binary/licenses/$1"
  printf '%s %s\n' "$1" "$2" >> "$binary/LICENSE-SOURCES.txt"
}
ossl=$(ver openssl-dev); zlib=$(ver zlib-dev); brotli=$(ver brotli-dev)
zstd=$(ver zstd-dev); nghttp2=$(ver nghttp2-dev); musl=$(ver musl); gcc=$(ver libgcc)
notice OPENSSL "https://raw.githubusercontent.com/openssl/openssl/openssl-$ossl/LICENSE.txt"
notice ZLIB "https://raw.githubusercontent.com/madler/zlib/v$zlib/LICENSE"
notice BROTLI "https://raw.githubusercontent.com/google/brotli/v$brotli/LICENSE"
notice ZSTD "https://raw.githubusercontent.com/facebook/zstd/v$zstd/LICENSE"
notice NGHTTP2 "https://raw.githubusercontent.com/nghttp2/nghttp2/v$nghttp2/COPYING"
notice GCC-GPL "https://raw.githubusercontent.com/gcc-mirror/gcc/releases/gcc-$gcc/COPYING3"
notice GCC-RUNTIME-EXCEPTION "https://raw.githubusercontent.com/gcc-mirror/gcc/releases/gcc-$gcc/COPYING.RUNTIME"
curl -fsSL --retry 3 "https://musl.libc.org/releases/musl-$musl.tar.gz" -o "$work/musl-for-license.tar.gz"
tar -xzOf "$work/musl-for-license.tar.gz" "musl-$musl/COPYRIGHT" > "$binary/licenses/MUSL"
printf '%s\n' "MUSL https://musl.libc.org/releases/musl-$musl.tar.gz (COPYRIGHT)" >> "$binary/LICENSE-SOURCES.txt"
# Ship a separate companion archive so the ready-to-run binary stays small.
# Use the application's own object list, not the objects built by make check.
# Also works when rebuilding older tags with the current packaging workflow.
make -s -f Makefile -f - release-objects > "$work/objects.list" <<'MAKEFILE'
release-objects:
	@printf '%s\n' $(OBJECTS)
MAKEFILE
while IFS= read -r object; do
  cp "$object" "$relink/objects/"
done < "$work/objects.list"
for l in curl asound opus; do cp "$prefix/lib/lib$l.a" "$relink/lib/"; done
for l in nghttp2 ssl crypto zstd brotlidec brotlicommon z; do cp "/usr/lib/lib$l.a" "$relink/lib/"; done
cp "$work/opus.tar.gz" "$work/alsa.tar.bz2" "$work/curl.tar.xz" "$relink/sources/"
tar -C /source --exclude=.git -czf "$relink/sources/ymtui-source.tar.gz" .
cp /ci/packaging/build-musl.sh /ci/packaging/relink-musl.sh "$relink/"
cp -R "$binary/licenses" "$relink/"
cp "$binary/ALPINE-PACKAGES.txt" "$binary/LICENSE-SOURCES.txt" "$relink/"
cat > "$relink/README" <<NOTES
Relink on Alpine 3.23 x86_64 with build-base installed; the compiler/runtime
versions used are in ALPINE-PACKAGES.txt. Run: sh relink-musl.sh ./ymtui-relinked
To substitute a compatible modified ALSA, replace lib/libasound.a in a copy of
this directory before relinking. The original source archives are in sources/.
The release build script records the exact configure options and SHA256 values.
Other archives come from the Alpine packages listed in ALPINE-PACKAGES.txt;
upstream license URLs are in LICENSE-SOURCES.txt and Alpine packaging sources
are at https://gitlab.alpinelinux.org/alpine/aports/-/tree/3.23-stable/main .
NOTES
cat > "$binary/STATIC-NOTES" <<NOTES
Static musl build uses directly linked ALSA only; PulseAudio/JACK shared
backends are unavailable. ALSA configuration and kernel sound device must be
available. HTTPS requires a CA bundle at /etc/ssl/certs/ca-certificates.crt.
Source, dependency archives and relinkable application objects are provided
in the companion $name-relink.tar.gz release asset.
NOTES
sh "$relink/relink-musl.sh" /tmp/ymtui-relinked
/tmp/ymtui-relinked --help
readelf -l /tmp/ymtui-relinked > /tmp/relink-program-headers
readelf -d /tmp/ymtui-relinked > /tmp/relink-dynamic-headers
! grep -q INTERP /tmp/relink-program-headers
! grep -q NEEDED /tmp/relink-dynamic-headers
tar -C /tmp -czf "/out/$name.tar.gz" "$name"
tar -C /tmp -czf "/out/$name-relink.tar.gz" "$name-relink"
