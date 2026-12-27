#!/bin/bash
# Builds the .rpm and installs it with Fedora's kernel; DKMS must build the module. For containers.
# usage: rpm.sh [output folder]
set -e
src=$(cd "$(dirname "$0")/../.." && pwd); ver=$(sed -n 's/^PACKAGE_VERSION="\(.*\)"/\1/p' "$src/dkms.conf")
dnf -q -y install make gcc dkms python3 zstd rpm-build kernel-core kernel-modules kernel-devel > /tmp/dnf.log 2>&1 || { tail -20 /tmp/dnf.log; exit 1; }
mkdir -p /tmp/pkg; tar -C "$src" --exclude=.git --exclude=local --exclude='*.ko' --exclude='*.o' --exclude=membench --exclude=layout.h --transform "s,^\.,radeon_timings-$ver," -czf "/tmp/pkg/radeon_timings-$ver.tar.gz" .
rpmbuild -bb --quiet --define '_sourcedir /tmp/pkg' --define '_rpmdir /tmp/pkg' "$src/packaging/rpm/radeon_timings-dkms.spec"
dnf -q -y install /tmp/pkg/x86_64/*.rpm 2>&1 | tail -15
dkms status radeon_timings; k=$(dkms status radeon_timings | sed -n 's/.*, \([^,]*\), x86_64: installed.*/\1/p' | head -1); [ -n "$k" ] || { cat /var/lib/dkms/radeon_timings/*/build/make.log; exit 1; }
modinfo -k "$k" -F vermagic radeon_timings; radeon_timings --help > /dev/null; [ -z "$1" ] || cp /tmp/pkg/x86_64/*.rpm "$1/"
dnf -q -y remove radeon_timings-dkms > /dev/null 2>&1; [ -z "$(dkms status radeon_timings)" ]; echo OK
