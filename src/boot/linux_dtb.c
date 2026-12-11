/* linux_dtb.c - the BLS devicetree key: load, check, install, put back */
#include "linux_internal.h"

/* The table the kernel's EFI stub (and anything else that wants a
 * devicetree) looks up, and the protocol firmware such as U-Boot offers
 * to adjust a loaded blob to the machine (memory, reserved regions...). */
static EFI_GUID dtb_table_guid =
    { 0xb1b621d5, 0xf19c, 0x41a5, { 0x83, 0x0b, 0xd9, 0x15, 0x2c, 0x69, 0xaa, 0xe0 } };
static EFI_GUID dt_fixup_guid =
    { 0xe617d64c, 0xfe08, 0x46da, { 0xf4, 0xdc, 0xbb, 0xd5, 0x87, 0x0c, 0x73, 0x00 } };

#define DT_FIXUP_APPLY_FIXUPS   0x00000001u
#define DT_FIXUP_RESERVE_MEMORY 0x00000002u

typedef struct dt_fixup_protocol {
    UINT64 Revision;
    EFI_STATUS (EFIAPI *Fixup)(struct dt_fixup_protocol *This, VOID *Fdt,
                               UINTN *BufferSize, UINT32 Flags);
} dt_fixup_protocol_t;

#define FDT_MAGIC     0xd00dfeedu
#define FDT_HDR_V16   36u            /* up to size_dt_strings */
#define FDT_HDR_V17   40u            /* adds size_dt_struct */
/* Nothing that boots needs a bigger one; a file this size is a wrong path. */
#define DTB_MAX_SIZE  (32u * 1024u * 1024u)

static UINT32 fdt32(const UINT8 *p) {
    return ((UINT32)p[0] << 24) | ((UINT32)p[1] << 16) |
           ((UINT32)p[2] << 8)  |  (UINT32)p[3];
}

/* An offset and a length that stay inside a blob of `total` bytes. */
static int fdt_span_ok(UINT32 off, UINT32 len, UINT32 total) {
    return (UINT64)off + (UINT64)len <= (UINT64)total;
}

/**
  Check that a file holds a flattened devicetree a kernel can take.

  Only the header is checked: the magic, a version a version-17 reader
  understands, a total size that fits the file, and blocks that lie inside
  that size.  The tree itself is the kernel's to parse.

  @param  p          File contents.
  @param  size       File size.
  @param  total_out  totalsize from the header, when it is usable.
  @param  why        Receives the reason when it is not.
  @param  why_size   Size of why in bytes.

  @retval 1  Usable.
  @retval 0  Not an FDT this boot can use; why says what is wrong.
**/
static int dtb_header_ok(const UINT8 *p, UINTN size, UINT32 *total_out,
                         CHAR16 *why, UINTN why_size) {
    if (size < FDT_HDR_V16) {
        SPrint(why, why_size, L"%d bytes - too short for an FDT header", (int)size);
        return 0;
    }
    if (fdt32(p) != FDT_MAGIC) {
        SPrint(why, why_size, L"no FDT magic (0x%x)", fdt32(p));
        return 0;
    }
    UINT32 total   = fdt32(p + 4);
    UINT32 off_st  = fdt32(p + 8);
    UINT32 off_str = fdt32(p + 12);
    UINT32 off_rsv = fdt32(p + 16);
    UINT32 version = fdt32(p + 20);
    UINT32 compat  = fdt32(p + 24);
    if (version < 16 || compat > 17) {
        SPrint(why, why_size, L"FDT version %d, last compatible %d - not readable as version 17",
               (int)version, (int)compat);
        return 0;
    }
    UINT32 hdr = version >= 17 ? FDT_HDR_V17 : FDT_HDR_V16;
    if (total < hdr || (UINTN)total > size) {
        SPrint(why, why_size, L"totalsize %d does not fit the %d-byte file", (int)total, (int)size);
        return 0;
    }
    UINT32 size_str = fdt32(p + 32);
    UINT32 size_st  = version >= 17 ? fdt32(p + 36) : 0;
    if (off_rsv < hdr || !fdt_span_ok(off_rsv, 16, total) ||
        off_st < hdr || !fdt_span_ok(off_st, size_st, total) ||
        off_str < hdr || !fdt_span_ok(off_str, size_str, total)) {
        SPrint(why, why_size, L"FDT blocks lie outside its totalsize %d", (int)total);
        return 0;
    }
    if ((off_rsv & 7) || (off_st & 3)) {
        SPrint(why, why_size, L"FDT blocks are misaligned");
        return 0;
    }
    *total_out = total;
    return 1;
}

