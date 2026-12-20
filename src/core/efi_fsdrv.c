/* efi_fsdrv.c - deferred filesystem driver loading and block probing */
#include "efi_helpers_internal.h"

#define MAX_DEFERRED_DRIVERS 8
#define MAX_DRIVER_CANDIDATES 64
static EFI_HANDLE g_deferred_drivers[MAX_DEFERRED_DRIVERS];
static CHAR16     g_deferred_names[MAX_DEFERRED_DRIVERS][128];
static int g_deferred_count;
static int g_deferred_started;
static int g_deferred_any_started;

static int cmp_name_ci(const CHAR16 *a, const CHAR16 *b) {
    while (*a && *b) {
        CHAR16 ca = (*a >= L'A' && *a <= L'Z') ? (*a + 32) : *a;
        CHAR16 cb = (*b >= L'A' && *b <= L'Z') ? (*b + 32) : *b;
        if (ca != cb) return (int)ca - (int)cb;
        a++; b++;
    }
    return (int)*a - (int)*b;
}

int efi_fs_drivers_deferred(void) {
    return g_deferred_count > 0 && !g_deferred_started;
}

int efi_fs_drivers_pending(void) {
    return efi_fs_drivers_deferred() || !efi_fs_probe_exhausted();
}

int g_deferred_lazy = 1;

void efi_fs_drivers_set_lazy(int enabled) {
    g_deferred_lazy = enabled ? 1 : 0;
}

int efi_handle_has_filesystem(EFI_HANDLE handle) {
    void *io = NULL;
    return handle &&
           !EFI_ERROR(BS->HandleProtocol(handle,
                          &gEfiSimpleFileSystemProtocolGuid, &io)) && io;
}

/* shim's loader protocol (shim >= 16) hooks LoadImage/StartImage. Its
 * StartImage only supports applications: once the entry point returns it
 * unconditionally frees the image, which leaves a boot-service driver running
 * from freed memory and hangs the first time that memory is reused. For images
 * shim loaded, call the entry point ourselves so the driver stays resident.
 * Not covered: a driver that calls BS->Exit() from its entry point. shim's
 * Exit() longjmps into a context that only its own StartImage sets up. EfiFs
 * only calls Exit() from grub_exit(), on fatal errors. */
static EFI_GUID shim_loaded_image_guid = { 0x6e6baeb8, 0x7108, 0x4179,
    { 0x94, 0x9d, 0xa3, 0x49, 0x34, 0x15, 0xec, 0x97 } };

typedef EFI_STATUS (EFIAPI *efi_image_entry_t)(EFI_HANDLE, EFI_SYSTEM_TABLE *);

static EFI_STATUS start_driver_image(EFI_HANDLE drv) {
    void *shim_image = NULL;
    EFI_LOADED_IMAGE *li = NULL;
    if (EFI_ERROR(BS->HandleProtocol(drv, &shim_loaded_image_guid, &shim_image)) ||
        EFI_ERROR(BS->HandleProtocol(drv, &gEfiLoadedImageProtocolGuid, (void **)&li)) ||
        !li || !li->ImageBase || li->ImageSize < 0x40)
        return BS->StartImage(drv, NULL, NULL);

    UINT8 *base = (UINT8 *)li->ImageBase;
    UINT32 pe = *(UINT32 *)(base + 0x3c);
    if (base[0] != 'M' || base[1] != 'Z' || pe > li->ImageSize - 0x2c ||
        base[pe] != 'P' || base[pe + 1] != 'E') {
        efi_log(L"WARN: shim-loaded driver has no PE header in memory - using StartImage");
        return BS->StartImage(drv, NULL, NULL);
    }
    UINT32 aep = *(UINT32 *)(base + pe + 24 + 16); /* OptionalHeader.AddressOfEntryPoint */
    if (aep == 0 || aep >= li->ImageSize) return BS->StartImage(drv, NULL, NULL);

    efi_log(L"drivers: shim-loaded driver - calling entry point directly (keeps it resident)");
    efi_image_entry_t entry = (efi_image_entry_t)(base + aep);
    return entry(drv, ST);
}

