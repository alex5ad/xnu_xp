#include <kernel/serial.h>
#include <kernel/spinlock.h>
#include <kernel/fbcon.h>

static spinlock_t serial_lock = SPINLOCK_INIT;

static inline void outb(uint16_t port, uint8_t val) {
    __asm__ volatile ("outb %0, %1" : : "a"(val), "Nd"(port));
}
static inline uint8_t inb(uint16_t port) {
    uint8_t ret;
    __asm__ volatile ("inb %1, %0" : "=a"(ret) : "Nd"(port));
    return ret;
}

#define COM1 0x3F8

void serial_init(void) {
    outb(COM1 + 1, 0x00);
    outb(COM1 + 3, 0x80);
    outb(COM1 + 0, 0x03);
    outb(COM1 + 1, 0x00);
    outb(COM1 + 3, 0x03);
    outb(COM1 + 2, 0xC7);
    outb(COM1 + 4, 0x0B);
}

static int serial_tx_ready(void) { return inb(COM1 + 5) & 0x20; }

static void serial_putc_unlocked(char c) {
    while (!serial_tx_ready()) {}
    if (c == '\n') outb(COM1, '\r');
    outb(COM1, (uint8_t)c);
}

void serial_putc(char c) {
    uint64_t flags = spin_lock_irqsave(&serial_lock);
    serial_putc_unlocked(c);
    spin_unlock_irqrestore(&serial_lock, flags);
    if (fbcon_ready()) fbcon_putc(c);
}

static void serial_write_unlocked(const char *s) {
    for (; *s; s++) serial_putc_unlocked(*s);
}

void serial_write(const char *s) {
    uint64_t flags = spin_lock_irqsave(&serial_lock);
    serial_write_unlocked(s);
    spin_unlock_irqrestore(&serial_lock, flags);
    if (fbcon_ready()) fbcon_write(s, __builtin_strlen(s));
}

void serial_write_hex64(uint64_t v) {
    static const char *hex = "0123456789abcdef";
    char buf[19];
    buf[0] = '0'; buf[1] = 'x';
    for (int i = 0; i < 16; i++) buf[2 + i] = hex[(v >> ((15 - i) * 4)) & 0xF];
    char tmp[19];
    for (int i = 0; i < 18; i++) tmp[i] = buf[i];
    tmp[18] = 0;
    uint64_t flags = spin_lock_irqsave(&serial_lock);
    serial_write_unlocked(tmp);
    spin_unlock_irqrestore(&serial_lock, flags);
}

void serial_write_dec64(uint64_t v) {
    char buf[21];
    int i = 20;
    buf[i] = 0;
    if (v == 0) buf[--i] = '0';
    while (v > 0 && i > 0) { buf[--i] = (char)('0' + (v % 10)); v /= 10; }
    uint64_t flags = spin_lock_irqsave(&serial_lock);
    serial_write_unlocked(&buf[i]);
    spin_unlock_irqrestore(&serial_lock, flags);
}

/* Non-blocking receiver: -1 when no byte is waiting. */
int serial_getc(void) {
    if (!(inb(COM1 + 5) & 0x01)) return -1;
    return inb(COM1);
}

int serial_rx_ready(void) {
    return (inb(COM1 + 5) & 0x01) != 0;
}
