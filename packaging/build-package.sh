#!/bin/sh
set -eu
kind=$1
version=$2
# Use an isolated copy rather than let package tools modify the checkout.
mkdir -p /tmp/ymtui-build /out
cp -R /source/. /tmp/ymtui-build/
cd /tmp/ymtui-build
case "$kind" in
  debian)
    apt-get update
    DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends gcc libc6-dev make libcurl4-openssl-dev libopus-dev ca-certificates file binutils dpkg-dev
    make CC=cc -j"$(nproc)"; make CC=cc check; ./ymtui --help
    mkdir -p debroot/DEBIAN
    make DESTDIR="$PWD/debroot" PREFIX=/usr install
    install -Dm644 LICENSE debroot/usr/share/doc/ymtui/copyright
    install -Dm644 README debroot/usr/share/doc/ymtui/README
    cat > debroot/DEBIAN/control <<CONTROL
Package: ymtui
Version: $version-1
Section: sound
Priority: optional
Architecture: amd64
Maintainer: niizam <nizam.aug@gmail.com>
Depends: libc6, libcurl4 (>= 7.66), libopus0, libasound2, ca-certificates
Recommends: libpulse0
Description: Unofficial YouTube Music terminal client
 Search and play YouTube Music in a terminal.
CONTROL
    dpkg-deb --root-owner-group --build debroot "/out/ymtui_${version}-1_debian12_amd64.deb"
    dpkg-deb --info /out/*.deb
    DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends /out/*.deb
    /usr/bin/ymtui --help
    ;;
  arch)
    pacman -Syu --noconfirm --needed base-devel curl opus alsa-lib ca-certificates
    useradd -m builder
    mkdir /home/builder/pkg
    tar -C /tmp -czf "/home/builder/pkg/ymtui-${version}.tar.gz" --transform="s,^ymtui-build,ymtui-${version}," --exclude=.git ymtui-build
    digest=$(sha256sum "/home/builder/pkg/ymtui-${version}.tar.gz" | cut -d " " -f 1)
    sed -e "s/^pkgver=.*/pkgver=$version/" -e "s/SKIP/$digest/" /ci/packaging/PKGBUILD > /home/builder/pkg/PKGBUILD
    chown -R builder:builder /home/builder/pkg
    su builder -s /bin/sh -c 'cd /home/builder/pkg && makepkg --noconfirm --clean --cleanbuild'
    cp /home/builder/pkg/*.pkg.tar.zst /out/
    pacman -Qip /out/*.pkg.tar.zst
    pacman -U --noconfirm /out/*.pkg.tar.zst
    /usr/bin/ymtui --help
    ;;
  fedora)
    dnf -y install gcc make libcurl-devel opus-devel rpm-build tar gzip ca-certificates
    mkdir -p /tmp/rpmbuild/SOURCES /tmp/rpmbuild/SPECS
    tar -C /tmp -czf "/tmp/rpmbuild/SOURCES/ymtui-${version}.tar.gz" --transform="s,^ymtui-build,ymtui-${version}," --exclude=.git ymtui-build
    cp /ci/packaging/ymtui.spec /tmp/rpmbuild/SPECS/
    rpmbuild -bb --define '_topdir /tmp/rpmbuild' --define "ymtui_version $version" /tmp/rpmbuild/SPECS/ymtui.spec
    cp /tmp/rpmbuild/RPMS/x86_64/ymtui-*.rpm /out/
    rpm -qip /out/*.rpm
    dnf -y --setopt=install_weak_deps=False install /out/*.rpm
    /usr/bin/ymtui --help
    ;;
  musl)
    exec sh /ci/packaging/build-musl.sh "$version"
    ;;
  *) exit 2;;
esac
