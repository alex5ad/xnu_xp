#pragma once
#include <kernel/types.h>

void lapic_init(void);
void lapic_eoi(void);
uint32_t lapic_id(void);
void lapic_send_init(uint8_t apic_id);
void lapic_send_sipi(uint8_t apic_id, uint8_t vector);
void lapic_timer_init(uint8_t vector);