void efi_start_deferred_images(void) {
    if (g_deferred_started) return;
    if (g_deferred_count == 0) { g_deferred_started = 1; return; }

    efi_log(L"drivers: starting deferred filesystem drivers");
    int started = 0;
    for (int i = 0; i < g_deferred_count; i++) {
        EFI_STATUS st = start_driver_image(g_deferred_drivers[i]);
        if (!EFI_ERROR(st)) {
            started++;
            CHAR16 m[160];
            SPrint(m, sizeof(m), L"drivers: started %s", g_deferred_names[i]);
            efi_log(m);
        } else {
            CHAR16 m[192];
            SPrint(m, sizeof(m), L"WARN: driver %s failed StartImage (status=0x%lx)",
                   g_deferred_names[i], (long)st);
            efi_log(m);
            BS->UnloadImage(g_deferred_drivers[i]);
        }
        g_deferred_drivers[i] = NULL;
    }
    if (started > 0)
        g_deferred_any_started = 1;
    g_deferred_count = 0;
    g_deferred_started = 1;

    CHAR16 msg[64];
    SPrint(msg, sizeof(msg), L"drivers: started %d filesystem driver(s)", started);
    efi_log(msg);
}

static EFI_HANDLE *g_probe_blk;
static UINTN       g_probe_n;
static UINTN       g_probe_i;
static int         g_probe_ready;

static void probe_init(CHAR16 *prefer_uuid) {
    if (g_probe_ready) return;
    g_probe_ready = 1;
    g_probe_n = 0;
    g_probe_i = 0;
    g_probe_blk = efi_locate_handle_buffer(&gEfiBlockIoProtocolGuid, &g_probe_n);
    if (!g_probe_blk) { g_probe_n = 0; return; }

    UINTN out = 0;
    for (int pass = prefer_uuid && prefer_uuid[0] ? 0 : 1; pass < 2; pass++) {
        for (UINTN i = out; i < g_probe_n; i++) {
            EFI_HANDLE h = g_probe_blk[i];
            if (pass == 0) {
                if (!efi_handle_matches_partition_uuid(h, prefer_uuid)) continue;
            } else {
                EFI_BLOCK_IO *bio = NULL;
                if (EFI_ERROR(BS->HandleProtocol(h, &gEfiBlockIoProtocolGuid,
                                                 (void **)&bio)) ||
                    !bio || !bio->Media || !bio->Media->LogicalPartition)
                    continue;
            }
            EFI_HANDLE t = g_probe_blk[out];
            g_probe_blk[out] = h;
            g_probe_blk[i] = t;
            out++;
        }
    }
}

int efi_fs_probe_exhausted(void) {
    return g_probe_ready && g_probe_i >= g_probe_n;
}

int fs_probe_pending(void) {
    return g_probe_ready ? (g_probe_i < g_probe_n) : g_deferred_any_started;
}

static void probe_block(EFI_HANDLE h) {
    UINT64 t0 = arch_now_us();
    BS->ConnectController(h, NULL, NULL, FALSE);
    efi_log_slow(L"ConnectController (driver binding to a block device)", t0);
}

int efi_connect_next_block(CHAR16 *prefer_uuid) {
    probe_init(prefer_uuid);
    while (g_probe_i < g_probe_n) {
        EFI_HANDLE h = g_probe_blk[g_probe_i++];
        if (!h || efi_handle_has_filesystem(h)) continue;
        probe_block(h);
        return 1;
    }
    return 0;
}

void efi_probe_scoped_blocks(int (*include)(EFI_HANDLE)) {
    efi_start_deferred_images();
    probe_init(NULL);

    UINTN kept = g_probe_i;
    for (UINTN i = kept; i < g_probe_n; i++) {
        EFI_HANDLE h = g_probe_blk[i];
        if (!h || efi_handle_has_filesystem(h)) continue;
        if (include(h))
            probe_block(h);
        else
            g_probe_blk[kept++] = h;
    }
    g_probe_n = kept;
}

void efi_start_deferred_drivers(void) {
    if (g_deferred_started && efi_fs_probe_exhausted()) return;
    efi_start_deferred_images();

    UINTN connected = 0;
    while (efi_connect_next_block(NULL)) connected++;

    { CHAR16 m[112]; SPrint(m, sizeof(m),
        L"drivers: deferred start complete (probed %d of %d block device(s))",
        (int)connected, (int)g_probe_n);
      efi_log(m); }
}

