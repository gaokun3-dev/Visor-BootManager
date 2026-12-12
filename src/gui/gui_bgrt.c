/* gui_bgrt.c - the firmware's boot logo (ACPI BGRT) as the menu's backdrop
 *
 * Most firmware draws its vendor logo while it starts and describes it in the
 * Boot Graphics Resource Table. With no background picture configured, Visor
 * draws that logo again, unscaled, where the firmware drew it (gui_draw_background),
 * so the menu comes up over the screen the firmware left instead of a flat
 * colour. Nothing is read from disk: the picture is the firmware's own copy. */
#include "gui_internal.h"
#include "bgrt.h"

static EFI_GUID acpi20_table_guid =
    { 0x8868e871, 0xe4f1, 0x11d3, { 0xbc, 0x22, 0x00, 0x80, 0xc7, 0x3c, 0x88, 0x81 } };

void gui_load_bgrt(gui_state_t *state) {
    /* The splash and the menu both ask; the tables do not change, so a
     * missing or unusable logo is looked for (and logged) once. */
    static int looked;
    if (!state || state->fw_logo || looked) return;
    looked = 1;

    const UINT8 *rsdp = NULL;
    for (UINTN i = 0; i < ST->NumberOfTableEntries && !rsdp; i++)
        if (CompareMem(&ST->ConfigurationTable[i].VendorGuid, &acpi20_table_guid,
                       sizeof(EFI_GUID)) == 0)
            rsdp = (const UINT8 *)ST->ConfigurationTable[i].VendorTable;

    bgrt_logo_t logo;
    int r = bgrt_find(rsdp, &logo);
    CHAR16 d[128];
    if (r != BGRT_OK) {
        SPrint(d, sizeof(d), L"bgrt: %s (%d BGRT) - solid backdrop",
               r == BGRT_NO_XSDT     ? L"no ACPI 2.0 tables" :
               r == BGRT_ABSENT      ? L"the firmware has no boot logo table" :
               r == BGRT_BAD_TABLE   ? L"the boot logo table is malformed" :
               r == BGRT_UNSUPPORTED ? L"the boot logo is not an upright BMP" :
                                       L"no BMP where the boot logo table points",
               (int)logo.count);
        efi_log(d);
        return;
    }

    icon_t *icon = bmp_decode(logo.image, logo.size);
    if (!icon) {
        efi_log(L"bgrt: the boot logo does not decode - solid backdrop");
        return;
    }
    state->fw_logo = icon;
    state->fw_logo_x = logo.x;
    state->fw_logo_y = logo.y;

    SPrint(d, sizeof(d), L"bgrt: firmware boot logo %dx%d at %d,%d (BGRT %d of %d)",
           (int)icon->width, (int)icon->height, (int)logo.x, (int)logo.y,
           (int)logo.index, (int)logo.count);
    efi_log(d);
}

void gui_apply_fw_layout(gui_state_t *state, int want) {
    UINTN x, y;
    if (!state || !want || !gui_fw_logo_place(state, &x, &y)) return;
    /* the firmware's screen with a row of systems under its logo: no title or
     * Visor logo, no power actions (their keys still work), the name under
     * each icon instead of the name and path at the bottom */
    state->fw_layout   = 1;
    state->show_title  = 0;
    state->logo_mode   = LOGO_MODE_OFF;
    state->show_names  = 1;
    state->center_info = 0;
    efi_log(L"bgrt: firmware-picker layout (firmware_layout=1)");
}
