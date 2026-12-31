# M0/M1 build: UEFI loader + x86_64 kernel (ELF)
# Toolchain: clang/lld (host). Run requires qemu-system-x86_64 + OVMF (not bundled).

CLANG ?= clang
CLANGXX ?= clang++
LDLLD ?= ld.lld
OBJCOPY ?= objcopy

BUILD := build
KERNEL := $(BUILD)/kernel.elf
LOADER := $(BUILD)/BOOTX64.EFI
IMG := $(BUILD)/os.img

CFLAGS_COMMON := -Wall -Wextra -Werror -std=c11 -O2 -g \
	-ffreestanding -fno-stack-protector -fno-pic -fno-omit-frame-pointer \
	-mno-red-zone -mno-mmx -mno-sse -mno-sse2 -mcmodel=kernel

KERNEL_CFLAGS := $(CFLAGS_COMMON) -target x86_64-unknown-none-elf \
	-Isrc/kernel/include -Isrc/kernel/arch/x86_64/include \
	-Isrc/kernel/net -Isrc/kernel/net/lwip/include -Isrc/kernel/net/lwip_port \
	-DKERNEL -DNO_SYS=0 -Wno-pragma-pack

LOADER_CFLAGS := -Wall -Wextra -Werror -std=c11 -O2 -g \
	-target x86_64-unknown-windows -ffreestanding -fshort-wchar -mno-red-zone \
	-fno-stack-protector -Isrc/boot -Isrc/kernel/include

KERNEL_SRCS := \
	src/kernel/arch/x86_64/entry.S \
	src/kernel/arch/x86_64/context.S \
	src/kernel/arch/x86_64/cpu.c \
	src/kernel/arch/x86_64/idt.c \
	src/kernel/arch/x86_64/isr.S \
	src/kernel/arch/x86_64/panic.c \
	src/kernel/arch/x86_64/serial.c \
	src/kernel/arch/x86_64/acpi.c \
	src/kernel/arch/x86_64/lapic.c \
	src/kernel/arch/x86_64/ioapic.c \
	src/kernel/arch/x86_64/smp.c \
	src/kernel/arch/x86_64/syscall.c \
	src/kernel/arch/x86_64/syscall_entry.S \
	src/kernel/arch/x86_64/syscall_dispatch.c \
	src/kernel/arch/x86_64/usermode.S \
	src/kernel/arch/x86_64/ap_trampoline.S \
	src/kernel/exec/elf.c \
    src/kernel/exec/macho.c \
	src/kernel/exec/initramfs.c \
	src/kernel/fs/vfs.c \
	src/kernel/fs/initramfs_fs.c \
	src/kernel/fs/devfs.c \
	src/kernel/fs/procfs.c \
	src/kernel/fs/ramfs.c \
	src/kernel/fs/shmfs.c \
	src/kernel/fs/pipe.c \
	src/kernel/fs/eventpoll.c \
	src/kernel/fs/squashfs.c \
	src/kernel/fs/virtio_blk.c \
	src/kernel/fs/fatfs.c \
	src/kernel/fs/ext4fs.c \
	src/kernel/drivers/fbcon.c \
	src/kernel/drivers/gfx.c \
	src/kernel/drivers/kms.c \
	src/kernel/net/netif_virtio_net.c \
	src/kernel/net/socket.c \
	src/kernel/net/lwip_port/sys_arch.c \
	src/kernel/net/lwip/core/def.c \
	src/kernel/net/lwip/core/inet_chksum.c \
	src/kernel/net/lwip/core/init.c \
	src/kernel/net/lwip/core/ip.c \
	src/kernel/net/lwip/core/mem.c \
	src/kernel/net/lwip/core/memp.c \
	src/kernel/net/lwip/core/netif.c \
	src/kernel/net/lwip/core/pbuf.c \
	src/kernel/net/lwip/core/sys.c \
	src/kernel/net/lwip/core/timeouts.c \
	src/kernel/net/lwip/core/tcp.c \
	src/kernel/net/lwip/core/tcp_in.c \
	src/kernel/net/lwip/core/tcp_out.c \
	src/kernel/net/lwip/core/udp.c \
	src/kernel/net/lwip/core/ipv4/ip4.c \
	src/kernel/net/lwip/core/ipv4/ip4_addr.c \
	src/kernel/net/lwip/core/ipv4/icmp.c \
	src/kernel/net/lwip/core/ipv4/etharp.c \
	src/kernel/net/lwip/api/api_lib.c \
	src/kernel/net/lwip/api/api_msg.c \
	src/kernel/net/lwip/api/err.c \
	src/kernel/net/lwip/api/if_api.c \
	src/kernel/net/lwip/api/netbuf.c \
	src/kernel/net/lwip/api/netifapi.c \
	src/kernel/net/lwip/api/sockets.c \
	src/kernel/net/lwip/api/tcpip.c \
	src/kernel/net/lwip/netif/ethernet.c \
	src/kernel/mm/pmm.c \
	src/kernel/mm/vmm.c \
	src/kernel/mm/heap.c \
	src/kernel/mm/slab.c \
	src/kernel/proc/sched.c \
	src/kernel/proc/process.c \
	src/kernel/proc/signal.c \
	src/kernel/proc/sync.c \
	src/kernel/ipc/ipc.c \
	src/kernel/lib/string.c \
	src/kernel/lib/decompress.c \
	src/kernel/kmain.c

