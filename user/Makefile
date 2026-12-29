CLANG ?= clang
CLANGXX ?= clang++
ifeq ($(origin LD),default)
LD := ld.lld
endif

BUILD := ../build/user

CFLAGS := --target=x86_64-unknown-none-elf -ffreestanding -fno-stack-protector \
	-fno-pic -mno-red-zone -Wall -Wextra -O2 -g -Iinclude

CXXFLAGS := $(CFLAGS) -std=c++17 -fno-exceptions -fno-rtti \
	-fno-objc-arc -fobjc-runtime=gcc

INIT_OBJS := \
	$(BUILD)/crt/crt0.o \
	$(BUILD)/lib/syscall.o \
	$(BUILD)/lib/libc_min.o \
	$(BUILD)/apps/init.o

ABI_OBJS := \
	$(BUILD)/crt/crt0.o \
	$(BUILD)/lib/syscall.o \
	$(BUILD)/lib/libc_min.o \
	$(BUILD)/apps/abi_test.o

HELLO_OBJS := \
	$(BUILD)/crt/crt0.o \
	$(BUILD)/lib/syscall.o \
	$(BUILD)/lib/libc_min.o \
	$(BUILD)/apps/hello.o

SH_OBJS := \
	$(BUILD)/crt/crt0.o \
	$(BUILD)/lib/syscall.o \
	$(BUILD)/lib/libc_min.o \
	$(BUILD)/apps/sh.o

ECHO_OBJS := \
	$(BUILD)/crt/crt0.o \
	$(BUILD)/lib/syscall.o \
	$(BUILD)/lib/libc_min.o \
	$(BUILD)/apps/echo.o

CAT_OBJS := \
	$(BUILD)/crt/crt0.o \
	$(BUILD)/lib/syscall.o \
	$(BUILD)/lib/libc_min.o \
	$(BUILD)/apps/cat.o

PKG_OBJS := \
	$(BUILD)/crt/crt0.o \
	$(BUILD)/lib/syscall.o \
	$(BUILD)/lib/libc_min.o \
	$(BUILD)/apps/pkg.o

LS_OBJS := \
	$(BUILD)/crt/crt0.o \
	$(BUILD)/lib/syscall.o \
	$(BUILD)/lib/libc_min.o \
	$(BUILD)/apps/ls.o

ENV_OBJS := \
	$(BUILD)/crt/crt0.o \
	$(BUILD)/lib/syscall.o \
	$(BUILD)/lib/libc_min.o \
	$(BUILD)/apps/env.o

MKDIR_OBJS := $(BUILD)/crt/crt0.o $(BUILD)/lib/syscall.o $(BUILD)/lib/libc_min.o $(BUILD)/apps/mkdir.o
RM_OBJS := $(BUILD)/crt/crt0.o $(BUILD)/lib/syscall.o $(BUILD)/lib/libc_min.o $(BUILD)/apps/rm.o
TOUCH_OBJS := $(BUILD)/crt/crt0.o $(BUILD)/lib/syscall.o $(BUILD)/lib/libc_min.o $(BUILD)/apps/touch.o
PWD_OBJS := $(BUILD)/crt/crt0.o $(BUILD)/lib/syscall.o $(BUILD)/lib/libc_min.o $(BUILD)/apps/pwd.o
UNAME_OBJS := $(BUILD)/crt/crt0.o $(BUILD)/lib/syscall.o $(BUILD)/lib/libc_min.o $(BUILD)/apps/uname.o
TRUE_OBJS := $(BUILD)/crt/crt0.o $(BUILD)/lib/syscall.o $(BUILD)/lib/libc_min.o $(BUILD)/apps/true.o
FALSE_OBJS := $(BUILD)/crt/crt0.o $(BUILD)/lib/syscall.o $(BUILD)/lib/libc_min.o $(BUILD)/apps/false.o
FBINFO_OBJS := $(BUILD)/crt/crt0.o $(BUILD)/lib/syscall.o $(BUILD)/lib/libc_min.o $(BUILD)/apps/fbinfo.o
FBTEST_OBJS := $(BUILD)/crt/crt0.o $(BUILD)/lib/syscall.o $(BUILD)/lib/libc_min.o $(BUILD)/apps/fbtest.o
XFETCH_OBJS := $(BUILD)/crt/crt0.o $(BUILD)/lib/syscall.o $(BUILD)/lib/libc_min.o $(BUILD)/apps/xfetch.o $(BUILD)/lib/jpeg.o $(BUILD)/logo_primary.o
CCWRAP_OBJS := $(BUILD)/crt/crt0.o $(BUILD)/lib/syscall.o $(BUILD)/lib/libc_min.o $(BUILD)/apps/cc.o
CXXWRAP_OBJS := $(BUILD)/crt/crt0.o $(BUILD)/lib/syscall.o $(BUILD)/lib/libc_min.o $(BUILD)/apps/cxx.o

