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

.PHONY: all clean dirs
all: $(BUILD)/init.elf $(BUILD)/abi_test.elf $(BUILD)/hello.elf $(BUILD)/sh.elf

dirs:
	@mkdir -p $(BUILD)/crt $(BUILD)/lib $(BUILD)/apps

$(BUILD)/crt/crt0.o: crt/crt0.S | dirs
	$(CLANG) $(CFLAGS) -c $< -o $@

$(BUILD)/lib/syscall.o: lib/syscall.S | dirs
	$(CLANG) $(CFLAGS) -c $< -o $@

$(BUILD)/lib/libc_min.o: lib/libc_min.c | dirs
	$(CLANG) $(CFLAGS) -c $< -o $@

$(BUILD)/apps/init.o: apps/init.mm | dirs
	$(CLANGXX) $(CXXFLAGS) -x objective-c++ -c $< -o $@

$(BUILD)/apps/abi_test.o: apps/abi_test.c | dirs
	$(CLANG) $(CFLAGS) -c $< -o $@

$(BUILD)/apps/hello.o: apps/hello.c | dirs
	$(CLANG) $(CFLAGS) -c $< -o $@

$(BUILD)/apps/sh.o: apps/sh.c | dirs
	$(CLANG) $(CFLAGS) -c $< -o $@

$(BUILD)/init.elf: $(INIT_OBJS) user.ld | dirs
	$(LD) -nostdlib -static -T user.ld -o $@ $(INIT_OBJS)

$(BUILD)/abi_test.elf: $(ABI_OBJS) user.ld | dirs
	$(LD) -nostdlib -static -T user.ld -o $@ $(ABI_OBJS)

$(BUILD)/hello.elf: $(HELLO_OBJS) user.ld | dirs
	$(LD) -nostdlib -static -T user.ld -o $@ $(HELLO_OBJS)

$(BUILD)/sh.elf: $(SH_OBJS) user.ld | dirs
	$(LD) -nostdlib -static -T user.ld -o $@ $(SH_OBJS)

clean:
	rm -rf $(BUILD)
