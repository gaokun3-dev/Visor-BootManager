/* gaokun3.h - HUAWEI MateBook E Go (sc8280xp) firmware quirks */
#pragma once
#include <efi.h>

/* Either volume key held right now while the power key is not (three PMIC
 * level reads, no waiting).  Power + volume is the next stage's (gk3boot's)
 * menu combination and does not count.  On machines without these PMIC
 * protocols nothing counts as held. */
int gaokun3_volume_only_held(void);

/* Start the firmware touch controller and return the panel's own absolute
 * pointer, or NULL when this is not a gaokun3. Takes ~0.6 s, so the GUI
 * calls it only once its first menu frame is on screen - never on a boot
 * that shows no menu, splash or not. */
EFI_ABSOLUTE_POINTER_PROTOCOL *gaokun3_touch_open(void);

/* Stop the EC's boot watchdog.  The firmware arms it for 60 s on every boot
 * and, on a boot from internal storage, stops it only at ExitBootServices;
 * when it runs out, the tablet gets a power key press (which a menu takes as
 * Enter) and is then powered off and on again.  Call it on user input: a menu
 * nobody touches keeps the firmware's behaviour.  That expiry press cannot be
 * told from a real one, so it calls this too, but by then the power-off is
 * already under way and the stop changes nothing.  Sent once per boot - later
 * calls do nothing - and only on a gaokun3's firmware (Huawei's touch start
 * protocol present).  Not re-armed.  Must run at TPL_CALLBACK or lower. */
void gaokun3_ec_wdt_stop(void);

/* The power key's short press arrives as this scan code (UEFI "Suspend"). */
#define GAOKUN3_SCAN_POWER 0x0102

/* Treat the power key's short press as Enter, so a device with no keyboard
 * can confirm.  For loops where Enter picks the highlighted choice only: a
 * prompt that takes typed text must not call it, or the power key would
 * submit a half-typed line. */
static inline void gaokun3_power_as_enter(EFI_INPUT_KEY *key) {
    if (key->ScanCode == GAOKUN3_SCAN_POWER) {
        key->ScanCode = 0;
        key->UnicodeChar = 0x0D;
    }
}
