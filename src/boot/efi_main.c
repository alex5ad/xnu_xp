/*
 * Minimal UEFI loader for M0.
 * Loads \kernel.elf from the boot volume, loads PT_LOAD segments,
 * builds bootinfo with UEFI memory map, exits boot services, jumps to kernel.
 *
 * This is a freestanding loader (no gnu-efi). It uses the UEFI structures directly.
 */

#include <stdint.h>
#include <stddef.h>

typedef uint16_t CHAR16;
typedef void *EFI_HANDLE;
typedef uint64_t UINTN;
typedef uint64_t EFI_PHYSICAL_ADDRESS;
typedef uint64_t EFI_VIRTUAL_ADDRESS;
typedef uint64_t EFI_STATUS;
typedef void *EFI_EVENT;

#define EFIERR(a) ((EFI_STATUS)(a) | (UINT64_C(0x8000000000000000)))
#define EFI_SUCCESS 0
#define EFI_LOAD_ERROR EFIERR(1)
#define EFI_BUFFER_TOO_SMALL EFIERR(5)
#define EFI_NOT_FOUND EFIERR(14)

#define EFI_FILE_MODE_READ 0x0000000000000001ULL

/* minimal EFI types */
typedef struct { uint32_t Data1; uint16_t Data2; uint16_t Data3; uint8_t Data4[8]; } EFI_GUID;

typedef struct {
    uint16_t Year; uint8_t Month; uint8_t Day;
    uint8_t Hour; uint8_t Minute; uint8_t Second; uint8_t Pad1;
    uint32_t Nanosecond; int16_t TimeZone; uint8_t Daylight; uint8_t Pad2;
} EFI_TIME;

typedef struct {
    uint64_t Signature; uint32_t Revision; uint32_t HeaderSize; uint32_t CRC32; uint32_t Reserved;
} EFI_TABLE_HEADER;

typedef struct EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL;
struct EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL {
    EFI_STATUS (*Reset)(EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *, uint8_t);
    EFI_STATUS (*OutputString)(EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *, CHAR16 *);
    EFI_STATUS (*TestString)(EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *, CHAR16 *);
    /* ... */
};

typedef struct {
    uint64_t Type;
    EFI_PHYSICAL_ADDRESS PhysicalStart;
    EFI_VIRTUAL_ADDRESS VirtualStart;
    uint64_t NumberOfPages;
    uint64_t Attribute;
} EFI_MEMORY_DESCRIPTOR;

typedef struct EFI_BOOT_SERVICES EFI_BOOT_SERVICES;
struct EFI_BOOT_SERVICES {
    EFI_TABLE_HEADER Hdr;
    void *RaiseTPL; void *RestoreTPL;
    EFI_STATUS (*AllocatePages)(int, int, UINTN, EFI_PHYSICAL_ADDRESS *);
    EFI_STATUS (*FreePages)(EFI_PHYSICAL_ADDRESS, UINTN);
    EFI_STATUS (*GetMemoryMap)(UINTN *, EFI_MEMORY_DESCRIPTOR *, UINTN *, UINTN *, uint32_t *);
    EFI_STATUS (*AllocatePool)(int, UINTN, void **);
    EFI_STATUS (*FreePool)(void *);
    void *CreateEvent; void *SetTimer; void *WaitForEvent; void *SignalEvent; void *CloseEvent; void *CheckEvent;
    void *InstallProtocolInterface; void *ReinstallProtocolInterface; void *UninstallProtocolInterface;
    EFI_STATUS (*HandleProtocol)(EFI_HANDLE, EFI_GUID *, void **);
    void *Reserved; void *RegisterProtocolNotify; void *LocateHandle; void *LocateDevicePath;
    void *InstallConfigurationTable;
    void *ImageLoad; void *ImageStart; void *Exit; void *ImageUnload;
    EFI_STATUS (*ExitBootServices)(EFI_HANDLE, UINTN);
    /* ... */
};

typedef struct {
    EFI_GUID VendorGuid;
    void *VendorTable;
} EFI_CONFIGURATION_TABLE;

