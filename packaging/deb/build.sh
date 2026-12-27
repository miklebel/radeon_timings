#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Builds radeon-timings-dkms_<version>_amd64.deb in the current directory. Needs make and dpkg-deb.
set -e
src=$(cd "$(dirname "$0")/../.." && pwd); ver=$(sed -n 's/^PACKAGE_VERSION="\(.*\)"/\1/p' "$src/dkms.conf")
root=$(mktemp -d); trap 'rm -rf "$root"' EXIT; chmod 755 "$root"
make -s -C "$src" DESTDIR="$root" install
install -Dm644 "$src/README.md" -t "$root/usr/share/doc/radeon-timings-dkms"
mkdir "$root/DEBIAN"
sed "s/@VERSION@/$ver/" "$src/packaging/deb/control" > "$root/DEBIAN/control"
for f in postinst prerm; do sed "s/@VERSION@/$ver/" "$src/packaging/deb/$f" > "$root/DEBIAN/$f"; chmod 755 "$root/DEBIAN/$f"; done
dpkg-deb --root-owner-group -b "$root" "radeon-timings-dkms_${ver}_amd64.deb"
