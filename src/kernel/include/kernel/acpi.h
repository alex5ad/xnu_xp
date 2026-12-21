#pragma once
#include <kernel/types.h>
#include <kernel/bootinfo.h>

struct acpi_rsdp {
    char signature[8];
    uint8_t checksum;
    char oemid[6];
    uint8_t revision;
    uint32_t rsdt_address;
    uint32_t length;
    uint64_t xsdt_address;
    uint8_t ext_checksum;
    uint8_t reserved[3];
} __attribute__((packed));

struct acpi_sdt_header {
    char signature[4];
    uint32_t length;
    uint8_t revision;
    uint8_t checksum;
    char oemid[6];
    char oem_table_id[8];
    uint32_t oem_revision;
    uint32_t creator_id;
    uint32_t creator_revision;
} __attribute__((packed));

struct acpi_madt {
    struct acpi_sdt_header hdr;
    uint32_t lapic_addr;
    uint32_t flags;
} __attribute__((packed));

#define MADT_TYPE_LAPIC 0
#define MADT_TYPE_IOAPIC 1
#define MADT_TYPE_ISO 2
#define MADT_TYPE_NMI 4
#define MADT_TYPE_LAPIC_OVERRIDE 5
#define MADT_TYPE_X2APIC 9

struct madt_entry_hdr { uint8_t type; uint8_t length; } __attribute__((packed));
struct madt_lapic { struct madt_entry_hdr hdr; uint8_t cpu_id; uint8_t apic_id; uint32_t flags; } __attribute__((packed));
struct madt_ioapic { struct madt_entry_hdr hdr; uint8_t ioapic_id; uint8_t reserved; uint32_t ioapic_addr; uint32_t gsi_base; } __attribute__((packed));
struct madt_iso { struct madt_entry_hdr hdr; uint8_t bus; uint8_t source; uint32_t gsi; uint16_t flags; } __attribute__((packed));
struct madt_lapic_override { struct madt_entry_hdr hdr; uint16_t reserved; uint64_t lapic_addr; } __attribute__((packed));
struct madt_x2apic { struct madt_entry_hdr hdr; uint16_t reserved; uint32_t x2apic_id; uint32_t flags; uint32_t acpi_uid; } __attribute__((packed));

#define MAX_CPUS 64
#define MAX_IOAPICS 4
#define MAX_ISO 16

struct cpu_info {
    uint8_t apic_id;
    uint8_t cpu_id;
    uint8_t present;
    uint8_t bsp;
    uint8_t online;
};

struct ioapic_info {
    uint8_t id;
    uint32_t addr;
    uint32_t gsi_base;
    uint32_t gsi_count;
    uint8_t present;
};

struct iso_info {
    uint8_t source;
    uint32_t gsi;
    uint16_t flags;
    uint8_t present;
};

struct acpi_info {
    uint64_t rsdp;
    uint64_t lapic_addr;
    struct cpu_info cpus[MAX_CPUS];
    uint32_t cpu_count;
    uint32_t bsp_index;
    struct ioapic_info ioapics[MAX_IOAPICS];
    uint32_t ioapic_count;
    struct iso_info isos[MAX_ISO];
    uint32_t iso_count;
};

extern struct acpi_info g_acpi;

int acpi_init(struct bootinfo *bi);
const struct acpi_sdt_header *acpi_find_sdt(const char sig[4]);