typedef struct {
    EFI_TABLE_HEADER Hdr;
    void *FirmwareVendor;
    uint32_t FirmwareRevision;
    EFI_HANDLE ConsoleInHandle;
    void *ConIn;
    EFI_HANDLE ConsoleOutHandle;
    EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *ConOut;
    EFI_HANDLE StandardErrorHandle;
    EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *StdErr;
    void *RuntimeServices;
    EFI_BOOT_SERVICES *BootServices;
    UINTN NumberOfTableEntries;
    EFI_CONFIGURATION_TABLE *ConfigurationTable;
} EFI_SYSTEM_TABLE;

typedef struct EFI_FILE_PROTOCOL EFI_FILE_PROTOCOL;
struct EFI_FILE_PROTOCOL {
    uint64_t Revision;
    EFI_STATUS (*Open)(EFI_FILE_PROTOCOL *, EFI_FILE_PROTOCOL **, CHAR16 *, uint64_t, uint64_t);
    EFI_STATUS (*Close)(EFI_FILE_PROTOCOL *);
    void *Delete;
    EFI_STATUS (*Read)(EFI_FILE_PROTOCOL *, UINTN *, void *);
    void *Write;
    EFI_STATUS (*GetPosition)(EFI_FILE_PROTOCOL *, uint64_t *);
    EFI_STATUS (*SetPosition)(EFI_FILE_PROTOCOL *, uint64_t);
    EFI_STATUS (*GetInfo)(EFI_FILE_PROTOCOL *, EFI_GUID *, UINTN *, void *);
    void *SetInfo; void *Flush;
};

typedef struct EFI_SIMPLE_FILE_SYSTEM_PROTOCOL {
    uint64_t Revision;
    EFI_STATUS (*OpenVolume)(struct EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *, EFI_FILE_PROTOCOL **);
} EFI_SIMPLE_FILE_SYSTEM_PROTOCOL;

/* GUIDs */
static EFI_GUID gEfiSimpleFileSystemProtocolGuid = {0x964e5b22,0x6459,0x11d2,{0x8e,0x39,0x00,0xa0,0xc9,0x69,0x72,0x3b}};
static EFI_GUID gEfiFileInfoGuid = {0x09576e92,0x6d3f,0x11d2,{0x8e,0x39,0x00,0xa0,0xc9,0x69,0x72,0x3b}};
static EFI_GUID gEfiAcpi20TableGuid = {0x8868e871,0xe4f1,0x11d3,{0xbc,0x22,0x00,0x80,0xc7,0x3c,0x88,0x81}};

/* Graphics Output Protocol (GOP) */
static EFI_GUID gEfiGraphicsOutputProtocolGuid = {0x9042a9de,0x23dc,0x4a38,{0x96,0xfb,0x7a,0xde,0xd0,0x80,0x51,0x6a}};

typedef struct {
    uint32_t RedMask; uint32_t GreenMask; uint32_t BlueMask; uint32_t ReservedMask;
} EFI_PIXEL_BITMASK;

typedef struct {
    uint32_t Version;
    uint32_t HorizontalResolution;
    uint32_t VerticalResolution;
    int PixelFormat;
    EFI_PIXEL_BITMASK PixelInformation;
    uint32_t PixelsPerScanLine;
} EFI_GRAPHICS_OUTPUT_MODE_INFORMATION;

typedef struct {
    uint32_t MaxMode;
    uint32_t Mode;
    EFI_GRAPHICS_OUTPUT_MODE_INFORMATION *Info;
    UINTN SizeOfInfo;
    EFI_PHYSICAL_ADDRESS FrameBufferBase;
    UINTN FrameBufferSize;
} EFI_GRAPHICS_OUTPUT_PROTOCOL_MODE;

typedef struct EFI_GRAPHICS_OUTPUT_PROTOCOL EFI_GRAPHICS_OUTPUT_PROTOCOL;
struct EFI_GRAPHICS_OUTPUT_PROTOCOL {
    EFI_STATUS (*QueryMode)(EFI_GRAPHICS_OUTPUT_PROTOCOL *, uint32_t, UINTN *, EFI_GRAPHICS_OUTPUT_MODE_INFORMATION **);
    EFI_STATUS (*SetMode)(EFI_GRAPHICS_OUTPUT_PROTOCOL *, uint32_t);
    void *Blt;
    EFI_GRAPHICS_OUTPUT_PROTOCOL_MODE *Mode;
};