.PHONY: all clean dirs
all: $(BUILD)/init.elf $(BUILD)/abi_test.elf $(BUILD)/hello.elf $(BUILD)/sh.elf $(BUILD)/echo.elf $(BUILD)/cat.elf $(BUILD)/ls.elf $(BUILD)/env.elf $(BUILD)/mkdir.elf $(BUILD)/rm.elf $(BUILD)/touch.elf $(BUILD)/pwd.elf $(BUILD)/uname.elf $(BUILD)/true.elf $(BUILD)/false.elf $(BUILD)/fbinfo.elf $(BUILD)/fbtest.elf $(BUILD)/xfetch.elf $(BUILD)/cc.elf $(BUILD)/cxx.elf $(BUILD)/pkg.elf

dirs:
	@mkdir -p $(BUILD)/crt $(BUILD)/lib $(BUILD)/apps

$(BUILD)/crt/crt0.o: crt/crt0.S | dirs
	$(CLANG) $(CFLAGS) -c $< -o $@

$(BUILD)/lib/syscall.o: lib/syscall.S | dirs
	$(CLANG) $(CFLAGS) -c $< -o $@

$(BUILD)/lib/libc_min.o: lib/libc_min.c | dirs
	$(CLANG) $(CFLAGS) -c $< -o $@

$(BUILD)/lib/gfx.o: lib/gfx.c | dirs
	$(CLANG) $(CFLAGS) -c $< -o $@

$(BUILD)/lib/drm.o: lib/drm.c | dirs
	$(CLANG) $(CFLAGS) -c $< -o $@

$(BUILD)/apps/init.o: apps/init.mm | dirs
	$(CLANGXX) $(CXXFLAGS) -x objective-c++ -c $< -o $@

$(BUILD)/apps/abi_test.o: apps/abi_test.c | dirs
	$(CLANG) $(CFLAGS) -c $< -o $@

$(BUILD)/apps/hello.o: apps/hello.c | dirs
	$(CLANG) $(CFLAGS) -c $< -o $@

$(BUILD)/apps/sh.o: apps/sh.c | dirs
	$(CLANG) $(CFLAGS) -c $< -o $@

$(BUILD)/apps/echo.o: apps/echo.c | dirs
	$(CLANG) $(CFLAGS) -c $< -o $@

$(BUILD)/apps/cat.o: apps/cat.c | dirs
	$(CLANG) $(CFLAGS) -c $< -o $@

$(BUILD)/apps/ls.o: apps/ls.c | dirs
	$(CLANG) $(CFLAGS) -c $< -o $@

$(BUILD)/apps/env.o: apps/env.c | dirs
	$(CLANG) $(CFLAGS) -c $< -o $@

$(BUILD)/apps/mkdir.o: apps/mkdir.c | dirs
	$(CLANG) $(CFLAGS) -c $< -o $@

$(BUILD)/apps/rm.o: apps/rm.c | dirs
	$(CLANG) $(CFLAGS) -c $< -o $@

$(BUILD)/apps/touch.o: apps/touch.c | dirs
	$(CLANG) $(CFLAGS) -c $< -o $@

$(BUILD)/apps/pwd.o: apps/pwd.c | dirs
	$(CLANG) $(CFLAGS) -c $< -o $@

$(BUILD)/apps/uname.o: apps/uname.c | dirs
	$(CLANG) $(CFLAGS) -c $< -o $@

$(BUILD)/apps/true.o: apps/true.c | dirs
	$(CLANG) $(CFLAGS) -c $< -o $@

