# Yumnei V2.1 is the only supported default build.
BUILD_DIR = build
BINDIR ?= /bin
PYTHON ?= python3
YPKG ?= tools/ypkg.py
ROOTFS_DIR ?= build/rootfs
YPKG_EXAMPLE = build/packages/hello-1.0.0.ypkg

.PHONY: all v21 i686 x86_64 install-image disk-image run run-iso run-disk-image run-i686 x86_64-smoke x86_64-run clean rootfs package-example test-ypt test-edfl test-raex ypkg ypkg-test ypkg-install ypkg-clean test

all: v21
v21: i686 x86_64

i686:
	$(MAKE) -f Makefile.i686 install-image

x86_64: install-image

run-i686:
	$(MAKE) -f Makefile.i686 run

install-image:
	$(MAKE) -f Makefile.x86_64-smoke install-image

disk-image:
	$(MAKE) -f Makefile.x86_64-smoke disk

run:
	$(MAKE) -f Makefile.x86_64-smoke run

run-iso:
	$(MAKE) -f Makefile.x86_64-smoke run

run-disk-image:
	$(MAKE) -f Makefile.x86_64-smoke run-disk

x86_64-smoke:
	$(MAKE) -f Makefile.x86_64-smoke check

x86_64-run:
	$(MAKE) -f Makefile.x86_64-smoke run

rootfs:
	python3 tools/mkrootfs.py --force $(ROOTFS_DIR)

package-example: $(YPKG_EXAMPLE)
$(YPKG_EXAMPLE): packages/examples/hello/package.json packages/examples/hello/exf/hello packages/examples/hello/ess/share/doc/hello/README tools/ypt.py
	@mkdir -p $(dir $@)
	python3 tools/ypt.py pack packages/examples/hello -o $@

test-ypt:
	python3 -m unittest discover -s tests -p 'test_ypt.py'

# Host-side YPKG builder (CLANG64 by default; override PREFIX/BINDIR if needed).
ypkg:
	$(PYTHON) -m py_compile $(YPKG)

ypkg-test:
	$(PYTHON) -m unittest discover -s tests -p 'test_ypkg.py'

ypkg-install: ypkg
	install -d "$(BINDIR)"
	install -m 755 $(YPKG) "$(BINDIR)/ypkg"
	@echo "Installed host YPKG to $(BINDIR)/ypkg"

ypkg-clean:
	rm -rf tools/__pycache__ tests/__pycache__

test-edfl:
	$(MAKE) -C kernel/user/edfl test

test-raex:
	$(MAKE) -C kernel/security test

test-ext2:
	$(MAKE) -C kernel/fs test

test: test-ypt test-edfl test-raex test-ext2

clean:
	rm -rf $(BUILD_DIR) build-x86_64 build-i686 krnl.elf yumnei.iso yumnei-i686.iso yumnei-hdd.img