/* ELF64 */
#define EI_NIDENT 16
#define PT_LOAD 1
#define EM_X86_64 62

typedef struct {
    unsigned char e_ident[EI_NIDENT];
    uint16_t e_type; uint16_t e_machine; uint32_t e_version;
    uint64_t e_entry; uint64_t e_phoff; uint64_t e_shoff;
    uint32_t e_flags; uint16_t e_ehsize; uint16_t e_phentsize;
    uint16_t e_phnum; uint16_t e_shentsize; uint16_t e_shnum; uint16_t e_shstrndx;
} Elf64_Ehdr;
typedef struct {
    uint32_t p_type; uint32_t p_flags;
    uint64_t p_offset; uint64_t p_vaddr; uint64_t p_paddr;
    uint64_t p_filesz; uint64_t p_memsz; uint64_t p_align;
} Elf64_Phdr;

/* bootinfo shared with kernel (keep in sync with kernel/include/kernel/bootinfo.h) */
#define BOOTINFO_MAGIC 0x4F53424F4F54494FULL
#define HHDM_BASE  0xFFFF800000000000ULL

struct boot_mmap_entry {
    uint32_t type; uint32_t pad;
    uint64_t phys_start; uint64_t virt_start; uint64_t page_count; uint64_t attribute;
};
struct bootinfo {
    uint64_t magic; uint64_t hhdm_offset;
    uint64_t kernel_phys_base; uint64_t kernel_virt_base; uint64_t kernel_size;
    uint64_t mmap_entries; uint64_t mmap_entry_size; uint64_t mmap_desc_version;
    struct boot_mmap_entry *mmap;
    uint64_t rsdp;
    struct { uint64_t base; uint64_t size; uint32_t width; uint32_t height; uint32_t stride; uint32_t bpp; } framebuffer;
};

extern void jump_to_kernel(uint64_t entry, struct bootinfo *bi);

static EFI_SYSTEM_TABLE *ST;
static EFI_BOOT_SERVICES *BS;

static void puts16(CHAR16 *s) { ST->ConOut->OutputString(ST->ConOut, s); }
static void puthex(UINTN v) {
    CHAR16 buf[19];
    const CHAR16 *hex = u"0123456789ABCDEF";
    buf[0]='0'; buf[1]='x';
    for (int i=0;i<16;i++) buf[2+i]=hex[(v >> ((15-i)*4)) & 0xF];
    buf[18]=0; puts16(buf);
}
static void panic_efi(CHAR16 *msg, EFI_STATUS st) {
    puts16(u"\r\n[boot] PANIC: "); puts16(msg); puts16(u" status="); puthex(st); puts16(u"\r\n");
    for(;;) __asm__ volatile("hlt");
}

static void *memcpy(void *d, const void *s, size_t n){ unsigned char *p=d; const unsigned char *q=s; for(size_t i=0;i<n;i++) p[i]=q[i]; return d; }
static void *memset(void *d, int c, size_t n){ unsigned char *p=d; for(size_t i=0;i<n;i++) p[i]=(unsigned char)c; return d; }


/* We get image handle and need LoadedImage to get device; easier: pass via global */
static EFI_HANDLE gImage;

static EFI_FILE_PROTOCOL *open_root_from_loaded(void) {
    /* LoadedImageProtocol */
    static EFI_GUID LoadedImageGuid = {0x5B1B31A1,0x9562,0x11d2,{0x8E,0x3F,0x00,0xA0,0xC9,0x69,0x72,0x3B}};
    typedef struct { uint32_t Revision; EFI_HANDLE Parent; EFI_SYSTEM_TABLE *SystemTable;
        EFI_HANDLE DeviceHandle; void *FilePath; void *Reserved; uint32_t LoadOptionsSize; void *LoadOptions;
        void *ImageBase; UINTN ImageSize; int ImageCodeType; int ImageDataType; void *Unload; } LOADED_IMAGE;
    LOADED_IMAGE *li = NULL;
    EFI_STATUS st = BS->HandleProtocol(gImage, &LoadedImageGuid, (void **)&li);
    if (st) panic_efi(u"LoadedImageProtocol", st);
    EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *fs = NULL;
    st = BS->HandleProtocol(li->DeviceHandle, &gEfiSimpleFileSystemProtocolGuid, (void **)&fs);
    if (st) panic_efi(u"SimpleFS on device", st);
    EFI_FILE_PROTOCOL *root = NULL;
    st = fs->OpenVolume(fs, &root);
    if (st) panic_efi(u"OpenVolume", st);
    return root;
}

