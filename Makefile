# Yumnei V2.1 is the default system. The legacy 32-bit kernel remains
# available explicitly while the x86-64 kernel and userland are developed.
.PHONY: installer-iso all clean iso limine-fetch run install-image run-iso run-disk-image x86_64-smoke x86_64-run rootfs test-ypt legacy legacy-run

all: install-image

installer-iso:
	$(MAKE) -C Yumnei -f Makefile.x86_64-smoke installer-iso

limine-fetch:
	$(MAKE) -C Yumnei limine-tools

iso:
	$(MAKE) -C Yumnei -f Makefile.x86_64-smoke iso

install-image:
	$(MAKE) -C Yumnei -f Makefile.x86_64-smoke install-image

clean:
	$(MAKE) -C Yumnei clean

run:
	$(MAKE) -C Yumnei -f Makefile.x86_64-smoke run

run-iso: run

run-disk-image:
	$(MAKE) -C Yumnei -f Makefile.x86_64-smoke run-disk

x86_64-smoke:
	$(MAKE) -C Yumnei -f Makefile.x86_64-smoke check

x86_64-run:
	$(MAKE) -C Yumnei -f Makefile.x86_64-smoke run

rootfs:
	$(MAKE) -C Yumnei -f Makefile.x86_64-smoke rootfs

test-ypt:
	$(MAKE) -C Yumnei test-ypt

legacy:
	$(MAKE) -C Yumnei all

legacy-run:
	$(MAKE) -C Yumnei run
