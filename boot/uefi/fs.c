/*
 * Arctian UEFI onyukleyici - ESP'den cekirdek dosyasi okuma (paket 2).
 *
 * Akis: HandleProtocol(ImageHandle, LoadedImage) -> DeviceHandle uzerindeki
 * SimpleFileSystem -> OpenVolume -> Open(yol, READ) -> GetInfo(EFI_FILE_INFO)
 * ile boy -> AllocatePool -> Read dongusu (Read tam istedigimizi vermezse
 * kalan icin tekrar) -> boy + ilk 8 bayt seri porta. SFS bulunamazsa
 * LocateProtocol ile sistem geneli aranir. Yedek yol: \EFI\BOOT\KERNEL.ELF.
 * Hata durumu cokmez; STATUS kodu yazilir ve devam edilir.
 *
 * Tampon EfiLoaderData havuzundan ayrilir ve SERBEST BIRAKILMAZ: cekirdek
 * baglamina tasima paket 3'un isi. Bu yuzden uefi_info.kernel_base/size
 * doldurulur.
 */
#include "loader.h"
#include "uefi_info.h"

/* EFI_LOADED_IMAGE_PROTOCOL_GUID {5b1b31a1-9562-11d2-8e3f-00a0c969723b} */
static const EFI_GUID g_loadedimage_guid = {
    0x5B1B31A1, 0x9562, 0x11D2,
    { 0x8E, 0x3F, 0x00, 0xA0, 0xC9, 0x69, 0x72, 0x3B }
};
/* EFI_SIMPLE_FILE_SYSTEM_PROTOCOL_GUID {964e5b22-6459-11d2-8e39-00a0c969723b}
 * Dikkat: Data1 = 0x964E5B22; 0x0964E5B2 DEGIL (BlockIo 0x964E5B21'dir). */
static const EFI_GUID g_sfs_guid = {
    0x964E5B22, 0x6459, 0x11D2,
    { 0x8E, 0x39, 0x00, 0xA0, 0xC9, 0x69, 0x72, 0x3B }
};
/* EFI_FILE_INFO_ID {09576e92-6d3f-11d2-8e39-00a0c969723b} */
static const EFI_GUID g_fileinfo_guid = {
    0x09576E92, 0x6D3F, 0x11D2,
    { 0x8E, 0x39, 0x00, 0xA0, 0xC9, 0x69, 0x72, 0x3B }
};

#define KERNEL_MAX (64u * 1024u * 1024u)  /* 64 MB ustu makul degil */

static void serial_hexmem(const UINT8 *p, UINTN n) {
    static const char d[] = "0123456789ABCDEF";
    UINTN i;
    for (i = 0; i < n; i++) {
        serial_puts(" ");
        serial_puts((const char[]){ d[p[i] >> 4], d[p[i] & 0xF], 0 });
    }
}

static const CHAR16 *const g_kernel_paths[] = {
    L"\\EFI\\ARCTIAN\\KERNEL.ELF",
    L"\\EFI\\ARCTIAN\\KERNEL.OLD",
    L"\\EFI\\BOOT\\KERNEL.ELF",
    L"\\ARCTIAN\\KERNEL.ELF",
    L"\\KERNEL.ELF"
};
static const char *const g_kernel_path_names[] = {
    "\\EFI\\ARCTIAN\\KERNEL.ELF",
    "\\EFI\\ARCTIAN\\KERNEL.OLD",
    "\\EFI\\BOOT\\KERNEL.ELF",
    "\\ARCTIAN\\KERNEL.ELF",
    "\\KERNEL.ELF"
};

extern int g_uefi_livecd;
static EFI_SIMPLE_FILE_SYSTEM *g_boot_sfs = 0;

typedef struct {
    UINT8  e_ident[16];
    UINT16 e_type;
    UINT16 e_machine;
    UINT32 e_version;
    UINT64 e_entry;
    UINT64 e_phoff;
    UINT64 e_shoff;
    UINT32 e_flags;
    UINT16 e_ehsize;
    UINT16 e_phentsize;
    UINT16 e_phnum;
    UINT16 e_shentsize;
    UINT16 e_shnum;
    UINT16 e_shstrndx;
} __attribute__((packed)) fs_elf64_ehdr_t;