static void read_file(EFI_FILE_PROTOCOL *root, CHAR16 *name, void **buf, UINTN *size) {
    EFI_FILE_PROTOCOL *f = NULL;
    EFI_STATUS st = root->Open(root, &f, name, EFI_FILE_MODE_READ, 0);
    if (st) { puts16(u"[boot] cannot open "); puts16(name); puts16(u"\r\n"); panic_efi(u"Open file", st); }

    /* get file size via FileInfo */
    UINTN info_size = 0;
    f->GetInfo(f, &gEfiFileInfoGuid, &info_size, NULL);
    void *info = NULL;
    st = BS->AllocatePool(2 /*LoaderData*/, info_size, &info);
    if (st) panic_efi(u"Alloc fileinfo", st);
    st = f->GetInfo(f, &gEfiFileInfoGuid, &info_size, info);
    if (st) panic_efi(u"GetInfo", st);
    /* EFI_FILE_INFO: first 8*8 bytes then FileName; FileSize at offset 8 */
    UINTN file_size = *(UINTN *)((uint8_t *)info + 8);
    BS->FreePool(info);

    void *data = NULL;
    st = BS->AllocatePool(2, file_size, &data);
    if (st) panic_efi(u"Alloc file buf", st);
    UINTN read_size = file_size;
    st = f->Read(f, &read_size, data);
    if (st || read_size != file_size) panic_efi(u"Read file", st);
    f->Close(f);
    *buf = data; *size = file_size;
    puts16(u"[boot] loaded "); puts16(name); puts16(u" size="); puthex(file_size); puts16(u"\r\n");
}

static UINTN elf_load(void *elf_buf, UINTN elf_size, EFI_PHYSICAL_ADDRESS *out_phys_base, uint64_t *out_virt_base, uint64_t *out_size, uint64_t *out_entry) {
    Elf64_Ehdr *eh = (Elf64_Ehdr *)elf_buf;
    if (elf_size < sizeof(*eh)) panic_efi(u"ELF too small", 0);
    if (!(eh->e_ident[0]==0x7f && eh->e_ident[1]=='E' && eh->e_ident[2]=='L' && eh->e_ident[3]=='F')) panic_efi(u"Bad ELF magic", 0);
    if (eh->e_machine != EM_X86_64) panic_efi(u"Not x86_64 ELF", 0);

    uint64_t vmin = ~UINT64_C(0), vmax = 0;
    for (uint16_t i = 0; i < eh->e_phnum; i++) {
        Elf64_Phdr *ph = (Elf64_Phdr *)((uint8_t *)elf_buf + eh->e_phoff + (UINTN)i * eh->e_phentsize);
        if (ph->p_type != PT_LOAD) continue;
        if (ph->p_vaddr < vmin) vmin = ph->p_vaddr;
        if (ph->p_vaddr + ph->p_memsz > vmax) vmax = ph->p_vaddr + ph->p_memsz;
    }
    if (vmax <= vmin) panic_efi(u"No PT_LOAD segments", 0);
    uint64_t total = vmax - vmin;
    UINTN pages = (UINTN)((total + 0xFFF) / 0x1000);

    EFI_PHYSICAL_ADDRESS phys = 0;
    /* allocate anywhere; kernel is linked at fixed higher-half virt */
    EFI_STATUS st = BS->AllocatePages(0 /*AllocateAnyPages*/, 2 /*LoaderData*/, pages, &phys);
    if (st) panic_efi(u"AllocatePages kernel", st);
    memset((void *)phys, 0, pages * 0x1000);

    for (uint16_t i = 0; i < eh->e_phnum; i++) {
        Elf64_Phdr *ph = (Elf64_Phdr *)((uint8_t *)elf_buf + eh->e_phoff + (UINTN)i * eh->e_phentsize);
        if (ph->p_type != PT_LOAD) continue;
        uint64_t dest = phys + (ph->p_vaddr - vmin);
        memcpy((void *)dest, (uint8_t *)elf_buf + ph->p_offset, ph->p_filesz);
        if (ph->p_memsz > ph->p_filesz) memset((void *)(dest + ph->p_filesz), 0, ph->p_memsz - ph->p_filesz);
    }

    *out_phys_base = phys;
    *out_virt_base = vmin;
    *out_size = total;
    *out_entry = eh->e_entry;
    puts16(u"[boot] kernel entry="); puthex(eh->e_entry); puts16(u" phys="); puthex(phys); puts16(u"\r\n");
    return pages;
}

