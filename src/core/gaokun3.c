/* gaokun3.c - HUAWEI MateBook E Go (sc8280xp) firmware quirks
 *
 * The keys and the touch panel are reachable from UEFI, but not the way a
 * keyboard-and-mouse boot manager expects:
 *  - ButtonsDxe only queues a key on its press edge, and drops whatever was
 *    pressed before an application asks.  "Hold a volume key while powering on"
 *    has to read the PMIC level directly.
 *  - I2cTouchPanel installs AbsolutePointer without touching the hardware.
 *    Huawei's own start protocol powers the controller up; config_gpio then
 *    keeps GPIO 174 low, without which only one report ever arrives.
 *  - The firmware arms the EC's boot watchdog (EC command 0x55) for 60 s -
 *    HwOpenWdtDxe early in DXE, then QcomBds again (stop + arm) shortly before
 *    the boot loader starts - and on a boot from internal storage only its
 *    ExitBootServices callbacks stop it, so a menu left up longer than that
 *    is interrupted by a power-off and power-on. */
#include <efi.h>
#include <efilib.h>
#include "gaokun3.h"
#include "gaokun3_ec.h"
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

/* EC boot watchdog, sent the way the firmware's HwEcLib does it (BIOS 2.16,
 * HwOpenWdtDxe HwPostWdt): Qualcomm I2C protocol instance 16, EC at 0x38,
 * frame and reply as in gaokun3_ec.h.  Up to three tries 20 ms apart, each
 * with its own Open/Transfer/Close.  Transfer raises the TPL to TPL_CALLBACK. */
static EFI_GUID qcom_i2c_guid = {0xb27ae8b1, 0x3e10, 0x4d07, {0xab, 0x5c, 0xeb, 0x9a, 0x6d, 0xc6, 0xfa, 0x8f}};
#define QCOM_I2C_REVISION 0x10000ULL
#define EC_I2C_INSTANCE   0x10

typedef struct {
    UINT32 bus_khz, addr, addr_type, stretch_us, core_cfg[2];
} qcom_i2c_cfg_t;
typedef struct {
    UINT8 *buf;
    UINT32 len, flags;
} qcom_i2c_desc_t;
typedef struct {
    UINT64 revision;
    EFI_STATUS (EFIAPI *open)(UINT32 instance, VOID **h);
    VOID *read, *write;
    EFI_STATUS (EFIAPI *transfer)(VOID *h, qcom_i2c_cfg_t *cfg, qcom_i2c_desc_t *desc,
                                  UINT32 count, VOID *cb, VOID *ctx, UINT32 delay_us,
                                  UINT32 *done);
    EFI_STATUS (EFIAPI *close)(VOID *h);
} qcom_i2c_t;

static EFI_STATUS ec_send_once(qcom_i2c_t *i2c, UINT8 *req, UINT8 *rsp) {
    VOID *h = NULL;
    EFI_STATUS st = i2c->open(EC_I2C_INSTANCE, &h);
    if (EFI_ERROR(st)) return st;
    if (!h) return EFI_DEVICE_ERROR;
    qcom_i2c_cfg_t cfg = {400, GAOKUN3_EC_ADDR, 0, 500, {0, 0}};
    /* Flags: START | WRITE, then START | STOP | READ. */
    qcom_i2c_desc_t d[2] = {{req, GAOKUN3_EC_FRAME_LEN, 0x5}, {rsp, GAOKUN3_EC_REPLY_LEN, 0xB}};
    UINT32 done = 0;
    st = i2c->transfer(h, &cfg, d, 2, NULL, NULL, 0, &done);
    i2c->close(h);
    if (EFI_ERROR(st)) return st;
    if (done != GAOKUN3_EC_FRAME_LEN + GAOKUN3_EC_REPLY_LEN) return EFI_DEVICE_ERROR;
    int r = gaokun3_ec_wdt_reply(req, rsp);
    return r == GAOKUN3_EC_OK ? EFI_SUCCESS : r == GAOKUN3_EC_BAD_PEC ? EFI_CRC_ERROR : EFI_DEVICE_ERROR;
}

void gaokun3_ec_wdt_stop(void) {
    static int sent;
    if (sent) return;
    sent = 1;
    VOID *hw = NULL;
    qcom_i2c_t *i2c = NULL;
    /* Only a gaokun3's firmware has Huawei's touch start protocol: elsewhere
     * 0x38 on I2C instance 16 may be some other device. */
    if (EFI_ERROR(BS->LocateProtocol(&hw_touch_guid, NULL, &hw)) || !hw)
        return;
    if (EFI_ERROR(BS->LocateProtocol(&qcom_i2c_guid, NULL, (void **)&i2c)) || !i2c) {
        efi_log(L"gaokun3: EC watchdog: no Qualcomm I2C protocol, not stopped");
        return;
    }
    if (i2c->revision != QCOM_I2C_REVISION) {
        efi_log(L"gaokun3: EC watchdog: unknown I2C protocol revision, not stopped");
        return;
    }
    UINT8 req[GAOKUN3_EC_FRAME_LEN], rsp[GAOKUN3_EC_REPLY_LEN];
    gaokun3_ec_wdt_frame(GAOKUN3_EC_WDT_STOP, 0, req);
    EFI_STATUS st = EFI_NOT_READY;
    UINTN t;
    for (t = 1;; t++) {
        for (UINTN i = 0; i < GAOKUN3_EC_REPLY_LEN; i++) rsp[i] = 0;
        st = ec_send_once(i2c, req, rsp);
        if (!EFI_ERROR(st) || t == 3) break;
        BS->Stall(20000);
    }
    CHAR16 m[112];
    SPrint(m, sizeof(m), L"gaokun3: EC watchdog stop: %r (try %d, reply %02x %02x %02x %02x)",
           st, (int)t, rsp[0], rsp[1], rsp[2], rsp[3]);
    efi_log(m);
}
