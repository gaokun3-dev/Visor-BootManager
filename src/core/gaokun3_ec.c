/* gaokun3_ec.c - frames and replies of the EC's boot watchdog (gaokun3_ec.h) */
#include "gaokun3_ec.h"

static UINT8 crc8(UINT8 crc, const UINT8 *p, UINTN n) {
    for (UINTN i = 0; i < n; i++) {
        crc ^= p[i];
        for (int b = 0; b < 8; b++)
            crc = (UINT8)((crc & 0x80) ? (crc << 1) ^ 0x07 : crc << 1);
    }
    return crc;
}

void gaokun3_ec_wdt_frame(UINT8 op, UINT16 sec, UINT8 out[GAOKUN3_EC_FRAME_LEN]) {
    out[0] = 0x02;
    out[1] = 0x55;
    out[2] = 3;
    out[3] = op;
    out[4] = (UINT8)(sec >> 8);
    out[5] = (UINT8)sec;
}

int gaokun3_ec_wdt_reply(const UINT8 req[GAOKUN3_EC_FRAME_LEN], const UINT8 rsp[GAOKUN3_EC_REPLY_LEN]) {
    if (rsp[0] != 0 || rsp[1] > 1) return GAOKUN3_EC_ERR;
    UINT8 aw = GAOKUN3_EC_ADDR << 1, ar = (GAOKUN3_EC_ADDR << 1) | 1;
    UINT8 crc = crc8(0, &aw, 1);
    crc = crc8(crc, req, GAOKUN3_EC_FRAME_LEN);
    crc = crc8(crc, &ar, 1);
    crc = crc8(crc, rsp, (UINTN)rsp[1] + 2);
    return crc == rsp[rsp[1] + 2] ? GAOKUN3_EC_OK : GAOKUN3_EC_BAD_PEC;
}