/* Read path from root, or with the host's /boot mount prefix removed.  A
 * file bigger than DTB_MAX_SIZE is refused before it is read (its size goes
 * to *too_big): a path that names a kernel or a disk image by mistake would
 * otherwise be read whole first. */
static efi_file_buffer_t *dtb_read_root(EFI_FILE_PROTOCOL *root, CHAR16 *path,
                                        UINT64 *too_big) {
    CHAR16 *names[2] = { path, visor_path_without_boot_mount(path) };
    for (int i = 0; i < 2 && names[i]; i++) {
        EFI_FILE_PROTOCOL *fh = NULL;
        if (!EFI_ERROR(root->Open(root, &fh, names[i], EFI_FILE_MODE_READ, 0)) && fh) {
            UINT64 size = efi_file_size(fh);
            fh->Close(fh);
            if (size > DTB_MAX_SIZE) {
                *too_big = size;
                return NULL;
            }
        }
        int opened = 0;
        efi_file_buffer_t *buf = efi_load_file_from_root(root, names[i], &opened);
        if (buf || opened) return buf;
    }
    return NULL;
}

/**
  Read the devicetree from the entry's own volume.

  That is the volume the entry was found on, or - for an entry that does not
  record one, or when the file is not there - the volume its kernel was just
  read from.  Unlike kernels and initrds, a devicetree is not looked for on
  other volumes: one with the same path elsewhere belongs to another system
  and may describe other hardware.

  @param  path     Devicetree path from the entry.
  @param  entry    Entry being booted.
  @param  vol      Volume the kernel was read from (root may be NULL).
  @param  too_big  Set to the file size when the file is refused as too big.

  @return The file, or NULL when neither volume has it or it is too big.
**/
static efi_file_buffer_t *dtb_read(CHAR16 *path, boot_entry_t *entry, entry_volume_t *vol,
                                   UINT64 *too_big) {
    efi_file_buffer_t *buf = NULL;
    if (entry->hp_volume) {
        int same = vol && vol->root && vol->volume == entry->hp_volume;
        EFI_FILE_PROTOCOL *root = same ? vol->root : efi_open_volume_root(entry->hp_volume);
        if (root) {
            buf = dtb_read_root(root, path, too_big);
            if (!same) root->Close(root);
        }
        if (buf || same || *too_big) return buf;
    }
    if (vol && vol->root) {
        if (entry->hp_volume)
            efi_log(L"WARN: devicetree not on the entry's volume - trying the kernel's");
        buf = dtb_read_root(vol->root, path, too_big);
    }
    return buf;
}

/* The devicetree table as it is now; NULL when there is none. */
static VOID *dtb_current_table(void) {
    for (UINTN i = 0; i < ST->NumberOfTableEntries; i++)
        if (CompareMem(&ST->ConfigurationTable[i].VendorGuid, &dtb_table_guid,
                       sizeof(EFI_GUID)) == 0)
            return ST->ConfigurationTable[i].VendorTable;
    return NULL;
}

/* Kernels expect the table's blob in ACPI reclaim memory, which outlives
 * ExitBootServices(). */
static EFI_STATUS dtb_alloc(UINTN bytes, EFI_PHYSICAL_ADDRESS *addr, UINTN *pages) {
    *pages = EFI_SIZE_TO_PAGES(bytes);
    *addr = 0;
    return BS->AllocatePages(AllocateAnyPages, EfiACPIReclaimMemory, *pages, addr);
}

