/* gaokun3.c - HUAWEI MateBook E Go (sc8280xp) firmware quirks
 *
 * The keys and the touch panel are reachable from UEFI, but not the way a
 * keyboard-and-mouse boot manager expects:
 *  - ButtonsDxe only queues a key on its press edge, and drops whatever was
 *    pressed before an application asks.  "Hold a volume key while powering on"
 *    has to read the PMIC level directly.
 *  - I2cTouchPanel installs AbsolutePointer without touching the hardware.
 *    Huawei's own start protocol powers the controller up; config_gpio then
 *    keeps GPIO 174 low, without which only one report ever arrives. */
#include <efi.h>
#include <efilib.h>
#include "gaokun3.h"
#include "efi_helpers.h"

/* Calls mirrored from ButtonsDxe (BIOS 2.16, 5bd181db-...): PwrOn function at
 * 0x18 reads the power key with (0, 0) and RESIN (vol-down) with (0, 1);
 * PmicGpio function at 0x38 reads the vol-up GPIO with (1, 5, 0), any value
 * other than 1 meaning pressed.  Checked on hardware with gk3probe on
 * 2026-12-13: the volume reads work, and the power read is a live level, not
 * a latch - 1 only while the key is held, 0 when an application starts even
 * right after the power-on press - and holding power with vol-down for ~3 s
 * neither resets nor powers the machine off. */
static EFI_GUID pmic_pwron_guid = {0x9ba45b66, 0xefa4, 0x441c, {0xa3, 0xe4, 0xed, 0x22, 0x24, 0x78, 0x6b, 0xe2}};
static EFI_GUID pmic_gpio_guid  = {0x4bc5c6d7, 0x4ca4, 0x8835, {0xd1, 0xbc, 0xd2, 0x9c, 0xc2, 0x02, 0x5d, 0x4a}};
typedef EFI_STATUS (EFIAPI *pon_read_fn)(UINT32 pmic, UINT32 irq, BOOLEAN *on);
typedef EFI_STATUS (EFIAPI *gpio_read_fn)(UINT32 pmic, UINT32 gpio, UINT32 kind, UINT8 *val);

int gaokun3_volume_only_held(void) {
    UINT8 *pwron = NULL, *gpio = NULL;
    BOOLEAN power = 0, resin = 0;
    UINT8 level = 1;
    EFI_STATUS s0 = EFI_NOT_FOUND, s1 = EFI_NOT_FOUND, s2 = EFI_NOT_FOUND;
    if (!EFI_ERROR(BS->LocateProtocol(&pmic_pwron_guid, NULL, (void **)&pwron)) && pwron) {
        pon_read_fn pon_read = *(pon_read_fn *)(pwron + 0x18);
        s0 = pon_read(0, 0, &power);
        s1 = pon_read(0, 1, &resin);
    }
    if (!EFI_ERROR(BS->LocateProtocol(&pmic_gpio_guid, NULL, (void **)&gpio)) && gpio)
        s2 = (*(gpio_read_fn *)(gpio + 0x38))(1, 5, 0, &level);
    CHAR16 m[128];
    SPrint(m, sizeof(m), L"gaokun3: power %d (%r), vol-down %d (%r), vol-up level %d (%r)",
           (int)power, s0, (int)resin, s1, (int)level, s2);
    efi_log(m);
    /* Power + volume asks for the next stage's menu (gk3boot), not this one.
     * Only a successful read counts as held, so a power key that cannot be
     * read never blocks the volume keys. */
    if (!EFI_ERROR(s0) && power)
        return 0;
    return resin || level != 1;
}

static EFI_GUID hw_touch_guid = {0x8d59d323, 0xc654, 0x4ae7, {0x7b, 0x15, 0xf2, 0x59, 0x04, 0x99, 0x2a, 0x42}};
typedef struct hw_touch {
    UINT64 started;
    EFI_STATUS (EFIAPI *start)(struct hw_touch *);
    VOID (EFIAPI *config_gpio)(VOID);
} hw_touch_t;

EFI_ABSOLUTE_POINTER_PROTOCOL *gaokun3_touch_open(void) {
    hw_touch_t *hw = NULL;
    if (EFI_ERROR(BS->LocateProtocol(&hw_touch_guid, NULL, (void **)&hw)) || !hw)
        return NULL;
    if (!(hw->started & 0xff)) {
        hw->start(hw);
        hw->config_gpio();
    }

    /* The ConsoleIn handle carries ConSplitter's merged pointer; take the
     * panel's own one. */
    EFI_GUID apg = EFI_ABSOLUTE_POINTER_PROTOCOL_GUID;
    UINTN n = 0;
    EFI_HANDLE *hs = NULL;
    EFI_ABSOLUTE_POINTER_PROTOCOL *ap = NULL;
    if (EFI_ERROR(BS->LocateHandleBuffer(ByProtocol, &apg, NULL, &n, &hs)))
        return NULL;
    for (UINTN i = 0; i < n && !ap; i++) {
        EFI_ABSOLUTE_POINTER_PROTOCOL *p = NULL;
        if (hs[i] != ST->ConsoleInHandle &&
            !EFI_ERROR(BS->HandleProtocol(hs[i], &apg, (void **)&p)) && p && p->Mode &&
            p->Mode->AbsoluteMaxX > p->Mode->AbsoluteMinX)
            ap = p;
    }
    BS->FreePool(hs);
    return ap;
}