/* ---- Minimal page-table builder (4K tables, 2MB mappings for HHDM/identity) ---- */
#define PTE_PRESENT 0x001ULL
#define PTE_WRITE   0x002ULL
#define PTE_PS      0x080ULL
#define PTE_GLOBAL  0x100ULL
#define PTE_NX      (1ULL<<63)
#define PF_X 1u
#define PF_W 2u
#define PF_R 4u

static EFI_PHYSICAL_ADDRESS alloc_page_table(void) {
    EFI_PHYSICAL_ADDRESS p = 0;
    EFI_STATUS st = BS->AllocatePages(0, 2 /*LoaderData*/, 1, &p);
    if (st) panic_efi(u"Alloc page table", st);
    memset((void *)p, 0, 0x1000);
    return p;
}

static uint64_t *pt_virt(EFI_PHYSICAL_ADDRESS pa) { return (uint64_t *)(UINTN)pa; }

static uint64_t *ensure_pt(uint64_t *table, uint16_t idx) {
    uint64_t e = table[idx];
    if (e & PTE_PRESENT) return pt_virt((EFI_PHYSICAL_ADDRESS)(e & 0x000FFFFFFFFFF000ULL));
    EFI_PHYSICAL_ADDRESS n = alloc_page_table();
    table[idx] = (uint64_t)n | PTE_PRESENT | PTE_WRITE;
    return pt_virt(n);
}

static void map_2mb(uint64_t *pml4, uint64_t va, uint64_t pa, uint64_t flags) {
    uint64_t pml4i = (va >> 39) & 0x1FF;
    uint64_t pdpti = (va >> 30) & 0x1FF;
    uint64_t pdi   = (va >> 21) & 0x1FF;
    uint64_t *pdpt = ensure_pt(pml4, (uint16_t)pml4i);
    uint64_t *pd   = ensure_pt(pdpt, (uint16_t)pdpti);
    pd[pdi] = (pa & 0x000FFFFFFFE00000ULL) | flags | PTE_PRESENT | PTE_PS;
}

static void map_4k(uint64_t *pml4, uint64_t va, uint64_t pa, uint64_t flags) {
    uint64_t pml4i = (va >> 39) & 0x1FF;
    uint64_t pdpti = (va >> 30) & 0x1FF;
    uint64_t pdi   = (va >> 21) & 0x1FF;
    uint64_t pti   = (va >> 12) & 0x1FF;
    uint64_t *pdpt = ensure_pt(pml4, (uint16_t)pml4i);
    uint64_t *pd   = ensure_pt(pdpt, (uint16_t)pdpti);
    uint64_t *pt   = ensure_pt(pd, (uint16_t)pdi);
    pt[pti] = (pa & 0x000FFFFFFFFFF000ULL) | flags | PTE_PRESENT;
}

static uint64_t elf_flags_to_pte(uint32_t pf) {
    uint64_t f = PTE_GLOBAL;
    if (pf & PF_W) f |= PTE_WRITE;
    if (!(pf & PF_X)) f |= PTE_NX; /* W^X: executable => not NX, writable => NX */
    if ((pf & PF_W) && (pf & PF_X)) {
        /* enforce W^X: drop execute */
        f |= PTE_NX;
    }
    return f;
}