typedef struct {
    UINT32 p_type;
    UINT32 p_flags;
    UINT64 p_offset;
    UINT64 p_vaddr;
    UINT64 p_paddr;
    UINT64 p_filesz;
    UINT64 p_memsz;
    UINT64 p_align;
} __attribute__((packed)) fs_elf64_phdr_t;

static int fs_elf64_valid(const UINT8 *img, UINT64 sz) {
    if (!img || sz < sizeof(fs_elf64_ehdr_t)) return 0;
    const fs_elf64_ehdr_t *eh = (const fs_elf64_ehdr_t *)img;
    if (eh->e_ident[0] != 0x7F || eh->e_ident[1] != 'E' ||
        eh->e_ident[2] != 'L'  || eh->e_ident[3] != 'F' ||
        eh->e_ident[4] != 2    || eh->e_ident[5] != 1   ||
        eh->e_type != 2        || eh->e_machine != 0x3Eu) {
        return 0;
    }
    if (eh->e_phnum == 0 || eh->e_phentsize < sizeof(fs_elf64_phdr_t) ||
        eh->e_phoff > sz ||
        (UINT64)eh->e_phnum * eh->e_phentsize > sz - eh->e_phoff) {
        return 0;
    }
    int load_cnt = 0;
    int entry_ok = 0;
    for (UINT16 i = 0; i < eh->e_phnum; i++) {
        const fs_elf64_phdr_t *ph = (const fs_elf64_phdr_t *)(img + eh->e_phoff +
                                                              (UINT64)i * eh->e_phentsize);
        if (ph->p_type != 1u /* PT_LOAD */ || ph->p_memsz == 0) continue;
        if (ph->p_filesz > ph->p_memsz || ph->p_offset > sz ||
            ph->p_filesz > sz - ph->p_offset) {
            return 0;
        }
        UINT64 pa = ph->p_paddr ? ph->p_paddr : ph->p_vaddr;
        if (pa < 0x20000ull || pa + ph->p_memsz < pa) return 0;
        if ((eh->e_entry >= pa && eh->e_entry < pa + ph->p_memsz) ||
            (ph->p_vaddr && eh->e_entry >= ph->p_vaddr &&
             eh->e_entry < ph->p_vaddr + ph->p_memsz)) {
            entry_ok = 1;
        }
        load_cnt++;
    }
    return (load_cnt > 0 && entry_ok) ? 1 : 0;
}

static int try_load_kernel_on_sfs(EFI_BOOT_SERVICES *bs,
                                  EFI_SIMPLE_FILE_SYSTEM *sfs,
                                  UINT8 **out_buf,
                                  UINTN *out_sz,
                                  int *out_idx) {
    EFI_FILE_PROTOCOL *root = 0;
    EFI_STATUS s = sfs->OpenVolume(sfs, &root);
    if (s != EFI_SUCCESS || !root) return -1;

    UINTN npaths = sizeof(g_kernel_paths) / sizeof(g_kernel_paths[0]);
    for (UINTN i = 0; i < npaths; i++) {
        EFI_FILE_PROTOCOL *file = 0;
        s = root->Open(root, &file, (CHAR16 *)g_kernel_paths[i],
                       EFI_FILE_MODE_READ, 0);
        if (s != EFI_SUCCESS || !file) continue;

        UINT8 infobuf[256];
        UINTN infosz = sizeof(infobuf);
        if (file->GetInfo(file, (EFI_GUID *)&g_fileinfo_guid, &infosz, infobuf) != EFI_SUCCESS) {
            file->Close(file);
            continue;
        }
        EFI_FILE_INFO *fi = (EFI_FILE_INFO *)infobuf;
        if (fi->FileSize == 0 || fi->FileSize > KERNEL_MAX) {
            file->Close(file);
            continue;
        }
        UINT8 *buf = 0;
        if (bs->AllocatePool(2 /* EfiLoaderData */, (UINTN)fi->FileSize, (void **)&buf) != EFI_SUCCESS || !buf) {
            file->Close(file);
            continue;
        }
        UINTN got = 0, kalan = (UINTN)fi->FileSize;
        while (kalan > 0) {
            UINTN bu = kalan > (1u << 20) ? (1u << 20) : kalan;
            s = file->Read(file, &bu, buf + got);
            if (s != EFI_SUCCESS || bu == 0) break;
            got += bu;
            kalan -= bu;
        }
        file->Close(file);

        if (kalan != 0 || !fs_elf64_valid(buf, (UINT64)got)) {
            serial_puts("uyari gecersiz ELF: ");
            serial_puts(g_kernel_path_names[i]);
            serial_puts("\r\n");
            bs->FreePool(buf);
            continue;
        }

        EFI_FILE_PROTOCOL *live_marker = 0;
        if (root->Open(root, &live_marker, L"\\EFI\\ARCTIAN\\LIVECD",
                       EFI_FILE_MODE_READ, 0) == EFI_SUCCESS && live_marker) {
            g_uefi_livecd = 1;
            live_marker->Close(live_marker);
        }
        root->Close(root);
        g_boot_sfs = sfs;
        *out_buf = buf;
        *out_sz = got;
        *out_idx = (int)i;
        return 0;
    }
    root->Close(root);
    return -2;
}

