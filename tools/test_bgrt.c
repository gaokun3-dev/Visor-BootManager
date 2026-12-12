/* test_bgrt.c - host test for src/gui/bgrt.c (make check-bgrt)
 *
 * Builds an RSDP, an XSDT, a BGRT and a small BMP in this process's memory,
 * the way UEFI firmware lays them out, and checks what bgrt_find() makes of
 * them, including each way a table can be broken. */
#include <stdio.h>
#include <string.h>

#include "bgrt.h"

static int g_run, g_fail;

#define CHECK(cond, what)                                                   \
    do {                                                                    \
        g_run++;                                                            \
        if (!(cond)) {                                                      \
            g_fail++;                                                       \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, what);  \
        }                                                                   \
    } while (0)

static void put32(UINT8 *p, UINT32 v) {
    for (int i = 0; i < 4; i++) p[i] = (UINT8)(v >> (8 * i));
}

static void put64(UINT8 *p, UINT64 v) {
    put32(p, (UINT32)v);
    put32(p + 4, (UINT32)(v >> 32));
}

/* sets the checksum byte at off so that the first n bytes sum to zero */
static void fix_sum(UINT8 *p, UINTN n, UINTN off) {
    UINT8 sum = 0;
    p[off] = 0;
    for (UINTN i = 0; i < n; i++) sum = (UINT8)(sum + p[i]);
    p[off] = (UINT8)(0x100 - sum);
}

static void header(UINT8 *t, const char *sig, UINT32 len, UINT8 rev) {
    memset(t, 0, 36);
    memcpy(t, sig, 4);
    put32(t + 4, len);
    t[8] = rev;
    memcpy(t + 10, "VISORT", 6);
}

static UINT8 rsdp[36], xsdt[36 + 4 * 8], facp[36], bgrt[56], bgrt2[56], bmp[54 + 2 * 12];

/* a valid set: the XSDT lists FACP, a null entry and the BGRT; the BMP is
 * 3x2 pixels, 24 bits per pixel (rows of 9 bytes padded to 12) */
static void build(void) {
    memset(rsdp, 0, sizeof rsdp);
    memcpy(rsdp, "RSD PTR ", 8);
    memcpy(rsdp + 9, "VISORT", 6);
    rsdp[15] = 2;
    put32(rsdp + 20, sizeof rsdp);
    put64(rsdp + 24, (UINT64)(UINTN)xsdt);
    fix_sum(rsdp, 20, 8);
    fix_sum(rsdp, sizeof rsdp, 32);

    header(facp, "FACP", sizeof facp, 6);
    fix_sum(facp, sizeof facp, 9);

    memset(bmp, 0, sizeof bmp);
    bmp[0] = 'B';
    bmp[1] = 'M';
    put32(bmp + 2, sizeof bmp);
    put32(bmp + 10, 54);
    put32(bmp + 14, 40);
    put32(bmp + 18, 3);
    put32(bmp + 22, 2);
    bmp[26] = 1;
    bmp[28] = 24;

    header(bgrt, "BGRT", sizeof bgrt, 1);
    bgrt[36] = 1;      /* version */
    bgrt[38] = 0x01;   /* displayed, not rotated */
    bgrt[39] = 0;      /* BMP */
    put64(bgrt + 40, (UINT64)(UINTN)bmp);
    put32(bgrt + 48, 896);
    put32(bgrt + 52, 639);
    fix_sum(bgrt, sizeof bgrt, 9);

    header(xsdt, "XSDT", 36 + 3 * 8, 1);
    put64(xsdt + 36, (UINT64)(UINTN)facp);
    put64(xsdt + 44, 0);
    put64(xsdt + 52, (UINT64)(UINTN)bgrt);
    fix_sum(xsdt, 36 + 3 * 8, 9);
}

/* the MateBook E Go's layout: a first BGRT from the static platform tables
 * (status 0x07 there: drawn rotated) and, last, the one the boot logo driver
 * installed; here the first is a copy of the second with status and offsets
 * of its own, listed between FACP and the null entry */
static void build_two(UINT8 status) {
    build();
    memcpy(bgrt2, bgrt, sizeof bgrt2);
    bgrt2[38] = status;
    put32(bgrt2 + 48, 1);
    put32(bgrt2 + 52, 2);
    fix_sum(bgrt2, sizeof bgrt2, 9);
    header(xsdt, "XSDT", sizeof xsdt, 1);
    put64(xsdt + 36, (UINT64)(UINTN)facp);
    put64(xsdt + 44, (UINT64)(UINTN)bgrt2);
    put64(xsdt + 52, 0);
    put64(xsdt + 60, (UINT64)(UINTN)bgrt);
    fix_sum(xsdt, sizeof xsdt, 9);
}

