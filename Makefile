# SPDX-License-Identifier: GPL-2.0-only
VERSION := 0.2.1
PREFIX ?= /usr
SRC := $(DESTDIR)/usr/src/radeon_timings-$(VERSION)

all:
	$(MAKE) -C kmod
bench: bench/membench
bench/membench: bench/membench.cpp
	/opt/rocm/bin/hipcc -O3 --offload-arch=$(or $(GFX),gfx1200) $< -o $@
install:
	install -Dm644 -t $(SRC) dkms.conf kmod/Kbuild kmod/Makefile kmod/radeon_timings.c kmod/gen_layout.py
	install -Dm755 cli/radeon_timings $(DESTDIR)$(PREFIX)/bin/radeon_timings
	install -Dm644 systemd/radeon_timings.service $(DESTDIR)/usr/lib/systemd/system/radeon_timings.service
	if [ -x bench/membench ]; then install -Dm755 bench/membench $(DESTDIR)/usr/lib/radeon_timings/membench; fi
	if [ -z "$(DESTDIR)" ]; then dkms install --force radeon_timings/$(VERSION) && systemctl daemon-reload; fi
uninstall:
	-systemctl disable radeon_timings.service
	-dkms remove radeon_timings/$(VERSION) --all
	rm -rf $(SRC) $(PREFIX)/bin/radeon_timings /usr/lib/systemd/system/radeon_timings.service /usr/lib/radeon_timings
clean:
	$(MAKE) -C kmod clean
	rm -f bench/membench
.PHONY: all bench install uninstall clean
