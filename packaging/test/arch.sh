#!/bin/bash
# Builds the Arch package and installs it with Arch's kernel; DKMS must build the module. For containers.
# usage: arch.sh [output folder]
set -e
src=$(cd "$(dirname "$0")/../.." && pwd); ver=$(sed -n 's/^PACKAGE_VERSION="\(.*\)"/\1/p' "$src/dkms.conf")
pacman -Syu --noconfirm --needed base-devel dkms python zstd linux linux-headers > /tmp/pacman.log 2>&1 || { tail -20 /tmp/pacman.log; exit 1; }
mkdir -p /tmp/pkg; cp "$src"/packaging/aur/* /tmp/pkg/
sed -i "s/^sha256sums=.*/sha256sums=('SKIP')/" /tmp/pkg/PKGBUILD      # the archive is made from this folder, not from the release
tar -C "$src" --exclude=.git --exclude=local --exclude=./out --exclude='*.ko' --exclude='*.o' --exclude=membench --exclude=layout.h --transform "s,^\.,radeon_timings-$ver," -czf "/tmp/pkg/radeon_timings-$ver.tar.gz" .
id builder > /dev/null 2>&1 || useradd -m builder; chown -R builder /tmp/pkg      # makepkg refuses to run as root
su builder -c 'cd /tmp/pkg && makepkg -f' > /tmp/makepkg.log 2>&1 || { tail -20 /tmp/makepkg.log; exit 1; }
pacman -U --noconfirm /tmp/pkg/*.pkg.tar.zst 2>&1 | grep -vE '^(checking|loading|resolving|looking|Packages|Total|$)' | tail -15
dkms status radeon_timings; k=$(dkms status radeon_timings | sed -n 's/.*, \([^,]*\), x86_64: installed.*/\1/p' | head -1); [ -n "$k" ] || { cat /var/lib/dkms/radeon_timings/*/build/make.log; exit 1; }
modinfo -k "$k" -F vermagic radeon_timings; radeon_timings --help > /dev/null; [ -z "$1" ] || cp /tmp/pkg/*.pkg.tar.zst "$1/"
pacman -R --noconfirm radeon_timings-dkms > /dev/null 2>&1; [ -z "$(dkms status radeon_timings)" ]; echo OK
