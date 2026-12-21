#include <kernel/panic.h>
#include <kernel/serial.h>
#include "cpu.h"

void klog(const char *s) { serial_write(s); }
void klogf_u64(const char *prefix, uint64_t v) { serial_write(prefix); serial_write_hex64(v); serial_write("\n"); }

__attribute__((noreturn)) void panic(const char *msg, uint64_t code) {
    cli();
    serial_write("\n================ PANIC ================\n");
    serial_write(msg);
    serial_write("\ncode="); serial_write_hex64(code); serial_write("\n");
    serial_write("System halted.\n");
    cpu_halt_forever();
    __builtin_unreachable();
}
