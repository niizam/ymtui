%global debug_package %{nil}

Name: ymtui
Version: %{ymtui_version}
Release: 1%{?dist}
Summary: Unofficial YouTube Music terminal client
License: MIT
URL: https://github.com/niizam/ymtui
Source0: %{name}-%{version}.tar.gz
BuildRequires: gcc
BuildRequires: make
BuildRequires: libcurl-devel
BuildRequires: opus-devel
Requires: alsa-lib
Requires: ca-certificates
Recommends: pulseaudio-libs

%description
Search and play YouTube Music in a terminal.

%prep
%autosetup

%build
%make_build CC=cc CFLAGS="%{build_cflags} -fPIE" LDFLAGS="%{build_ldflags}"

%check
%make_build CC=cc CFLAGS="%{build_cflags} -fPIE" LDFLAGS="%{build_ldflags}" check
./ymtui --help

%install
%make_install PREFIX=%{_prefix}

%files
%license LICENSE
%doc README
%{_bindir}/ymtui

%changelog
* Thu Dec 31 2026 niizam <nizam.aug@gmail.com> - %{version}-1
- Initial Fedora package.
