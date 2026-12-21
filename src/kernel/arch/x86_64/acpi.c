#include <kernel/acpi.h>
#include <kernel/serial.h>
#include <kernel/panic.h>

struct acpi_info g_acpi;

static uint8_t checksum(const void *p, size_t len) {
    const uint8_t *b = (const uint8_t *)p;
    uint8_t sum = 0;
    for (size_t i = 0; i < len; i++) sum = (uint8_t)(sum + b[i]);
    return sum;
}

static int sig_eq(const char *a, const char *b, size_t n) {
    for (size_t i = 0; i < n; i++) if (a[i] != b[i]) return 0;
    return 1;
}

static uint64_t phys_to_hhdm(uint64_t phys) { return HHDM_BASE + phys; }

const struct acpi_sdt_header *acpi_find_sdt(const char sig[4]) {
    if (!g_acpi.rsdp) return NULL;
    struct acpi_rsdp *rsdp = (struct acpi_rsdp *)phys_to_hhdm(g_acpi.rsdp);
    if (rsdp->revision >= 2 && rsdp->xsdt_address) {
        struct acpi_sdt_header *xsdt = (struct acpi_sdt_header *)phys_to_hhdm(rsdp->xsdt_address);
        uint32_t entries = (xsdt->length - sizeof(*xsdt)) / 8;
        uint64_t *arr = (uint64_t *)((uint8_t *)xsdt + sizeof(*xsdt));
        for (uint32_t i = 0; i < entries; i++) {
            struct acpi_sdt_header *h = (struct acpi_sdt_header *)phys_to_hhdm(arr[i]);
            if (sig_eq(h->signature, sig, 4)) return h;
        }
    } else {
        struct acpi_sdt_header *rsdt = (struct acpi_sdt_header *)phys_to_hhdm((uint64_t)rsdp->rsdt_address);
        uint32_t entries = (rsdt->length - sizeof(*rsdt)) / 4;
        uint32_t *arr = (uint32_t *)((uint8_t *)rsdt + sizeof(*rsdt));
        for (uint32_t i = 0; i < entries; i++) {
            struct acpi_sdt_header *h = (struct acpi_sdt_header *)phys_to_hhdm((uint64_t)arr[i]);
            if (sig_eq(h->signature, sig, 4)) return h;
        }
    }
    return NULL;
}

static void parse_madt(const struct acpi_madt *madt) {
    g_acpi.lapic_addr = madt->lapic_addr;
    uint8_t *p = (uint8_t *)madt + sizeof(*madt);
    uint8_t *end = (uint8_t *)madt + madt->hdr.length;
    while (p + sizeof(struct madt_entry_hdr) <= end) {
        struct madt_entry_hdr *e = (struct madt_entry_hdr *)p;
        if (e->length < sizeof(*e) || p + e->length > end) break;

        if (e->type == MADT_TYPE_LAPIC && e->length >= sizeof(struct madt_lapic)) {
            struct madt_lapic *l = (struct madt_lapic *)p;
            if ((l->flags & 1) && g_acpi.cpu_count < MAX_CPUS) {
                struct cpu_info *c = &g_acpi.cpus[g_acpi.cpu_count++];
                c->apic_id = l->apic_id;
                c->cpu_id = l->cpu_id;
                c->present = 1;
                c->online = 0;
            }
        } else if (e->type == MADT_TYPE_X2APIC && e->length >= sizeof(struct madt_x2apic)) {
            struct madt_x2apic *l = (struct madt_x2apic *)p;
            if ((l->flags & 1) && g_acpi.cpu_count < MAX_CPUS) {
                struct cpu_info *c = &g_acpi.cpus[g_acpi.cpu_count++];
                c->apic_id = (uint8_t)l->x2apic_id; /* truncated for M1 LAPIC mode */
                c->cpu_id = (uint8_t)l->acpi_uid;
                c->present = 1;
                c->online = 0;
            }
        } else if (e->type == MADT_TYPE_IOAPIC && e->length >= sizeof(struct madt_ioapic)) {
            struct madt_ioapic *io = (struct madt_ioapic *)p;
            if (g_acpi.ioapic_count < MAX_IOAPICS) {
                struct ioapic_info *x = &g_acpi.ioapics[g_acpi.ioapic_count++];
                x->id = io->ioapic_id;
                x->addr = io->ioapic_addr;
                x->gsi_base = io->gsi_base;
                x->present = 1;
            }
        } else if (e->type == MADT_TYPE_ISO && e->length >= sizeof(struct madt_iso)) {
            struct madt_iso *iso = (struct madt_iso *)p;
            if (g_acpi.iso_count < MAX_ISO) {
                struct iso_info *s = &g_acpi.isos[g_acpi.iso_count++];
                s->source = iso->source;
                s->gsi = iso->gsi;
                s->flags = iso->flags;
                s->present = 1;
            }
        } else if (e->type == MADT_TYPE_LAPIC_OVERRIDE && e->length >= sizeof(struct madt_lapic_override)) {
            struct madt_lapic_override *o = (struct madt_lapic_override *)p;
            g_acpi.lapic_addr = (uint32_t)o->lapic_addr;
        }
        p += e->length;
    }
}

int acpi_init(struct bootinfo *bi) {
    for (size_t i = 0; i < sizeof(g_acpi); i++) ((uint8_t *)&g_acpi)[i] = 0;
    if (!bi->rsdp) {
        serial_write("[acpi] no RSDP provided\n");
        return -1;
    }
    g_acpi.rsdp = bi->rsdp;
    struct acpi_rsdp *rsdp = (struct acpi_rsdp *)phys_to_hhdm(bi->rsdp);
    if (!sig_eq(rsdp->signature, "RSD PTR ", 8)) {
        serial_write("[acpi] bad RSDP signature\n");
        return -1;
    }
    if (checksum(rsdp, 20) != 0) {
        serial_write("[acpi] bad RSDP checksum\n");
        return -1;
    }
    serial_write("[acpi] RSDP ok, rev="); serial_write_dec64(rsdp->revision); serial_write("\n");

    const struct acpi_sdt_header *madt_h = acpi_find_sdt("APIC");
    if (!madt_h) {
        serial_write("[acpi] MADT not found\n");
        return -1;
    }
    parse_madt((const struct acpi_madt *)madt_h);
    serial_write("[acpi] MADT parsed: cpus="); serial_write_dec64(g_acpi.cpu_count);
    serial_write(" ioapics="); serial_write_dec64(g_acpi.ioapic_count);
    serial_write(" lapic="); serial_write_hex64(g_acpi.lapic_addr); serial_write("\n");
    return 0;
}
