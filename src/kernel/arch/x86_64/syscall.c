#include <kernel/syscall.h>
#include <kernel/serial.h>
#include <stdint.h>

#define IA32_EFER   0xC0000080u
#define IA32_STAR   0xC0000081u
#define IA32_LSTAR  0xC0000082u
#define IA32_SFMASK 0xC0000084u

static inline void wrmsr(uint32_t msr, uint64_t v) {
    uint32_t lo = (uint32_t)v, hi = (uint32_t)(v >> 32);
    __asm__ volatile("wrmsr" :: "a"(lo), "d"(hi), "c"(msr));
}

static inline uint64_t rdmsr(uint32_t msr) {
    uint32_t lo, hi;
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(msr));
    return ((uint64_t)hi << 32) | lo;
}

extern void syscall_entry(void);

void syscall_init(void) {
    uint64_t efer = rdmsr(IA32_EFER);
    efer |= 1; /* SCE */
    wrmsr(IA32_EFER, efer);

    /* SYSRET (64-bit): CS = STAR[63:48] + 16 | 3, SS = STAR[63:48] + 8 | 3.
     * Our GDT has 64-bit user code at 0x20 and user data at 0x18, so the
     * STAR base must be 0x13 (not the final selector values). */
    uint64_t star = ((uint64_t)0x0013 << 48) | ((uint64_t)0x0008 << 32);
    wrmsr(IA32_STAR, star);
    wrmsr(IA32_LSTAR, (uint64_t)syscall_entry);
    wrmsr(IA32_SFMASK, 0x700); /* clear TF/IF/DF on syscall entry */
    serial_write("[syscall] MSRs configured (SCE/LSTAR)\n");
}
