# SPDX-License-Identifier: GPL-2.0-only
# rpmbuild -bb --define "_sourcedir <folder with the source archive>" radeon_timings-dkms.spec
%global debug_package %{nil}
Name:           radeon_timings-dkms
Version:        0.2.0
Release:        1
Summary:        Tighter or looser GDDR6 timings for RDNA 4 Radeon cards
License:        GPL-2.0-only
URL:            https://github.com/miklebel/radeon_timings
Source0:        %{url}/archive/refs/tags/v%{version}.tar.gz#/radeon_timings-%{version}.tar.gz
ExclusiveArch:  x86_64
BuildRequires:  make
Requires:       dkms python3 zstd
Recommends:     kernel-devel
Suggests:       bsdtar

%description
A kernel module that runs beside an unmodified amdgpu, and a command line tool. The timings are AMD's own, stored in the card's BIOS.

%prep
%autosetup -n radeon_timings-%{version}

%build

%install
%make_install

%post
dkms add -q radeon_timings/%{version} --rpm_safe_upgrade || :
for k in /lib/modules/*/build/Makefile; do
  [ -e "$k" ] || continue
  k=${k#/lib/modules/}; k=${k%%%%/*}
  dkms install -k "$k" radeon_timings/%{version} || echo "radeon_timings: the module was not built for $k, see the message above" >&2
done
systemctl daemon-reload >/dev/null 2>&1 || :
if [ "$1" = 1 ]; then
  echo "Next: 'sudo radeon_timings download' (AMD's module file, 13 MB, once), then 'sudo modprobe radeon_timings'"
fi

%preun
if [ "$1" = 0 ]; then systemctl disable radeon_timings.service >/dev/null 2>&1 || :; fi
dkms remove -q radeon_timings/%{version} --all --rpm_safe_upgrade || :

%files
%license LICENSE
%doc README.md
%{_bindir}/radeon_timings
%{_prefix}/lib/systemd/system/radeon_timings.service
%{_usrsrc}/radeon_timings-%{version}