static int find(bgrt_logo_t *b) {
    memset(b, 0, sizeof *b);
    return bgrt_find(rsdp, b);
}

int main(void) {
    bgrt_logo_t b;

    build();
    CHECK(find(&b) == BGRT_OK, "a valid set is found");
    CHECK(b.image == bmp && b.size == sizeof bmp && b.x == 896 && b.y == 639,
          "image, size and offsets come from the tables");
    CHECK(b.count == 1 && b.index == 1, "one BGRT, the first used");

    build_two(0x07);
    CHECK(find(&b) == BGRT_OK && b.x == 896 && b.y == 639 && b.count == 2 && b.index == 2,
          "two BGRTs, the first drawn rotated: the second is used");
    build_two(0x01);
    CHECK(find(&b) == BGRT_OK && b.x == 896 && b.y == 639 && b.index == 2,
          "two good BGRTs: the last is used");
    build_two(0x01); bgrt2[9]++;
    CHECK(find(&b) == BGRT_OK && b.index == 2, "first BGRT with a bad checksum is passed over");
    build_two(0x01); put64(bgrt + 40, 0); fix_sum(bgrt, sizeof bgrt, 9);
    CHECK(find(&b) == BGRT_OK && b.x == 1 && b.y == 2 && b.index == 1,
          "last BGRT without an image: the first is used");
    build_two(0x07); put64(bgrt + 40, 0); fix_sum(bgrt, sizeof bgrt, 9);
    CHECK(find(&b) == BGRT_BAD_IMAGE && b.count == 2 && b.index == 0,
          "no good BGRT: the code of the last one");

    CHECK(bgrt_find(0, &b) == BGRT_NO_XSDT, "no RSDP");
    build(); rsdp[3] = 'X';
    CHECK(find(&b) == BGRT_NO_XSDT, "RSDP signature");
    build(); rsdp[15] = 0; fix_sum(rsdp, 20, 8); fix_sum(rsdp, sizeof rsdp, 32);
    CHECK(find(&b) == BGRT_NO_XSDT, "ACPI 1.0 RSDP (no XSDT)");
    build(); rsdp[32]++;
    CHECK(find(&b) == BGRT_NO_XSDT, "RSDP extended checksum");
    build(); put64(rsdp + 24, 0); fix_sum(rsdp, sizeof rsdp, 32);
    CHECK(find(&b) == BGRT_NO_XSDT, "null XSDT address");

    build(); xsdt[9]++;
    CHECK(find(&b) == BGRT_NO_XSDT, "XSDT checksum");
    build(); put32(xsdt + 4, 36 + 3 * 8 - 4); fix_sum(xsdt, 36 + 3 * 8 - 4, 9);
    CHECK(find(&b) == BGRT_NO_XSDT, "XSDT length not a whole number of entries");
    build(); put32(xsdt + 4, 44); fix_sum(xsdt, 44, 9);
    CHECK(find(&b) == BGRT_ABSENT, "XSDT without a BGRT entry");

    build(); bgrt[9]++;
    CHECK(find(&b) == BGRT_BAD_TABLE, "BGRT checksum");
    build(); bgrt[36] = 2; fix_sum(bgrt, sizeof bgrt, 9);
    CHECK(find(&b) == BGRT_BAD_TABLE, "BGRT version 2");
    build(); put32(bgrt + 4, 52); fix_sum(bgrt, 52, 9);
    CHECK(find(&b) == BGRT_BAD_TABLE, "BGRT shorter than 56 bytes");
    build(); bgrt[38] = 0x03; fix_sum(bgrt, sizeof bgrt, 9);
    CHECK(find(&b) == BGRT_UNSUPPORTED, "logo drawn rotated by 90 degrees");
    build(); bgrt[38] = 0x00; fix_sum(bgrt, sizeof bgrt, 9);
    CHECK(find(&b) == BGRT_OK, "logo not marked as displayed is still used");
    build(); bgrt[39] = 1; fix_sum(bgrt, sizeof bgrt, 9);
    CHECK(find(&b) == BGRT_UNSUPPORTED, "image type other than BMP");

    build(); put64(bgrt + 40, 0); fix_sum(bgrt, sizeof bgrt, 9);
    CHECK(find(&b) == BGRT_BAD_IMAGE, "null image address");
    build(); bmp[0] = 'P';
    CHECK(find(&b) == BGRT_BAD_IMAGE, "no BM signature");
    build(); put32(bmp + 2, 0);
    CHECK(find(&b) == BGRT_BAD_IMAGE, "BMP file size 0");
    build(); put32(bmp + 2, (64u << 20) + 1);
    CHECK(find(&b) == BGRT_BAD_IMAGE, "BMP file size over the limit");

    printf("bgrt: %d checks, %d failed\n", g_run, g_fail);
    return g_fail != 0;
}