$(BUILD)/apps/false.o: apps/false.c | dirs
	$(CLANG) $(CFLAGS) -c $< -o $@

$(BUILD)/apps/fbinfo.o: apps/fbinfo.c | dirs
	$(CLANG) $(CFLAGS) -c $< -o $@

$(BUILD)/apps/fbtest.o: apps/fbtest.c | dirs
	$(CLANG) $(CFLAGS) -c $< -o $@

$(BUILD)/apps/xfetch.o: apps/xfetch.c | dirs
	$(CLANG) $(CFLAGS) -c $< -o $@

$(BUILD)/lib/jpeg.o: lib/jpeg.c | dirs
	$(CLANG) $(CFLAGS) -c $< -o $@

$(BUILD)/logo_primary.o: ../assets/logos/logo_primary.jpeg | dirs
	objcopy -I binary -O elf64-x86-64 -B i386:x86-64 $< $@

$(BUILD)/apps/pkg.o: apps/pkg.c | dirs
	$(CLANG) $(CFLAGS) -c $< -o $@

$(BUILD)/apps/cc.o: apps/cc.c | dirs
	$(CLANG) $(CFLAGS) -c $< -o $@

$(BUILD)/apps/cxx.o: apps/cxx.c | dirs
	$(CLANG) $(CFLAGS) -c $< -o $@

$(BUILD)/init.elf: $(INIT_OBJS) user.ld | dirs
	$(LD) -nostdlib -static -T user.ld -o $@ $(INIT_OBJS)

$(BUILD)/abi_test.elf: $(ABI_OBJS) user.ld | dirs
	$(LD) -nostdlib -static -T user.ld -o $@ $(ABI_OBJS)

$(BUILD)/hello.elf: $(HELLO_OBJS) user.ld | dirs
	$(LD) -nostdlib -static -T user.ld -o $@ $(HELLO_OBJS)

$(BUILD)/sh.elf: $(SH_OBJS) user.ld | dirs
	$(LD) -nostdlib -static -T user.ld -o $@ $(SH_OBJS)

$(BUILD)/echo.elf: $(ECHO_OBJS) user.ld | dirs
	$(LD) -nostdlib -static -T user.ld -o $@ $(ECHO_OBJS)

$(BUILD)/cat.elf: $(CAT_OBJS) user.ld | dirs
	$(LD) -nostdlib -static -T user.ld -o $@ $(CAT_OBJS)

$(BUILD)/ls.elf: $(LS_OBJS) user.ld | dirs
	$(LD) -nostdlib -static -T user.ld -o $@ $(LS_OBJS)

$(BUILD)/env.elf: $(ENV_OBJS) user.ld | dirs
	$(LD) -nostdlib -static -T user.ld -o $@ $(ENV_OBJS)

$(BUILD)/mkdir.elf: $(MKDIR_OBJS) user.ld | dirs
	$(LD) -nostdlib -static -T user.ld -o $@ $(MKDIR_OBJS)

$(BUILD)/rm.elf: $(RM_OBJS) user.ld | dirs
	$(LD) -nostdlib -static -T user.ld -o $@ $(RM_OBJS)

$(BUILD)/touch.elf: $(TOUCH_OBJS) user.ld | dirs
	$(LD) -nostdlib -static -T user.ld -o $@ $(TOUCH_OBJS)

$(BUILD)/pwd.elf: $(PWD_OBJS) user.ld | dirs
	$(LD) -nostdlib -static -T user.ld -o $@ $(PWD_OBJS)

$(BUILD)/uname.elf: $(UNAME_OBJS) user.ld | dirs
	$(LD) -nostdlib -static -T user.ld -o $@ $(UNAME_OBJS)

$(BUILD)/true.elf: $(TRUE_OBJS) user.ld | dirs
	$(LD) -nostdlib -static -T user.ld -o $@ $(TRUE_OBJS)

$(BUILD)/false.elf: $(FALSE_OBJS) user.ld | dirs
	$(LD) -nostdlib -static -T user.ld -o $@ $(FALSE_OBJS)

$(BUILD)/fbinfo.elf: $(FBINFO_OBJS) user.ld | dirs
	$(LD) -nostdlib -static -T user.ld -o $@ $(FBINFO_OBJS)

