/* bgrt.c - find the firmware's boot logo through the ACPI tables
 *
 * The Boot Graphics Resource Table (ACPI 6.5, 5.2.23) names the BMP the
 * firmware drew while it started and where on the screen it drew it. Every
 * table on the way (RSDP, XSDT, BGRT) is checked for its signature, length and
 * checksum before a field of it is used. No firmware calls: UEFI identity-maps
 * the tables and the picture, and the host test builds them in its own memory. */
#include "bgrt.h"

#define TABLE_MAX_LEN 0x10000u      /* far more than any RSDP, XSDT or BGRT */
#define BMP_MAX_SIZE  (64u << 20)   /* a 2560x1600 32-bit BMP is 16 MiB */

static UINT32 rd32(const UINT8 *p) {
    return (UINT32)p[0] | (UINT32)p[1] << 8 | (UINT32)p[2] << 16 | (UINT32)p[3] << 24;
}

static UINT64 rd64(const UINT8 *p) {
    return (UINT64)rd32(p) | (UINT64)rd32(p + 4) << 32;
}

static int sig_is(const UINT8 *p, const char *sig, UINTN n) {
    for (UINTN i = 0; i < n; i++)
        if (p[i] != (UINT8)sig[i]) return 0;
    return 1;
}

static int sums_to_zero(const UINT8 *p, UINTN n) {
    UINT8 sum = 0;
    for (UINTN i = 0; i < n; i++) sum = (UINT8)(sum + p[i]);
    return sum == 0;
}

/* One BGRT: version at 36 (1), status at 38, image type at 39 (0 = BMP),
 * image address at 40, offset x at 48, offset y at 52 */
static int check_bgrt(const UINT8 *bgrt, bgrt_logo_t *out) {
    UINT32 len = rd32(bgrt + 4);
    if (len < 56 || len > TABLE_MAX_LEN || !sums_to_zero(bgrt, len) ||
        (bgrt[36] | bgrt[37] << 8) != 1)
        return BGRT_BAD_TABLE;
    /* status bits 2:1 give the rotation the firmware drew the logo with
     * (ACPI 6.2 and later); drawing it upright again is not done here */
    if (bgrt[39] != 0 || (bgrt[38] & 0x06))
        return BGRT_UNSUPPORTED;

    /* the BMP file header: "BM", then the file size, which bounds every read
     * the decoder makes (as Linux's efi-bgrt does) */
    const UINT8 *img = (const UINT8 *)(UINTN)rd64(bgrt + 40);
    if (!img || img[0] != 'B' || img[1] != 'M')
        return BGRT_BAD_IMAGE;
    UINT32 size = rd32(img + 2);
    if (size < 54 || size > BMP_MAX_SIZE)
        return BGRT_BAD_IMAGE;

    out->image = img;
    out->size = size;
    out->x = rd32(bgrt + 48);
    out->y = rd32(bgrt + 52);
    return BGRT_OK;
}

int bgrt_find(const UINT8 *rsdp, bgrt_logo_t *out) {
    out->count = out->index = 0;
    /* ACPI 2.0 RSDP: "RSD PTR ", revision at 15, length at 20, XSDT at 24,
     * the extended checksum over the whole length */
    if (!rsdp || !sig_is(rsdp, "RSD PTR ", 8) || rsdp[15] < 2)
        return BGRT_NO_XSDT;
    UINT32 len = rd32(rsdp + 20);
    if (len < 36 || len > TABLE_MAX_LEN || !sums_to_zero(rsdp, len))
        return BGRT_NO_XSDT;

    /* XSDT: a table header (36 bytes) and then 64-bit table addresses */
    const UINT8 *xsdt = (const UINT8 *)(UINTN)rd64(rsdp + 24);
    if (!xsdt || !sig_is(xsdt, "XSDT", 4))
        return BGRT_NO_XSDT;
    len = rd32(xsdt + 4);
    if (len < 36 || len > TABLE_MAX_LEN || (len - 36) % 8 || !sums_to_zero(xsdt, len))
        return BGRT_NO_XSDT;

    /* every BGRT is checked; the last good one wins */
    int r = BGRT_ABSENT;
    UINT32 n = 0, used = 0;
    bgrt_logo_t found = { 0 }, cur;
    for (UINT32 off = 36; off < len; off += 8) {
        const UINT8 *t = (const UINT8 *)(UINTN)rd64(xsdt + off);
        if (!t || !sig_is(t, "BGRT", 4)) continue;
        n++;
        int c = check_bgrt(t, &cur);
        if (c == BGRT_OK) {
            found = cur;
            used = n;
        } else if (!used) {
            r = c;
        }
    }
    if (used) {
        *out = found;
        r = BGRT_OK;
    }
    out->count = n;
    out->index = used;
    return r;
}