typedef EFI_STATUS (EFIAPI *uefi_alloc_pages_fn)(UINT32 Type, UINT32 MemoryType,
                                                 UINTN Pages,
                                                 EFI_PHYSICAL_ADDRESS *Memory);
typedef EFI_STATUS (EFIAPI *uefi_free_pages_fn)(EFI_PHYSICAL_ADDRESS Memory,
                                                UINTN Pages);

static int load_file_from_sfs(EFI_BOOT_SERVICES *bs,
                              EFI_SIMPLE_FILE_SYSTEM *sfs,
                              const CHAR16 *const *paths, UINTN npaths,
                              UINT64 *out_pa, UINT64 *out_sz) {
    EFI_FILE_PROTOCOL *root = 0, *file = 0;
    UINT8 infobuf[256];
    EFI_FILE_INFO *fi;
    UINTN infosz, got, kalan, bu;
    EFI_STATUS s;
    uefi_alloc_pages_fn ap = (uefi_alloc_pages_fn)bs->AllocatePages;
    uefi_free_pages_fn fp = (uefi_free_pages_fn)bs->FreePages;

    if (!sfs || !ap) return -1;
    if (sfs->OpenVolume(sfs, &root) != EFI_SUCCESS || !root) return -1;

    for (UINTN i = 0; i < npaths; i++) {
        if (root->Open(root, &file, (CHAR16 *)paths[i],
                       EFI_FILE_MODE_READ, 0) == EFI_SUCCESS && file) {
            break;
        }
        file = 0;
    }
    if (!file) {
        root->Close(root);
        return -1;
    }

    infosz = sizeof(infobuf);
    s = file->GetInfo(file, (EFI_GUID *)&g_fileinfo_guid, &infosz, infobuf);
    if (s != EFI_SUCCESS) {
        file->Close(file);
        root->Close(root);
        return -1;
    }
    fi = (EFI_FILE_INFO *)infobuf;
    if (fi->FileSize == 0 || fi->FileSize > KERNEL_MAX) {
        file->Close(file);
        root->Close(root);
        return -1;
    }

    UINTN pages = (UINTN)((fi->FileSize + 4095ull) / 4096ull);
    EFI_PHYSICAL_ADDRESS pa = 0x3FFFFFFFull; /* Tercihen <1GB (erken identity map) */
    s = ap(1 /* AllocateMaxAddress */, 2 /* EfiLoaderData */, pages, &pa);
    if (s != EFI_SUCCESS) {
        pa = 0;
        s = ap(0 /* AllocateAnyPages */, 2 /* EfiLoaderData */, pages, &pa);
    }
    if (s != EFI_SUCCESS || pa == 0) {
        file->Close(file);
        root->Close(root);
        return -1;
    }

    UINT8 *buf = (UINT8 *)(uintptr_t)pa;
    got = 0;
    kalan = (UINTN)fi->FileSize;
    for (;;) {
        bu = kalan > (1u << 20) ? (1u << 20) : kalan;
        s = file->Read(file, &bu, buf + got);
        if (s != EFI_SUCCESS || bu == 0)
            break;
        got += bu;
        kalan -= bu;
        if (kalan == 0)
            break;
    }
    file->Close(file);
    root->Close(root);

    if (kalan != 0) {
        if (fp) fp(pa, pages);
        return -1;
    }

    *out_pa = (UINT64)pa;
    *out_sz = (UINT64)got;
    return 0;
}