void efi_load_fs_drivers(void) {
    EFI_FILE_PROTOCOL *root = efi_boot_volume_root();
    if (!root) return;

    EFI_FILE_PROTOCOL *dir = efi_open_dir(root, L"\\EFI\\visor\\drivers");
    if (!dir) { root->Close(root); return; }

    EFI_HANDLE boot_dev = boot_device_handle();
    int sb = efi_secure_boot_enabled();
    CHAR16 *names[MAX_DRIVER_CANDIDATES];
    int name_count = 0;
    int extra_skipped = 0;
    CHAR16 name[128];
    int is_dir;
    while (efi_read_dirent(dir, name, 128, &is_dir)) {
        if (is_dir || !has_efi_suffix(name)) continue;
        if (name_count < MAX_DRIVER_CANDIDATES) {
            CHAR16 *copy = efi_strdup(name);
            if (!copy) {
                efi_log(L"WARN: drivers: out of memory listing \\EFI\\visor\\drivers");
                break;
            }
            names[name_count++] = copy;
        } else {
            extra_skipped++;
        }
    }
    dir->Close(dir);

    if (extra_skipped > 0) {
        CHAR16 m[112];
        SPrint(m, sizeof(m),
               L"WARN: drivers: %d extra .efi file(s) beyond %d ignored",
               extra_skipped, MAX_DRIVER_CANDIDATES);
        efi_log(m);
    }

    /* Sort driver filenames alphabetically so startup order matches
     * systemd-boot (e.g. qebspilaa64.efi before slbounceaa64.efi). */
    for (int i = 1; i < name_count; i++) {
        CHAR16 *key = names[i];
        int j = i - 1;
        while (j >= 0 && cmp_name_ci(names[j], key) > 0) {
            names[j + 1] = names[j];
            j--;
        }
        names[j + 1] = key;
    }

    for (int i = 0; i < name_count; i++) {
        if (g_deferred_count >= MAX_DEFERRED_DRIVERS) {
            CHAR16 m[192];
            SPrint(m, sizeof(m),
                   L"WARN: driver limit (%d) reached - skipping %s",
                   MAX_DEFERRED_DRIVERS, names[i]);
            efi_log(m);
            continue;
        }

        CHAR16 path[256];
        SPrint(path, sizeof(path), L"\\EFI\\visor\\drivers\\%s", names[i]);

        efi_file_buffer_t *buf = efi_load_file_from_root(root, path, NULL);
        if (!buf) {
            CHAR16 m[192];
            SPrint(m, sizeof(m), L"WARN: driver %s could not be read - skipping", names[i]);
            efi_log(m);
            continue;
        }
        if (buf->data && buf->size) {
            if (sb && efi_shim_verify(buf->data, buf->size) == 0) {
                CHAR16 m[192];
                SPrint(m, sizeof(m), L"WARN: driver %s rejected by SHIM_LOCK - skipping", names[i]);
                efi_log(m);
            } else {
                EFI_HANDLE drv = NULL;
                EFI_DEVICE_PATH *drv_dp = boot_dev
                    ? efi_make_file_path(boot_dev, path) : NULL;
                EFI_STATUS st = BS->LoadImage(FALSE, IH, drv_dp, buf->data, buf->size, &drv);
                if (EFI_ERROR(st) && drv_dp &&
                    st != EFI_SECURITY_VIOLATION && st != EFI_ACCESS_DENIED) {
                    drv = NULL;
                    st = BS->LoadImage(FALSE, IH, drv_dp, NULL, 0, &drv);
                }
                if (EFI_ERROR(st) && drv_dp &&
                    st != EFI_SECURITY_VIOLATION && st != EFI_ACCESS_DENIED) {
                    CHAR16 m[256];
                    SPrint(m, sizeof(m),
                           L"WARN: driver %s LoadImage(devpath) failed (status=0x%lx) - retrying without path",
                           names[i], (long)st);
                    efi_log(m);
                    drv = NULL;
                    st = BS->LoadImage(FALSE, IH, NULL, buf->data, buf->size, &drv);
                }
                efi_free_pool(drv_dp);
                if (!EFI_ERROR(st) && drv) {
                    UINTN k = 0;
                    while (names[i][k] && k < 127) {
                        g_deferred_names[g_deferred_count][k] = names[i][k];
                        k++;
                    }
                    g_deferred_names[g_deferred_count][k] = L'\0';
                    g_deferred_drivers[g_deferred_count++] = drv;
                } else {
                    if (st == EFI_SECURITY_VIOLATION && drv)
                        BS->UnloadImage(drv);
                    if (!EFI_ERROR(st) && !drv)
                        st = EFI_LOAD_ERROR;
                    CHAR16 m[256];
                    SPrint(m, sizeof(m),
                           L"WARN: driver %s failed LoadImage (status=0x%lx)",
                           names[i], (long)st);
                    efi_log(m);
                }
            }
        }
        if (buf->data)
            efi_free_pool(buf->data);
        efi_free_pool(buf);
    }
    for (int i = 0; i < name_count; i++)
        efi_free_pool(names[i]);
    root->Close(root);

    if (g_deferred_count == 0) { efi_log(L"drivers: none loaded"); return; }

    CHAR16 msg[64];
    SPrint(msg, sizeof(msg), L"drivers: loaded %d (deferred start)", g_deferred_count);
    efi_log(msg);
}
