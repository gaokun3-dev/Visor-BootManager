/* gaokun3.h - HUAWEI MateBook E Go (sc8280xp) firmware quirks */
#pragma once
#include <efi.h>

/* Either volume key held right now while the power key is not (three PMIC
 * level reads, no waiting).  Power + volume is the next stage's (gk3boot's)
 * menu combination and does not count.  On machines without these PMIC
 * protocols nothing counts as held. */
int gaokun3_volume_only_held(void);

/* Start the firmware touch controller and return the panel's own absolute
 * pointer, or NULL when this is not a gaokun3. Takes ~0.6 s - call it only
 * once a menu is actually going to be shown. */
EFI_ABSOLUTE_POINTER_PROTOCOL *gaokun3_touch_open(void);

/* The power key's short press arrives as this scan code (UEFI "Suspend"). */
#define GAOKUN3_SCAN_POWER 0x0102