/**
  Let the firmware adjust the blob, when it offers EFI_DT_FIXUP_PROTOCOL.

  The protocol may ask for a bigger buffer; the blob then moves to an
  allocation of the size it asked for and the call is made once more.
  Without the protocol there is nothing to do.

  @param  dtb  Blob in its page allocation; may be moved.
  @param  len  Bytes of the blob to carry over when it moves.

  @return EFI_SUCCESS, or the error that leaves the blob unusable.
**/
static EFI_STATUS dtb_fixup(linux_dtb_t *dtb, UINTN len) {
    dt_fixup_protocol_t *fix = NULL;
    if (EFI_ERROR(BS->LocateProtocol(&dt_fixup_guid, NULL, (VOID **)&fix)) || !fix)
        return EFI_SUCCESS;

    const UINT32 flags = DT_FIXUP_APPLY_FIXUPS | DT_FIXUP_RESERVE_MEMORY;
    UINTN room = dtb->pages * EFI_PAGE_SIZE;
    EFI_STATUS st = fix->Fixup(fix, (VOID *)(UINTN)dtb->addr, &room, flags);
    if (st == EFI_BUFFER_TOO_SMALL) {
        CHAR16 m[96];
        SPrint(m, sizeof(m), L"devicetree: the firmware fixup wants %d bytes - moving the blob", (int)room);
        efi_log(m);
        if (room <= dtb->pages * EFI_PAGE_SIZE || room > DTB_MAX_SIZE)
            return EFI_BAD_BUFFER_SIZE;
        EFI_PHYSICAL_ADDRESS bigger;
        UINTN pages;
        st = dtb_alloc(room, &bigger, &pages);
        if (EFI_ERROR(st)) return st;
        CopyMem((VOID *)(UINTN)bigger, (VOID *)(UINTN)dtb->addr, len);
        ZeroMem((UINT8 *)(UINTN)bigger + len, pages * EFI_PAGE_SIZE - len);
        BS->FreePages(dtb->addr, dtb->pages);
        dtb->addr = bigger;
        dtb->pages = pages;
        room = pages * EFI_PAGE_SIZE;
        st = fix->Fixup(fix, (VOID *)(UINTN)dtb->addr, &room, flags);
    }
    {
        CHAR16 m[80];
        SPrint(m, sizeof(m), L"devicetree: firmware fixup returned 0x%lx", (long)st);
        efi_log(m);
    }
    return st;
}