EFI_STATUS efi_main(EFI_HANDLE ImageHandle, EFI_SYSTEM_TABLE *SystemTable) {
    ST = SystemTable;
    BS = ST->BootServices;
    gImage = ImageHandle;
    ST->ConOut->Reset(ST->ConOut, 0);
    puts16(u"[boot] UEFI loader starting\r\n");

    EFI_FILE_PROTOCOL *root = open_root_from_loaded();
    void *kernel_buf = NULL; UINTN kernel_size_file = 0;
    read_file(root, u"kernel.elf", &kernel_buf, &kernel_size_file);

    EFI_PHYSICAL_ADDRESS kphys = 0; uint64_t kvirt = 0, ksize = 0, kentry = 0;
    elf_load(kernel_buf, kernel_size_file, &kphys, &kvirt, &ksize, &kentry);

    /* Allocate bootinfo + space for mmap copy */
    struct bootinfo *bi = NULL;
    EFI_STATUS st = BS->AllocatePool(2, sizeof(*bi), (void **)&bi);
    if (st) panic_efi(u"Alloc bootinfo", st);
    memset(bi, 0, sizeof(*bi));
    bi->magic = BOOTINFO_MAGIC;
    bi->hhdm_offset = HHDM_BASE;
    bi->kernel_phys_base = (uint64_t)kphys;
    bi->kernel_virt_base = kvirt;
    bi->kernel_size = ksize;

    /* Framebuffer (GOP) */
    EFI_GRAPHICS_OUTPUT_PROTOCOL *gop = NULL;
    if (BS->HandleProtocol(ST->ConsoleOutHandle, &gEfiGraphicsOutputProtocolGuid, (void **)&gop) == EFI_SUCCESS && gop && gop->Mode && gop->Mode->Info) {
        bi->framebuffer.base = (uint64_t)gop->Mode->FrameBufferBase;
        bi->framebuffer.size = (uint64_t)gop->Mode->FrameBufferSize;
        bi->framebuffer.width = gop->Mode->Info->HorizontalResolution;
        bi->framebuffer.height = gop->Mode->Info->VerticalResolution;
        bi->framebuffer.stride = gop->Mode->Info->PixelsPerScanLine;
        bi->framebuffer.bpp = 32;
        puts16(u"[boot] GOP framebuffer ok\r\n");
    } else {
        puts16(u"[boot] GOP framebuffer unavailable\r\n");
    }

    /* Memory map (first call to size) */
    UINTN map_size = 0, map_key = 0, desc_size = 0; uint32_t desc_ver = 0;
    BS->GetMemoryMap(&map_size, NULL, &map_key, &desc_size, &desc_ver);
    map_size += desc_size * 16;
    EFI_MEMORY_DESCRIPTOR *mmap = NULL;
    st = BS->AllocatePool(2, map_size, (void **)&mmap);
    if (st) panic_efi(u"Alloc mmap", st);
    st = BS->GetMemoryMap(&map_size, mmap, &map_key, &desc_size, &desc_ver);
    if (st) panic_efi(u"GetMemoryMap", st);

    /* Copy map into bootinfo format */
    UINTN entries = map_size / desc_size;
    struct boot_mmap_entry *bm = NULL;
    st = BS->AllocatePool(2, entries * sizeof(*bm), (void **)&bm);
    if (st) panic_efi(u"Alloc boot mmap", st);
    uint64_t max_phys = 0;
    for (UINTN i = 0; i < entries; i++) {
        EFI_MEMORY_DESCRIPTOR *d = (EFI_MEMORY_DESCRIPTOR *)((uint8_t *)mmap + i * desc_size);
        bm[i].type = (uint32_t)d->Type;
        bm[i].pad = 0;
        bm[i].phys_start = d->PhysicalStart;
        bm[i].virt_start = d->VirtualStart;
        bm[i].page_count = d->NumberOfPages;
        bm[i].attribute = d->Attribute;
        uint64_t end = d->PhysicalStart + d->NumberOfPages * 0x1000ULL;
        if (end > max_phys) max_phys = end;
    }
    if (max_phys > 0x400000000ULL) max_phys = 0x400000000ULL; /* bootstrap cap: 16GiB */
    max_phys = (max_phys + 0x1FFFFFULL) & ~0x1FFFFFULL;

    /* Hand the kernel HHDM pointers, not low physical pointers: the kernel's
     * final PML4 only identity-maps the first 2 MiB for the AP trampoline. */
    bi->mmap = (struct boot_mmap_entry *)(UINTN)(HHDM_BASE + (UINTN)bm);
    bi->mmap_entries = entries;
    bi->mmap_entry_size = sizeof(*bm);
    bi->mmap_desc_version = desc_ver;

    /* Find RSDP (ACPI 2.0) */
    bi->rsdp = 0;
    for (UINTN i = 0; i < ST->NumberOfTableEntries; i++) {
        EFI_CONFIGURATION_TABLE *t = &ST->ConfigurationTable[i];
        if (t->VendorGuid.Data1 == gEfiAcpi20TableGuid.Data1 &&
            t->VendorGuid.Data2 == gEfiAcpi20TableGuid.Data2 &&
            t->VendorGuid.Data3 == gEfiAcpi20TableGuid.Data3) {
            int match = 1;
            for (int j=0;j<8;j++) if (t->VendorGuid.Data4[j] != gEfiAcpi20TableGuid.Data4[j]) { match=0; break; }
            if (match) { bi->rsdp = (uint64_t)(UINTN)t->VendorTable; break; }
        }
    }
    puts16(u"[boot] rsdp="); puthex(bi->rsdp); puts16(u"\r\n");

    /* Build page tables: identity-map low 4GiB + HHDM map + higher-half kernel */
    EFI_PHYSICAL_ADDRESS pml4_phys = alloc_page_table();
    uint64_t *pml4 = pt_virt(pml4_phys);

    for (uint64_t pa = 0; pa < max_phys; pa += 0x200000ULL) {
        map_2mb(pml4, pa, pa, PTE_WRITE | PTE_GLOBAL); /* identity (boot transition only) */
        map_2mb(pml4, HHDM_BASE + pa, pa, PTE_WRITE | PTE_GLOBAL | PTE_NX); /* HHDM, NX */
    }
    /* map kernel segments with W^X permissions from ELF program headers */
    {
        Elf64_Ehdr *eh = (Elf64_Ehdr *)kernel_buf;
        for (uint16_t i = 0; i < eh->e_phnum; i++) {
            Elf64_Phdr *ph = (Elf64_Phdr *)((uint8_t *)kernel_buf + eh->e_phoff + (UINTN)i * eh->e_phentsize);
            if (ph->p_type != PT_LOAD) continue;
            uint64_t flags = elf_flags_to_pte(ph->p_flags);
            uint64_t seg_vstart = ph->p_vaddr & ~0xFFFULL;
            uint64_t seg_vend = (ph->p_vaddr + ph->p_memsz + 0xFFFULL) & ~0xFFFULL;
            for (uint64_t va = seg_vstart; va < seg_vend; va += 0x1000ULL) {
                uint64_t pa = (uint64_t)kphys + (va - kvirt);
                map_4k(pml4, va, pa, flags);
            }
        }
    }
    /* map bootinfo + mmap arrays (they are in LoaderData; identity/HHDM covers them) */

    puts16(u"[boot] exiting boot services\r\n");
    st = BS->ExitBootServices(ImageHandle, map_key);
    if (st) {
        /* retry once */
        map_size = 0; map_key = 0;
        BS->GetMemoryMap(&map_size, NULL, &map_key, &desc_size, &desc_ver);
        map_size += desc_size * 16;
        BS->GetMemoryMap(&map_size, mmap, &map_key, &desc_size, &desc_ver);
        st = BS->ExitBootServices(ImageHandle, map_key);
        if (st) { for(;;) __asm__ volatile("hlt"); }
    }

    /* Load new CR3 then jump to kernel. The stub converts the UEFI (MS x64)
     * argument registers to the kernel's SysV entry ABI. */
    __asm__ volatile("mov %0, %%cr3" :: "r"(pml4_phys) : "memory");
    jump_to_kernel(kentry, (struct bootinfo *)(UINTN)(HHDM_BASE + (UINTN)bi));

    for(;;) __asm__ volatile("hlt");
    return 0;
}