void fs_load_live_mods(EFI_HANDLE ImageHandle, EFI_SYSTEM_TABLE *st) {
    static const CHAR16 *const p_install[] = {
        L"\\INSTALL.BIN", L"\\EFI\\ARCTIAN\\INSTALL.BIN"
    };
    static const CHAR16 *const p_kplus[] = {
        L"\\KPLUS.BIN", L"\\EFI\\ARCTIAN\\KPLUS.BIN", L"\\KERNEL_PLUS.BIN"
    };
    static const CHAR16 *const p_desktop[] = {
        L"\\DESKTOP.BIN", L"\\EFI\\ARCTIAN\\DESKTOP.BIN"
    };
    static const struct {
        UINT32 slot;
        const char *label;
        const CHAR16 *const *paths;
        UINTN npaths;
    } specs[ARCTIAN_UEFI_LIVE_MOD_MAX] = {
        { ARCTIAN_UEFI_MOD_INSTALL, "INSTALL.BIN", p_install, 2 },
        { ARCTIAN_UEFI_MOD_KPLUS,   "KPLUS.BIN",   p_kplus,   3 },
        { ARCTIAN_UEFI_MOD_DESKTOP, "DESKTOP.BIN", p_desktop, 2 },
    };

    if (!g_uefi_livecd || !st || !st->BootServices) return;
    EFI_BOOT_SERVICES *bs = st->BootServices;
    arctian_uefiinfo_t *ui = arctian_uefiinfo();

    EFI_SIMPLE_FILE_SYSTEM *dev_sfs = 0;
    EFI_LOADED_IMAGE *li = 0;
    if (bs->HandleProtocol(ImageHandle, (EFI_GUID *)&g_loadedimage_guid,
                           (void **)&li) == EFI_SUCCESS && li && li->DeviceHandle) {
        bs->HandleProtocol(li->DeviceHandle, (EFI_GUID *)&g_sfs_guid,
                           (void **)&dev_sfs);
    }

    EFI_HANDLE *handles = 0;
    UINTN nhandles = 0;
    if (bs->LocateHandleBuffer) {
        typedef EFI_STATUS (EFIAPI *locate_hb_fn)(UINT32, EFI_GUID *, void *, UINTN *, EFI_HANDLE **);
        locate_hb_fn lhb = (locate_hb_fn)bs->LocateHandleBuffer;
        lhb(2 /* ByProtocol */, (EFI_GUID *)&g_sfs_guid, 0, &nhandles, &handles);
    }

    for (UINTN m = 0; m < ARCTIAN_UEFI_LIVE_MOD_MAX; m++) {
        UINT64 pa = 0, sz = 0;
        int ok = 0;
        if (g_boot_sfs &&
            load_file_from_sfs(bs, g_boot_sfs, specs[m].paths, specs[m].npaths,
                               &pa, &sz) == 0) {
            ok = 1;
        }
        if (!ok && dev_sfs && dev_sfs != g_boot_sfs &&
            load_file_from_sfs(bs, dev_sfs, specs[m].paths, specs[m].npaths,
                               &pa, &sz) == 0) {
            ok = 1;
        }
        for (UINTN h = 0; h < nhandles && !ok; h++) {
            EFI_SIMPLE_FILE_SYSTEM *hsfs = 0;
            if (bs->HandleProtocol(handles[h], (EFI_GUID *)&g_sfs_guid,
                                   (void **)&hsfs) == EFI_SUCCESS && hsfs) {
                if (hsfs == g_boot_sfs || hsfs == dev_sfs) continue;
                if (load_file_from_sfs(bs, hsfs, specs[m].paths, specs[m].npaths,
                                       &pa, &sz) == 0) {
                    ok = 1;
                }
            }
        }
        if (ok) {
            ui->live_mods[specs[m].slot].phys_addr = pa;
            ui->live_mods[specs[m].slot].size = sz;
            serial_puts("ARCTIAN-UEFI-LIVE: ");
            serial_puts(specs[m].label);
            serial_puts(" boyut=");
            serial_dec(sz);
            serial_puts(" pa=");
            serial_hex(pa);
            serial_puts("\r\n");
        }
    }

    if (handles && bs->FreePool)
        bs->FreePool(handles);
}

