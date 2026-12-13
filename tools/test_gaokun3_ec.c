/* test_gaokun3_ec.c - host test for src/core/gaokun3_ec.c (make check-gaokun3-ec)
 *
 * The expected PECs were worked out with the firmware's HwEcLib algorithm
 * (the same vectors as gk3boot's test/test_ecwdt.c). */
#include <stdio.h>
#include <string.h>

#include "gaokun3_ec.h"

static int g_run, g_fail;

#define CHECK(cond, what)                                                   \
    do {                                                                    \
        g_run++;                                                            \
        if (!(cond)) {                                                      \
            g_fail++;                                                       \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, what);  \
        }                                                                   \
    } while (0)

int main(void) {
    UINT8 stop[GAOKUN3_EC_FRAME_LEN], arm[GAOKUN3_EC_FRAME_LEN];
    gaokun3_ec_wdt_frame(GAOKUN3_EC_WDT_STOP, 0, stop);
    gaokun3_ec_wdt_frame(GAOKUN3_EC_WDT_ARM, 60, arm);
    static const UINT8 stop_want[] = {0x02, 0x55, 0x03, 0x03, 0x00, 0x00};
    static const UINT8 arm_want[] = {0x02, 0x55, 0x03, 0x01, 0x00, 0x3c};
    CHECK(memcmp(stop, stop_want, sizeof(stop)) == 0, "stop frame 02 55 03 03 00 00");
    CHECK(memcmp(arm, arm_want, sizeof(arm)) == 0, "arm-60 frame 02 55 03 01 00 3c");

    static const UINT8 s0[] = {0x00, 0x00, 0xa0, 0xff}, s1[] = {0x00, 0x01, 0x00, 0x7c};
    static const UINT8 a0[] = {0x00, 0x00, 0xb3, 0x00}, a1[] = {0x00, 0x01, 0x00, 0x05};
    CHECK(gaokun3_ec_wdt_reply(stop, s0) == GAOKUN3_EC_OK, "stop, reply 00 00 a0");
    CHECK(gaokun3_ec_wdt_reply(stop, s1) == GAOKUN3_EC_OK, "stop, reply 00 01 00 7c");
    CHECK(gaokun3_ec_wdt_reply(arm, a0) == GAOKUN3_EC_OK, "arm, reply 00 00 b3");
    CHECK(gaokun3_ec_wdt_reply(arm, a1) == GAOKUN3_EC_OK, "arm, reply 00 01 00 05");
    CHECK(gaokun3_ec_wdt_reply(arm, s0) == GAOKUN3_EC_BAD_PEC, "the stop reply does not pass for arm");

    static const UINT8 bad_pec[] = {0x00, 0x01, 0x00, 0x7d};
    static const UINT8 err[] = {0x01, 0x00, 0x00, 0x00};
    static const UINT8 too_long[] = {0x00, 0x02, 0x00, 0x00};
    static const UINT8 nothing[] = {0x00, 0x00, 0x00, 0x00};
    CHECK(gaokun3_ec_wdt_reply(stop, bad_pec) == GAOKUN3_EC_BAD_PEC, "wrong PEC");
    CHECK(gaokun3_ec_wdt_reply(stop, err) == GAOKUN3_EC_ERR, "err byte not 0");
    CHECK(gaokun3_ec_wdt_reply(stop, too_long) == GAOKUN3_EC_ERR, "len 2 is more than 0x55 returns");
    CHECK(gaokun3_ec_wdt_reply(stop, nothing) == GAOKUN3_EC_BAD_PEC, "an all-zero buffer (nothing read) fails");

    printf("gaokun3_ec: %d checks, %d failed\n", g_run, g_fail);
    return g_fail != 0;
}
