#pragma once
#include <kernel/types.h>

void ioapic_init(void);
void ioapic_unmask_irq(uint8_t irq, uint8_t vector, uint8_t lapic_id);
void ioapic_mask_irq(uint8_t irq);
