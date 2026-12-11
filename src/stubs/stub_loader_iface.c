/* stub_loader_iface.c - stub when the LoaderXxx EFI variable interface is compiled out */

#include "loader_iface.h"
#include "efi_helpers.h"

/* (UINTN)-1 is "no override": main.c only replaces default= (and skips
 * remember_last) when an entry was picked, and 0 would always pick the first. */
UINTN loader_apply_overrides(config_t *config, boot_entry_t *entries, UINTN entry_count, INTN *timeout_io) {
    (void)config; (void)entries; (void)entry_count; (void)timeout_io;
    return (UINTN)-1;
}

void loader_export_common(config_t *config) {
    (void)config;
}

void loader_export_entries(boot_entry_t *entries) {
    (void)entries;
}

/* Entry IDs come from this feature: without it default=<id> cannot match. */
void loader_resolve_default(config_t *config) {
    if (!config || !config->default_id) return;
    efi_log(L"WARN: default= names an entry ID, which needs the loader_iface feature - using entry 0");
    config->default_entry = 0;
    efi_free_pool(config->default_id);
    config->default_id = NULL;
}

void loader_mark_init(void) { }

void loader_mark_menu(void) { }

void loader_mark_selected(boot_entry_t *entry) {
    (void)entry;
}
