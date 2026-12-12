/* bgrt.h - the firmware's boot logo, as the ACPI BGRT table describes it
 *
 * bgrt_find() only reads the memory it is handed, so the host test
 * (tools/test_bgrt.c, make check-bgrt) can feed it made-up tables;
 * gui_load_bgrt() (gui/gui_bgrt.c) hands it the RSDP the firmware published
 * and decodes the picture. */
#ifndef VISOR_BGRT_H
#define VISOR_BGRT_H

#ifdef BGRT_HOST_TEST
#include <stdint.h>
typedef uint8_t   UINT8;
typedef uint16_t  UINT16;
typedef uint32_t  UINT32;
typedef uint64_t  UINT64;
typedef uintptr_t UINTN;
#else
#include <efi.h>
#endif

typedef struct {
    const UINT8 *image;   /* the BMP the firmware drew */
    UINTN        size;    /* its size in bytes */
    UINT32       x, y;    /* where the firmware drew it, from the top left */
    UINT32       count;   /* BGRTs the XSDT lists */
    UINT32       index;   /* which of them (from 1) this one is */
} bgrt_logo_t;

#define BGRT_OK           0
#define BGRT_NO_XSDT     -1   /* no ACPI 2.0 RSDP, or no usable XSDT */
#define BGRT_ABSENT      -2   /* the XSDT lists no BGRT */
#define BGRT_BAD_TABLE   -3   /* BGRT length, checksum or version */
#define BGRT_UNSUPPORTED -4   /* not a BMP, or drawn rotated */
#define BGRT_BAD_IMAGE   -5   /* no usable BMP header where the table points */

/* Finds the BGRT through the ACPI 2.0 RSDP rsdp (NULL when the firmware has
 * none) and fills *out. Some firmware lists more than one (the MateBook E Go
 * has a static one from the platform tables first and the one its boot logo
 * driver installed last): the last that passes every check is used. Returns
 * BGRT_OK, or the code for the last BGRT that failed, or BGRT_NO_XSDT /
 * BGRT_ABSENT; out->count is filled in either case. */
int bgrt_find(const UINT8 *rsdp, bgrt_logo_t *out);

#endif
