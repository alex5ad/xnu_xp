# Desktop component build file
# Builds the desktop DE core components for xnu_xp

CC := clang
CFLAGS := -Wall -Wextra -ffreestanding -O2 \
    -target x86_64-unknown-none-elf \
    -Isrc/kernel/include \
    -Isrc/kernel/arch/x86_64/include \
    -DKERNEL

BUILD := /home/alex/Documents/xnu_xp/build

# Core source files
CORE_SRCS := core/launch.c core/menu.c core/ipc.c core/filer.c wm/wm.c

# Object files in build directory
CORE_OBJS := $(patsubst %,build/desktop/%.o,$(notdir $(CORE_SRCS)))

all: $(CORE_OBJS)

# Build rule: compile .c -> build/desktop/.o
build/desktop/%.o: core/%.c | dirs
	$(CC) $(CFLAGS) -c $< -o $@

# Window manager specific rule
build/desktop/wm.o: wm/wm.c | dirs
	$(CC) $(CFLAGS) -c $< -o $@

dirs:
	@mkdir -p build/desktop

clean:
	rm -rf build/desktop

install: all

.PHONY: all clean install dirs
