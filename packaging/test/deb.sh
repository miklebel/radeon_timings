#!/bin/bash
# Builds the .deb and installs it with the distribution's kernel; DKMS must build the module. For containers.
# usage: deb.sh <headers package> <image package> [output folder]
set -e; export DEBIAN_FRONTEND=noninteractive
src=$(cd "$(dirname "$0")/../.." && pwd); mkdir -p /etc/initramfs-tools /tmp/pkg; cd /tmp/pkg
apt-get -qq update; apt-get -qq install -y --no-install-recommends make gcc dkms python3 zstd xz-utils kmod "$1" "$2" > /tmp/apt.log 2>&1 || { tail -20 /tmp/apt.log; exit 1; }
"$src/packaging/deb/build.sh" > /dev/null; apt-get -qq install -y ./radeon-timings-dkms_*.deb 2>&1 | grep -vE '^(Selecting|Preparing|\(Reading|debconf)' | tail -15
dkms status radeon_timings; k=$(dkms status radeon_timings | sed -n 's/.*, \([^,]*\), x86_64: installed.*/\1/p' | head -1); [ -n "$k" ] || { cat /var/lib/dkms/radeon_timings/*/build/make.log; exit 1; }
modinfo -k "$k" -F vermagic radeon_timings; radeon_timings --help > /dev/null; [ -z "$3" ] || cp ./*.deb "$3/"
apt-get -qq remove -y radeon-timings-dkms > /dev/null 2>&1; [ -z "$(dkms status radeon_timings)" ]; echo OK
