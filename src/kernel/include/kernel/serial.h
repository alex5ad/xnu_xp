#pragma once
#include <kernel/types.h>
void serial_init(void);
void serial_putc(char c);
void serial_write(const char *s);
void serial_write_hex64(uint64_t v);
void serial_write_dec64(uint64_t v);
int serial_getc(void);
int serial_rx_ready(void);
