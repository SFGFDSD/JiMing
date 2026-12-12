# No build intermediates in the source tree. See tools/prepare.py for dependencies.
JMDIR ?= /var/tmp/jiming
O ?= $(JMDIR)/work
LW ?= $(JMDIR)/lwip
SYS ?= $(JMDIR)/sys
PYTHON ?= python3
OBSERVE ?= 0
export O SYS LW JMDIR OBSERVE
export SOURCE_DATE_EPOCH ?= 1797033600
LIB := $(SYS)/usr/lib/x86_64-linux-gnu
INC := $(SYS)/usr/include
KOPTS := -std=gnu11 -O2 -g -Wall -Wextra -Wno-sign-compare -Wno-unused-parameter -fno-omit-frame-pointer -fno-pic -fno-pie -fno-builtin -mcmodel=kernel -mno-red-zone -mgeneral-regs-only -fno-stack-protector -fno-asynchronous-unwind-tables -ffreestanding -fno-strict-aliasing -Ikernel -Iinclude -I$(LW)/src/include
KOBJS := $(patsubst kernel/%.c,$(O)/k-%.o,$(wildcard kernel/*.c)) $(O)/entry.o
LOBJS := $(patsubst $(LW)/src/%.c,$(O)/lw/%.o,$(wildcard $(LW)/src/core/*.c $(LW)/src/core/ipv4/*.c $(LW)/src/netif/ethernet.c))
CFLAGS := -O2 -Wall -Wno-deprecated-declarations -I$(O) -Iinclude -I$(INC) -I$(INC)/gtk-3.0 -I$(INC)/atk-1.0 -I$(INC)/libsoup-3.0 -I$(INC)/webkitgtk-4.1 -I$(INC)/gstreamer-1.0 $(shell pkg-config --cflags gio-2.0 glib-2.0 gdk-pixbuf-2.0 pangocairo)
LIBS := -L$(LIB) -Wl,-rpath-link,$(LIB) $(shell pkg-config --libs gio-2.0 glib-2.0 pangocairo) -lm
.PHONY: all kernel apps image
all: kernel apps
kernel: $(O)/boot.bin
$(O):
	mkdir -p $@
$(O)/k-%.o: kernel/%.c kernel/k.h kernel/lwipopts.h include/jm.h | $(O)
	$(CC) $(KOPTS) -c $< -o $@
# lwIP assertions embed __FILE__. Use the first release's logical source
# prefix regardless of where the user unpacks the verified source archive.
# This is a string substitution, not another directory to read or create.
$(O)/lw/%.o: $(LW)/src/%.c kernel/lwipopts.h kernel/arch/cc.h Makefile | $(O)
	@mkdir -p $(@D)
	@$(CC) $(KOPTS) -fmacro-prefix-map=$(LW)=/var/tmp/aurora/clean/lwip -c $< -o $@
$(O)/entry.o: kernel/entry.asm | $(O)
	nasm -f elf64 $< -o $@
$(O)/kernel.elf: $(KOBJS) $(LOBJS) $(EXTRA) kernel/memory.ld
	ld -z noexecstack -T kernel/memory.ld -o $@ $(filter %.o,$^)
$(O)/kernel.bin: $(O)/kernel.elf
	objcopy -O binary $< $@
$(O)/boot.bin: boot/disk.asm $(O)/kernel.bin
	test $$(stat -c %s $(O)/kernel.bin) -le 524288
	nasm -f bin -DKBYTES=$$(stat -c %s $(O)/kernel.bin) $< -o $@
$(O)/xdg.h $(O)/xdg.c &: | $(O)
	$(SYS)/usr/bin/wayland-scanner server-header $(SYS)/usr/share/wayland-protocols/stable/xdg-shell/xdg-shell.xml $(O)/xdg.h
	$(SYS)/usr/bin/wayland-scanner private-code $(SYS)/usr/share/wayland-protocols/stable/xdg-shell/xdg-shell.xml $(O)/xdg.c
$(O)/us.xkb: tools/keymap.c | $(O)
	$(CC) $(CFLAGS) $< -o $(O)/keymap -L$(LIB) -l:libxkbcommon.so.0
	$(if $(wildcard $(SYS)/usr/share/X11/xkb/rules/evdev),XKB_CONFIG_ROOT=$(SYS)/usr/share/X11/xkb,) LD_LIBRARY_PATH=$(LIB) $(O)/keymap >$@
$(O)/sky: $(wildcard desktop/*.c desktop/*.h include/*.h) $(O)/xdg.h $(O)/xdg.c
	$(CC) $(CFLAGS) $(filter %.c,$^) -o $@ $(LIBS) -l:libwayland-server.so.0 -ljpeg
$(O)/sail: browser/sail.c include/sail.h | $(O)
	$(CC) $(CFLAGS) $< -o $@ $(LIBS) -lwebkit2gtk-4.1 -ljavascriptcoregtk-4.1 -lgtk-3 -lgdk-3
$(O)/libgstjiming.so: browser/pcm.c include/jm.h | $(O)
	$(CC) $(CFLAGS) -shared -fPIC $< -o $@ $(LIBS) -lgstbase-1.0 -lgstreamer-1.0
apps: $(O)/sky $(O)/sail $(O)/libgstjiming.so $(O)/us.xkb

.PHONY: prepare vbox verify
prepare:
	$(PYTHON) tools/prepare.py --dir $(JMDIR)
$(O)/sunrise.mp4: tools/dawn_movie.py assets/first-light.jpg | $(O)
	$(PYTHON) tools/dawn_movie.py
image: all $(O)/sunrise.mp4
	$(PYTHON) tools/rootfs.py
	$(PYTHON) tools/image.py $(O) $(O)/root $(O)/JiMing.img
verify: image
	$(PYTHON) tools/verify_image.py $(O)/JiMing.img --pristine $(if $(filter 0,$(OBSERVE)),--release,)
vbox: verify
	$(PYTHON) tools/vbox.py $(O)/JiMing.img $(O)/VirtualBox

.PHONY: smoke notices
smoke: verify
	$(PYTHON) -u tests/smoke.py $(O)/JiMing.img $(O)/checks
notices:
	$(PYTHON) tools/notices.py $(SYS) $(O)/Notices.zip