$(BUILD)/fbtest.elf: $(FBTEST_OBJS) user.ld | dirs
	$(LD) -nostdlib -static -T user.ld -o $@ $(FBTEST_OBJS)

$(BUILD)/xfetch.elf: $(XFETCH_OBJS) user.ld | dirs
	$(LD) -nostdlib -static -T user.ld -o $@ $(XFETCH_OBJS)

$(BUILD)/pkg.elf: $(PKG_OBJS) user.ld | dirs
	$(LD) -nostdlib -static -T user.ld -o $@ $(PKG_OBJS)

$(BUILD)/cc.elf: $(CCWRAP_OBJS) user.ld | dirs
	$(LD) -nostdlib -static -T user.ld -o $@ $(CCWRAP_OBJS)

$(BUILD)/cxx.elf: $(CXXWRAP_OBJS) user.ld | dirs
	$(LD) -nostdlib -static -T user.ld -o $@ $(CXXWRAP_OBJS)

clean:
	rm -rf $(BUILD)

# =====================================================================
# ARM (aarch64) userspace — separate from x86_64; nothing shared modified.
# Activated via: make -C user ARCH=aarch64  (or make user-arm from root)
# =====================================================================
ifeq ($(ARCH),aarch64)
ARM_BUILD := ../build/user/arm
ARM_CLANG := clang
ARM_LD := ld.lld

ARM_CFLAGS := --target=aarch64-unknown-none-elf -ffreestanding -fno-stack-protector \
	-fno-pic -Wall -Wextra -O2 -g -Iinclude

ARM_CXXFLAGS := $(ARM_CFLAGS) -std=c++17 -fno-exceptions -fno-rtti \
	-fno-objc-arc -fobjc-runtime=gcc

ARM_CRT0 := $(ARM_BUILD)/crt/crt0.o
ARM_SYSCALL := $(ARM_BUILD)/lib/syscall.o
ARM_LIBC := $(ARM_BUILD)/lib/libc_min.o

ARM_APPS := init hello abi_test sh echo cat ls env mkdir rm touch pwd uname true false fbinfo fbtest pkg cc cxx

ARM_OBJS := \
	$(ARM_BUILD)/crt/crt0.o \
	$(ARM_BUILD)/lib/syscall.o \
	$(ARM_BUILD)/lib/libc_min.o

.PHONY: user-arm arm-clean

all: user-arm

user-arm: $(foreach app,$(ARM_APPS),$(ARM_BUILD)/$(app).elf)

$(ARM_BUILD)/crt/crt0.o: arch/aarch64/crt0.S | dirs-arm
	$(ARM_CLANG) $(ARM_CFLAGS) -c $< -o $@

$(ARM_BUILD)/lib/syscall.o: arch/aarch64/syscall.S | dirs-arm
	$(ARM_CLANG) $(ARM_CFLAGS) -c $< -o $@

$(ARM_BUILD)/lib/libc_min.o: lib/libc_min.c | dirs-arm
	$(ARM_CLANG) $(ARM_CFLAGS) -c $< -o $@

$(ARM_BUILD)/apps/%.o: apps/%.c | dirs-arm
	$(ARM_CLANG) $(ARM_CFLAGS) -c $< -o $@

$(ARM_BUILD)/apps/%.o: apps/%.mm | dirs-arm
	$(ARM_CLANG) $(ARM_CXXFLAGS) -x objective-c++ -c $< -o $@

define ARM_ELF_RULE
$(ARM_BUILD)/$(1).elf: $(ARM_OBJS) $(ARM_BUILD)/apps/$(1).o user.ld | dirs-arm
	$(ARM_LD) -nostdlib -static -T user.ld -o $$@ $$(ARM_OBJS) $(ARM_BUILD)/apps/$(1).o
endef

$(foreach app,$(ARM_APPS),$(eval $(call ARM_ELF_RULE,$(app))))

dirs-arm:
	@mkdir -p $(ARM_BUILD)/crt $(ARM_BUILD)/lib $(ARM_BUILD)/apps

arm-clean:
	rm -rf $(ARM_BUILD)
endif
