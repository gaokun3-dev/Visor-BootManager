/* gaokun3_ec.h - frames and replies of the EC's boot watchdog (EC command 0x55)
 *
 * Pure byte handling, so the host test (tools/test_gaokun3_ec.c, make
 * check-gaokun3-ec) can check it against replies worked out with the
 * firmware's own algorithm; gaokun3_ec_wdt_stop() (core/gaokun3.c) does the
 * I2C transfer.  As the firmware's HwEcLib (BIOS 2.16) sends it:
 *   request  02 55 03 op hi lo      op 3 stops, op 1 arms for (hi,lo) seconds
 *   reply    err len data PEC       err 0, len at most 1; PEC is CRC-8 (poly
 *                                   0x07, init 0) over 70, the request, 71,
 *                                   err, len and data (70/71: the EC's I2C
 *                                   address 0x38 written and read) */
#ifndef VISOR_GAOKUN3_EC_H
#define VISOR_GAOKUN3_EC_H

#ifdef GAOKUN3_EC_HOST_TEST
#include <stdint.h>
typedef uint8_t   UINT8;
typedef uint16_t  UINT16;
typedef uintptr_t UINTN;
#else
#include <efi.h>
#endif

#define GAOKUN3_EC_ADDR      0x38
#define GAOKUN3_EC_FRAME_LEN 6
#define GAOKUN3_EC_REPLY_LEN 4
#define GAOKUN3_EC_WDT_STOP  3
#define GAOKUN3_EC_WDT_ARM   1

#define GAOKUN3_EC_OK        0
#define GAOKUN3_EC_ERR      -1   /* err byte not 0, or len past what 0x55 returns */
#define GAOKUN3_EC_BAD_PEC  -2

void gaokun3_ec_wdt_frame(UINT8 op, UINT16 sec, UINT8 out[GAOKUN3_EC_FRAME_LEN]);

/* Checks a GAOKUN3_EC_REPLY_LEN-byte reply rsp to the 0x55 request req. */
int gaokun3_ec_wdt_reply(const UINT8 req[GAOKUN3_EC_FRAME_LEN], const UINT8 rsp[GAOKUN3_EC_REPLY_LEN]);

#endif