/**
  Load the entry's devicetree and make it the EFI devicetree table.

  Read from the entry's volume (dtb_read()), checked, copied into ACPI
  reclaim pages, passed through the firmware's fixup protocol when there is
  one, and installed under EFI_DTB_TABLE_GUID.  The table it replaces (or its
  absence) is kept in dtb for linux_dtb_restore().

  With Secure Boot on the blob is not loaded: nothing verifies it, and a
  devicetree can describe memory and devices however it likes.  The entry
  then boots with whatever table the firmware has, as systemd-boot does.

  @param  path   Devicetree path from the entry.
  @param  entry  Entry being booted (volume hints).
  @param  vol    Volume the kernel was read from; read, left open.
  @param  dtb    State for linux_dtb_restore(); zeroed by the caller.

  @return EFI_SUCCESS when the table is in place or nothing was to be done;
          an error when the entry must not start.  On error nothing is left
          allocated or installed.
**/
EFI_STATUS linux_dtb_install(CHAR16 *path, boot_entry_t *entry,
                             entry_volume_t *vol, linux_dtb_t *dtb) {
    if (efi_secure_boot_enabled()) {
        efi_log(L"WARN: Secure Boot is on - not loading the unverified devicetree:");
        efi_log(path);
        return EFI_SUCCESS;
    }

    efi_log(L"boot: devicetree:");
    efi_log(path);
    UINT64 too_big = 0;
    efi_file_buffer_t *buf = dtb_read(path, entry, vol, &too_big);
    if (too_big) {
        CHAR16 m[112];
        SPrint(m, sizeof(m), L"ERROR: devicetree file is %ld bytes - implausibly large, not read",
               too_big);
        efi_log(m);
        efi_print(L"Invalid devicetree: file too large\r\n");
        return EFI_LOAD_ERROR;
    }
    if (!buf || !buf->data) {
        if (buf) efi_free_pool(buf);
        efi_log(L"ERROR: devicetree file not found or unreadable on the entry's volume");
        efi_print(L"Failed to load devicetree\r\n");
        return EFI_NOT_FOUND;
    }

    UINT32 total = 0;
    CHAR16 why[96];
    int ok = dtb_header_ok(buf->data, buf->size, &total, why, sizeof(why));
    if (ok && total > DTB_MAX_SIZE) {
        SPrint(why, sizeof(why), L"totalsize %d is implausibly large", (int)total);
        ok = 0;
    }
    if (!ok) {
        CHAR16 m[160];
        SPrint(m, sizeof(m), L"ERROR: devicetree is not a usable FDT: %s", why);
        efi_log(m);
        efi_print(L"Invalid devicetree: ");
        efi_print(why);
        efi_print(L"\r\n");
        efi_free_pool(buf->data);
        efi_free_pool(buf);
        return EFI_LOAD_ERROR;
    }

    EFI_STATUS st = dtb_alloc(total, &dtb->addr, &dtb->pages);
    if (EFI_ERROR(st)) {
        dtb->pages = 0;
        efi_free_pool(buf->data);
        efi_free_pool(buf);
        efi_log(L"ERROR: no memory for the devicetree");
        efi_print(L"Failed to load devicetree\r\n");
        return st;
    }
    CopyMem((VOID *)(UINTN)dtb->addr, buf->data, total);
    ZeroMem((UINT8 *)(UINTN)dtb->addr + total, dtb->pages * EFI_PAGE_SIZE - total);
    efi_free_pool(buf->data);
    efi_free_pool(buf);

    st = dtb_fixup(dtb, total);
    if (!EFI_ERROR(st)) {
        dtb->orig = dtb_current_table();
        st = BS->InstallConfigurationTable(&dtb_table_guid, (VOID *)(UINTN)dtb->addr);
    }
    if (EFI_ERROR(st)) {
        CHAR16 m[96];
        SPrint(m, sizeof(m), L"ERROR: devicetree not installed (status=0x%lx)", (long)st);
        efi_log(m);
        efi_print(L"Failed to install devicetree\r\n");
        BS->FreePages(dtb->addr, dtb->pages);
        dtb->addr = 0;
        dtb->pages = 0;
        return st;
    }
    dtb->installed = 1;

    /* The fixup may have grown the blob: report what is installed. */
    CHAR16 m[112];
    SPrint(m, sizeof(m), L"devicetree: %d bytes installed as the DTB table (%s)",
           (int)fdt32((UINT8 *)(UINTN)dtb->addr + 4),
           dtb->orig ? L"replacing the one already there" : L"there was none");
    efi_log(m);
    return EFI_SUCCESS;
}

/**
  Undo linux_dtb_install() once the started image has returned.

  The table goes back to what it was - the blob that was there (normally the
  firmware's), or no entry at all - and the pages are freed.  If the old table cannot be put back, the
  pages stay: the table would otherwise point at freed memory.

  @param  dtb  State from linux_dtb_install(); safe to call when nothing was
               installed.
**/
void linux_dtb_restore(linux_dtb_t *dtb) {
    if (!dtb || !dtb->pages) return;
    if (dtb->installed) {
        EFI_STATUS st = BS->InstallConfigurationTable(&dtb_table_guid, dtb->orig);
        if (EFI_ERROR(st)) {
            CHAR16 m[112];
            SPrint(m, sizeof(m),
                   L"WARN: could not put the previous DTB table back (status=0x%lx) - keeping ours",
                   (long)st);
            efi_log(m);
            return;
        }
        dtb->installed = 0;
        efi_log(dtb->orig ? L"devicetree: the previous DTB table is back"
                          : L"devicetree: our DTB table is removed");
    }
    BS->FreePages(dtb->addr, dtb->pages);
    dtb->addr = 0;
    dtb->pages = 0;
}
