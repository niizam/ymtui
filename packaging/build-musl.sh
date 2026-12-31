#!/bin/sh
set -eu
version=$1
apk add --no-cache curl build-base pkgconf curl-dev curl-static openssl-dev openssl-libs-static zlib-static brotli-static zstd-static nghttp2-static libunistring-static libidn2-static libpsl-static nghttp3-static linux-headers ca-certificates binutils file
work=/tmp/ymtui-static-deps
prefix=$work/install
mkdir -p "$work"
cd "$work"
curl -fsSL --retry 3 https://downloads.xiph.org/releases/opus/opus-1.5.2.tar.gz -o opus.tar.gz
curl -fsSL --retry 3 https://www.alsa-project.org/files/pub/lib/alsa-lib-1.2.14.tar.bz2 -o alsa.tar.bz2
printf '%s\n' '65c1d2f78b9f2fb20082c38cbe47c951ad5839345876e46941612ee87f9a7ce1  opus.tar.gz' 'be9c88a0b3604367dd74167a2b754a35e142f670292ae47a2fdef27a2ee97a32  alsa.tar.bz2' | sha256sum -c -
tar xf opus.tar.gz; tar xf alsa.tar.bz2
(cd opus-1.5.2 && ./configure --prefix="$prefix" --disable-shared --enable-static --disable-doc --disable-extra-programs && make -j"$(nproc)" && make install)
(cd alsa-lib-1.2.14 && ./configure --prefix="$prefix" --with-configdir=/usr/share/alsa --disable-shared --enable-static --disable-python && make -j"$(nproc)" && make install)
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
mkdir -p "/tmp/$name"
cp ymtui README LICENSE "/tmp/$name/"
# Provide dependency source and relinkable application inputs for static distribution.
mkdir "/tmp/$name/relink"
cp "$work/opus.tar.gz" "$work/alsa.tar.bz2" "/tmp/$name/relink/"
cp ./*.o "/tmp/$name/relink/"
rm -f "/tmp/$name/relink/test.o"
printf '%s\n' "$libs" > "/tmp/$name/relink/link-libraries.txt"
apk info -vv > "/tmp/$name/relink/alpine-packages.txt"
cp "$work/alsa-lib-1.2.14/COPYING" "/tmp/$name/relink/ALSA-LICENSE"
cp "$work/opus-1.5.2/COPYING" "/tmp/$name/relink/OPUS-LICENSE"
cp /ci/packaging/build-musl.sh "/tmp/$name/relink/"
printf '%s\n' 'Static musl build uses directly linked ALSA only; PulseAudio/JACK shared backends are unavailable.' 'ALSA configuration and the host kernel sound device must be available. HTTPS requires a CA certificate bundle.' 'See relink/ for the application objects, Opus/ALSA source archives, and build script.' > "/tmp/$name/STATIC-NOTES"
tar -C /tmp -czf "/out/$name.tar.gz" "$name"