BOOT_SRCS := src/boot/efi_main.c src/boot/jump_to_kernel.S

KERNEL_OBJS := $(patsubst src/%,$(BUILD)/obj/%.o,$(KERNEL_SRCS))
BOOT_OBJS := $(patsubst src/%,$(BUILD)/obj/%.o,$(BOOT_SRCS))

# Every kernel object depends on every kernel header: several core structs
# (task, user_context, file, inode) are shared across translation units, and
# a stale object with different field offsets corrupts memory silently.
KERNEL_HEADERS := $(wildcard src/kernel/include/kernel/*.h) src/kernel/arch/x86_64/cpu.h
$(KERNEL_OBJS): $(KERNEL_HEADERS)

# Optional embedded Objective-C++ /init ELF for the M2 usermode smoke.
WITH_USER_INIT ?= 0
KERNEL_CONFIG := $(BUILD)/.config-user-init-$(WITH_USER_INIT)
ifeq ($(WITH_USER_INIT),1)
INIT_OBJ := $(BUILD)/initramfs.o
KERNEL_LINK_OBJS := $(KERNEL_OBJS) $(INIT_OBJ)
else
KERNEL_LINK_OBJS := $(KERNEL_OBJS)
endif

INITRAMFS_BIN := $(BUILD)/initramfs.bin
ABI_TEST := $(BUILD)/user/abi_test.elf
HELLO_TEST := $(BUILD)/user/hello.elf
SHELL_BIN := $(BUILD)/user/sh.elf
ECHO_BIN := $(BUILD)/user/echo.elf
CAT_BIN := $(BUILD)/user/cat.elf
LS_BIN := $(BUILD)/user/ls.elf
ENV_BIN := $(BUILD)/user/env.elf
MKDIR_BIN := $(BUILD)/user/mkdir.elf
RM_BIN := $(BUILD)/user/rm.elf
TOUCH_BIN := $(BUILD)/user/touch.elf
PWD_BIN := $(BUILD)/user/pwd.elf
UNAME_BIN := $(BUILD)/user/uname.elf
TRUE_BIN := $(BUILD)/user/true.elf
FALSE_BIN := $(BUILD)/user/false.elf
FBINFO_BIN := $(BUILD)/user/fbinfo.elf
FBTEST_BIN := $(BUILD)/user/fbtest.elf
XFETCH_BIN := $(BUILD)/user/xfetch.elf
CCWRAP_BIN := $(BUILD)/user/cc.elf
CXXWRAP_BIN := $(BUILD)/user/cxx.elf
PKG_BIN := $(BUILD)/user/pkg.elf
MUSL_CC ?=
MUSL_TEST ?= $(BUILD)/user/musl_test.elf
DARWIN_TEST := $(BUILD)/darwin_test.macho
DYN_TEST := $(BUILD)/dyn_hello.elf
SHM_TEST := $(BUILD)/shm_test.elf
IPC_TEST := $(BUILD)/ipc_test.elf
TOYBOX_BIN := $(BUILD)/toybox

.DEFAULT_GOAL := all
.PHONY: all clean dirs cert hooks kernel kernel-user user loader image image-user run

all: cert kernel loader

cert:
	@./scripts/check_ai_certificate.sh

hooks:
	@./scripts/setup-git-hooks.sh

dirs:
	@mkdir -p $(BUILD)/obj/boot $(BUILD)/obj/kernel/arch/x86_64 $(BUILD)/obj/kernel/exec $(BUILD)/obj/kernel/mm $(BUILD)/obj/kernel/lib $(BUILD)/obj/kernel/proc $(BUILD)/obj/kernel/ipc $(BUILD)/obj/kernel/fs $(BUILD)/obj/kernel/drivers $(BUILD)/obj/kernel/net $(BUILD)/obj/kernel/net/lwip_port $(BUILD)/obj/kernel/net/lwip/core $(BUILD)/obj/kernel/net/lwip/core/ipv4 $(BUILD)/obj/kernel/net/lwip/api $(BUILD)/obj/kernel/net/lwip/netif

$(BUILD)/obj/kernel/arch/x86_64/%.S.o: src/kernel/arch/x86_64/%.S | dirs
	$(CLANG) $(KERNEL_CFLAGS) -c $< -o $@

$(BUILD)/obj/kernel/arch/x86_64/%.c.o: src/kernel/arch/x86_64/%.c | dirs
	$(CLANG) $(KERNEL_CFLAGS) -c $< -o $@

$(BUILD)/obj/kernel/mm/%.c.o: src/kernel/mm/%.c | dirs
	$(CLANG) $(KERNEL_CFLAGS) -c $< -o $@

$(BUILD)/obj/kernel/ipc/%.c.o: src/kernel/ipc/%.c | dirs
	$(CLANG) $(KERNEL_CFLAGS) -c $< -o $@

$(BUILD)/obj/kernel/lib/%.c.o: src/kernel/lib/%.c | dirs
	$(CLANG) $(KERNEL_CFLAGS) -c $< -o $@

$(BUILD)/obj/kernel/proc/%.c.o: src/kernel/proc/%.c | dirs
	$(CLANG) $(KERNEL_CFLAGS) -c $< -o $@

$(BUILD)/obj/kernel/drivers/%.c.o: src/kernel/drivers/%.c | dirs
	$(CLANG) $(KERNEL_CFLAGS) -c $< -o $@

LWIP_CFLAGS := $(KERNEL_CFLAGS) -Wno-unused-value -Wno-int-to-pointer-cast -Wno-pragma-pack

$(BUILD)/obj/kernel/net/lwip/%.c.o: src/kernel/net/lwip/%.c | dirs
	$(CLANG) $(LWIP_CFLAGS) -c $< -o $@

$(BUILD)/obj/kernel/net/lwip/core/%.c.o: src/kernel/net/lwip/core/%.c | dirs
	$(CLANG) $(LWIP_CFLAGS) -c $< -o $@

$(BUILD)/obj/kernel/net/lwip/core/ipv4/%.c.o: src/kernel/net/lwip/core/ipv4/%.c | dirs
	$(CLANG) $(LWIP_CFLAGS) -c $< -o $@

$(BUILD)/obj/kernel/net/lwip/api/%.c.o: src/kernel/net/lwip/api/%.c | dirs
	$(CLANG) $(LWIP_CFLAGS) -c $< -o $@

$(BUILD)/obj/kernel/net/lwip/netif/%.c.o: src/kernel/net/lwip/netif/%.c | dirs
	$(CLANG) $(LWIP_CFLAGS) -c $< -o $@

$(BUILD)/obj/kernel/net/%.c.o: src/kernel/net/%.c | dirs
	$(CLANG) $(KERNEL_CFLAGS) -c $< -o $@

$(BUILD)/obj/kernel/%.c.o: src/kernel/%.c | dirs
	$(CLANG) $(KERNEL_CFLAGS) -c $< -o $@

$(BUILD)/obj/boot/%.c.o: src/boot/%.c | dirs
	$(CLANG) $(LOADER_CFLAGS) -c $< -o $@

$(BUILD)/obj/boot/%.S.o: src/boot/%.S | dirs
	$(CLANG) $(LOADER_CFLAGS) -c $< -o $@

kernel: $(KERNEL)

$(KERNEL_CONFIG): | dirs
	@rm -f $(BUILD)/.config-user-init-*
	@touch $@

$(KERNEL): cert $(KERNEL_LINK_OBJS) $(KERNEL_CONFIG) src/kernel/arch/x86_64/linker.ld | dirs
	$(LDLLD) -nostdlib -static -T src/kernel/arch/x86_64/linker.ld -o $@ $(KERNEL_LINK_OBJS)
	@printf 'KERNEL %s\n' '$@'

loader: $(LOADER)

$(LOADER): cert $(BOOT_OBJS) | dirs
	$(LDLLD) -flavor link -subsystem:efi_application -entry:efi_main -out:$@ $(BOOT_OBJS)
	@printf 'LOADER %s\n' '$@'

user:
	$(MAKE) -C user

kernel-user: cert
	$(MAKE) WITH_USER_INIT=1 kernel

image-user: cert
	$(MAKE) WITH_USER_INIT=1 image

USER_ELF_SRCS := user/apps/init.mm user/apps/abi_test.c user/apps/hello.c user/apps/sh.c user/apps/echo.c user/apps/cat.c user/apps/ls.c user/apps/env.c user/apps/mkdir.c user/apps/rm.c user/apps/touch.c user/apps/pwd.c user/apps/uname.c user/apps/true.c user/apps/false.c user/apps/fbinfo.c user/apps/fbtest.c user/apps/xfetch.c user/apps/cc.c user/apps/cxx.c user/apps/pkg.c user/apps/inflate.h \
                  user/lib/syscall.S user/lib/libc_min.c user/lib/jpeg.c \
                  user/include/sys/syscall.h user/user.ld

$(BUILD)/user/init.elf $(ABI_TEST) $(HELLO_TEST) $(SHELL_BIN) $(ECHO_BIN) $(CAT_BIN) $(LS_BIN) $(ENV_BIN) $(MKDIR_BIN) $(RM_BIN) $(TOUCH_BIN) $(PWD_BIN) $(UNAME_BIN) $(TRUE_BIN) $(FALSE_BIN) $(FBINFO_BIN) $(FBTEST_BIN) $(XFETCH_BIN) $(CCWRAP_BIN) $(CXXWRAP_BIN) $(PKG_BIN): $(USER_ELF_SRCS) | dirs
	$(MAKE) -C user

# Vendored prebuilt Toybox (static musl x86_64).  The binary and the exact
# recipe/config/stubs used to build it live under user/vendor/toybox/ so
# image builds never depend on a /tmp checkout.
TOYBOX_VENDOR := user/vendor/toybox/toybox
$(TOYBOX_BIN): $(TOYBOX_VENDOR) | dirs
	cp $< $@

# Mach-O smoke test is generated by a host Python script (no musl needed).
$(DARWIN_TEST): scripts/gen_macho_test.py | dirs
	python3 $< $@

ifneq ($(MUSL_CC),)
# musl-built extra test binaries.  Sources are in user/apps (in-repo).
MUSL_EXTRA_DEPS  := $(MUSL_TEST) $(DYN_TEST) $(SHM_TEST) $(IPC_TEST)
MUSL_EXTRA_SPECS := /bin/musl_test=$(MUSL_TEST) /bin/dyn_hello=$(DYN_TEST) /bin/shm_test=$(SHM_TEST) /bin/ipc_test=$(IPC_TEST)

$(MUSL_TEST): user/apps/musl_test.c | dirs
	$(MUSL_CC) -static -no-pie -o $@ $<

# Dynamic (non-static) build: exercises the PT_INTERP -> ld-musl path.
$(DYN_TEST): user/apps/dyn_hello.c | dirs
	$(MUSL_CC) -no-pie -o $@ $<

$(SHM_TEST): user/apps/shm_test.c | dirs
	$(MUSL_CC) -static -o $@ $<

$(IPC_TEST): user/apps/ipc_test.c | dirs
	$(MUSL_CC) -static -o $@ $<
else
MUSL_EXTRA_DEPS  :=
MUSL_EXTRA_SPECS :=
endif

$(INITRAMFS_BIN): $(BUILD)/user/init.elf $(ABI_TEST) $(HELLO_TEST) $(SHELL_BIN) $(ECHO_BIN) $(CAT_BIN) $(LS_BIN) $(ENV_BIN) $(MKDIR_BIN) $(RM_BIN) $(TOUCH_BIN) $(PWD_BIN) $(UNAME_BIN) $(TRUE_BIN) $(FALSE_BIN) $(FBINFO_BIN) $(FBTEST_BIN) $(XFETCH_BIN) $(CCWRAP_BIN) $(CXXWRAP_BIN) $(PKG_BIN) $(TOYBOX_BIN) $(DARWIN_TEST) $(MUSL_EXTRA_DEPS) user/data/hello.txt scripts/make_initramfs.py Makefile | dirs
	@extra=""; \
	if [ -n "$(MUSL_CC)" ]; then \
		if [ -f /lib/ld-musl-x86_64.so.1 ]; then extra="$$extra /lib/ld-musl-x86_64.so.1=/lib/ld-musl-x86_64.so.1"; fi; \
		if [ -f /usr/lib/musl/lib/libc.so ]; then extra="$$extra /lib/libc.so=/usr/lib/musl/lib/libc.so"; fi; \
	fi; \
	python3 scripts/make_initramfs.py $@ $$extra \
		/init=$(BUILD)/user/init.elf /bin/abi_test=$(ABI_TEST) /bin/hello=$(HELLO_TEST) /bin/sh=$(SHELL_BIN) /bin/echo=$(ECHO_BIN) /bin/cat=$(CAT_BIN) /bin/ls=$(LS_BIN) /bin/env=$(ENV_BIN) /bin/mkdir=$(MKDIR_BIN) /bin/rm=$(RM_BIN) /bin/touch=$(TOUCH_BIN) /bin/pwd=$(PWD_BIN) /bin/uname=$(UNAME_BIN) /bin/true=$(TRUE_BIN) /bin/false=$(FALSE_BIN) /bin/fbinfo=$(FBINFO_BIN) /bin/fbtest=$(FBTEST_BIN) /bin/xfetch=$(XFETCH_BIN) /bin/cc=$(CCWRAP_BIN) /bin/c++=$(CXXWRAP_BIN) /bin/pkg=$(PKG_BIN) /bin/darwin_test=$(DARWIN_TEST) /bin/toybox=$(TOYBOX_BIN) $(MUSL_EXTRA_SPECS) /etc/hello.txt=user/data/hello.txt

$(BUILD)/initramfs.o: $(INITRAMFS_BIN) | dirs
	$(OBJCOPY) -I binary -O elf64-x86-64 -B i386:x86-64 $< $@

image: all
	@./scripts/make_image.sh $(LOADER) $(KERNEL) $(IMG)
	@printf 'IMAGE %s\n' '$(IMG)'

run: image
	@./scripts/run_qemu.sh $(IMG)

clean: clean-arm
	rm -rf $(BUILD)

# =====================================================================
# ARM (aarch64) port — separate from x86_64; nothing shared is modified.
# =====================================================================
ARM_CLANG ?= clang
ARM_LD ?= ld.lld
ARM_OBJCOPY ?= objcopy
ARM_BUILD := build/arm
ARM_KERNEL := $(ARM_BUILD)/kernel-aarch64.elf

ARM_KERNEL_CFLAGS := -Wall -Wextra -Werror -std=c11 -O2 -g \
	--target=aarch64-unknown-none-elf -ffreestanding -fno-stack-protector \
	-fno-pic -fno-omit-frame-pointer \
	-Isrc/kernel/include -Isrc/kernel/arch/aarch64/include \
	-Isrc/kernel/net -Isrc/kernel/net/lwip/include -Isrc/kernel/net/lwip_port \
	-DKERNEL -DNO_SYS=0 -Wno-pragma-pack

ARM_KERNEL_SRCS := \
	src/kernel/arch/aarch64/entry.S \
	src/kernel/arch/aarch64/context.S \
	src/kernel/arch/aarch64/irq.S \
	src/kernel/arch/aarch64/gic.c \
	src/kernel/arch/aarch64/mmu.c \
	src/kernel/arch/aarch64/serial.c \
	src/kernel/arch/aarch64/smp.c \
	src/kernel/arch/aarch64/syscall_entry.S \
	src/kernel/arch/aarch64/syscall_dispatch.c \
	src/kernel/arch/aarch64/timer.c \
	src/kernel/exec/elf.c \
	src/kernel/exec/macho.c \
	src/kernel/exec/initramfs.c \
	src/kernel/fs/vfs.c \
	src/kernel/fs/initramfs_fs.c \
	src/kernel/fs/procfs.c \
	src/kernel/fs/ramfs.c \
	src/kernel/fs/pipe.c \
	src/kernel/fs/eventpoll.c \
	src/kernel/fs/squashfs.c \
	src/kernel/drivers/fbcon.c \
	src/kernel/drivers/gfx.c \
	src/kernel/drivers/kms.c \
	src/kernel/lib/string.c \
	src/kernel/lib/decompress.c \
	src/kernel/arch/aarch64/kmain.c \
	src/kernel/arch/aarch64/sched.c \
	src/kernel/arch/aarch64/stubs.c

ARM_KERNEL_OBJS := $(patsubst src/%,$(ARM_BUILD)/obj/%.o,$(ARM_KERNEL_SRCS))

.PHONY: kernel-arm image-arm run-arm user-arm clean-arm dirs-arm

dirs-arm:
	@mkdir -p $(ARM_BUILD)/obj/boot $(ARM_BUILD)/obj/kernel/arch/aarch64 \
		$(ARM_BUILD)/obj/kernel/exec $(ARM_BUILD)/obj/kernel/mm \
		$(ARM_BUILD)/obj/kernel/lib $(ARM_BUILD)/obj/kernel/proc \
		$(ARM_BUILD)/obj/kernel/fs $(ARM_BUILD)/obj/kernel/drivers \
		$(ARM_BUILD)/obj/kernel/net $(ARM_BUILD)/obj/kernel/net/lwip_port \
		$(ARM_BUILD)/obj/kernel/net/lwip/core \
		$(ARM_BUILD)/obj/kernel/net/lwip/core/ipv4 \
		$(ARM_BUILD)/obj/kernel/net/lwip/api \
		$(ARM_BUILD)/obj/kernel/net/lwip/netif

$(ARM_BUILD)/obj/kernel/arch/aarch64/%.S.o: src/kernel/arch/aarch64/%.S | dirs-arm
	$(ARM_CLANG) $(ARM_KERNEL_CFLAGS) -c $< -o $@

$(ARM_BUILD)/obj/kernel/arch/aarch64/%.c.o: src/kernel/arch/aarch64/%.c | dirs-arm
	$(ARM_CLANG) $(ARM_KERNEL_CFLAGS) -c $< -o $@

$(ARM_BUILD)/obj/kernel/exec/%.c.o: src/kernel/exec/%.c | dirs-arm
	$(ARM_CLANG) $(ARM_KERNEL_CFLAGS) -c $< -o $@

$(ARM_BUILD)/obj/kernel/fs/%.c.o: src/kernel/fs/%.c | dirs-arm
	$(ARM_CLANG) $(ARM_KERNEL_CFLAGS) -c $< -o $@

$(ARM_BUILD)/obj/kernel/lib/%.c.o: src/kernel/lib/%.c | dirs-arm
	$(ARM_CLANG) $(ARM_KERNEL_CFLAGS) -c $< -o $@

$(ARM_BUILD)/obj/kernel/%.c.o: src/kernel/%.c | dirs-arm
	$(ARM_CLANG) $(ARM_KERNEL_CFLAGS) -c $< -o $@

kernel-arm: $(ARM_KERNEL)

$(ARM_KERNEL): cert $(ARM_KERNEL_OBJS) src/kernel/arch/aarch64/linker.ld | dirs-arm
	$(ARM_LD) -nostdlib -static -T src/kernel/arch/aarch64/linker.ld -o $@ $(ARM_KERNEL_OBJS)
	@printf 'ARM KERNEL %s\n' '$@'

image-arm: kernel-arm user-arm
	@./scripts/make_image.sh $(ARM_BUILD)/BOOTAA64.EFI $(ARM_KERNEL) $(ARM_BUILD)/os-arm.img 2>/dev/null || \
		(cp $(ARM_KERNEL) $(ARM_BUILD)/kernel-arm.elf && printf 'ARM IMAGE %s\n' '$(ARM_BUILD)/kernel-arm.elf')

run-arm: image-arm
	@qemu-system-aarch64 -machine virt -cpu cortex-a57 -machine virtualization=true -smp 4 \
		-kernel $(ARM_KERNEL) -nographic 2>&1 | head -40

user-arm:
	$(MAKE) -C user ARCH=aarch64

clean-arm:
	rm -rf $(ARM_BUILD)

print-%:
	@echo '$($*)'
