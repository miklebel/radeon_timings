# SPDX-License-Identifier: GPL-2.0-only
KVER ?= $(shell uname -r)
KDIR ?= /lib/modules/$(KVER)/build
LLVM_FLAG := $(shell grep -qs '^CONFIG_CC_IS_CLANG=y' $(KDIR)/.config $(KDIR)/include/config/auto.conf && echo LLVM=1)
all: layout
	$(MAKE) -C $(KDIR) M=$(CURDIR) $(LLVM_FLAG) modules
layout:
	python3 gen_layout.py $(KVER) $(KDIR) layout.h
clean:
	$(MAKE) -C $(KDIR) M=$(CURDIR) $(LLVM_FLAG) clean
	rm -f layout.h
.PHONY: all layout clean