void fs_load_kernel(EFI_HANDLE ImageHandle, EFI_SYSTEM_TABLE *st) {
    EFI_SIMPLE_FILE_SYSTEM *sfs = 0;
    EFI_BOOT_SERVICES *bs;
    EFI_LOADED_IMAGE *li = 0;
    EFI_STATUS s1, s2;
    UINT8 *buf = 0;
    UINTN got = 0;
    int path_idx = -1;
    int loaded = 0;

    serial_puts("ARCTIAN-UEFI-FS: ");
    if (!st || !st->BootServices) {
        serial_puts("hata BootServices=0\r\n");
        return;
    }
    bs = st->BootServices;

    /* 1) Once yuklendigimiz aygitin (LoadedImage->DeviceHandle) SFS hacmini dene. */
    s1 = bs->HandleProtocol(ImageHandle, (EFI_GUID *)&g_loadedimage_guid,
                            (void **)&li);
    s2 = 0x8000000000000003ull;
    if (s1 == EFI_SUCCESS && li && li->DeviceHandle) {
        s2 = bs->HandleProtocol(li->DeviceHandle, (EFI_GUID *)&g_sfs_guid,
                                (void **)&sfs);
        if (s2 == EFI_SUCCESS && sfs) {
            if (try_load_kernel_on_sfs(bs, sfs, &buf, &got, &path_idx) == 0)
                loaded = 1;
        }
    }

    /* 2) Bulunamazsa sistemdeki tum SimpleFileSystem hacimlerini tara. */
    if (!loaded && bs->LocateHandleBuffer) {
        typedef EFI_STATUS (EFIAPI *locate_hb_fn)(UINT32, EFI_GUID *, void *, UINTN *, EFI_HANDLE **);
        locate_hb_fn lhb = (locate_hb_fn)bs->LocateHandleBuffer;
        EFI_HANDLE *handles = 0;
        UINTN nhandles = 0;
        if (lhb(2 /* ByProtocol */, (EFI_GUID *)&g_sfs_guid, 0, &nhandles, &handles) == EFI_SUCCESS && handles) {
            for (UINTN h = 0; h < nhandles && !loaded; h++) {
                EFI_SIMPLE_FILE_SYSTEM *hsfs = 0;
                if (bs->HandleProtocol(handles[h], (EFI_GUID *)&g_sfs_guid, (void **)&hsfs) == EFI_SUCCESS && hsfs) {
                    if (try_load_kernel_on_sfs(bs, hsfs, &buf, &got, &path_idx) == 0)
                        loaded = 1;
                }
            }
            if (bs->FreePool) bs->FreePool(handles);
        }
    }

    /* 3) Son care: LocateProtocol tekil SFS dene. */
    if (!loaded && bs->LocateProtocol) {
        EFI_SIMPLE_FILE_SYSTEM *lsfs = 0;
        if (bs->LocateProtocol((EFI_GUID *)&g_sfs_guid, 0, (void **)&lsfs) == EFI_SUCCESS && lsfs) {
            if (try_load_kernel_on_sfs(bs, lsfs, &buf, &got, &path_idx) == 0)
                loaded = 1;
        }
    }

    if (!loaded || !buf) {
        serial_puts("KERNEL.ELF bulunamadi (yedek: firmware'e donus) li=");
        serial_hex(s1);
        serial_puts(" dev=");
        serial_hex(s2);
        serial_puts("\r\n");
        return;
    }

    serial_puts("ok yol=");
    serial_puts(path_idx >= 0 ? g_kernel_path_names[path_idx] : "?");
    serial_puts(" boyut=");
    serial_dec(got);
    serial_puts(" ilk8=");
    serial_hexmem(buf, 8);
    serial_puts(" taban=");
    serial_hex((UINT64)(uintptr_t)buf);
    serial_puts("\r\n");

    arctian_uefiinfo()->kernel_base = (uint64_t)(uintptr_t)buf;
    arctian_uefiinfo()->kernel_size = (uint64_t)got;
}
