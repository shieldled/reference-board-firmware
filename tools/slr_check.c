/* Copyright (c) 2025-2026 BlackShield LDA
 * SPDX-License-Identifier: Apache-2.0 */
/* Host harness for components/slr, driven by tools/test_slr.py.
 *   slr_check write <out> <strips> <leds> <rgbw 0|1> <frames> [lz4 0|1] [pad <k>]
 *   slr_check read <in>
 *   slr_check selftest */
#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lz4.h"
#include "slr_format.h"

#define FILE_ID 0x11223344u

static const uint8_t GOLDEN[128] = {
    0x53, 0x4c, 0x52, 0x1a, 0x01, 0x20, 0x04, 0x00, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x44, 0x33, 0x22, 0x11, 0x00, 0x00, 0x00, 0x00, 0xd0, 0xf0, 0x41, 0x5c,
    0x53, 0x52, 0x45, 0x43, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x01, 0x00, 0x00, 0x00, 0x04, 0x00, 0x00, 0x00, 0xdb, 0xac, 0x94, 0x47, 0x01, 0x02, 0x03, 0x00,
    0x53, 0x52, 0x45, 0x43, 0x01, 0x00, 0x00, 0x00, 0x40, 0x9c, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x02, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0x1b, 0x03, 0x82, 0x88, 0xff, 0x00, 0x00, 0x00,
    0x00, 0x00, 0xff, 0x10, 0x53, 0x52, 0x45, 0x43, 0x02, 0x00, 0x00, 0x00, 0x40, 0x9c, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x19, 0x65, 0xcd, 0x90,
};

static const char *err_name(slr_err_t e)
{
    static const char *const names[] = {"SLR_OK", "SLR_E_SHORT", "SLR_E_MAGIC", "SLR_E_VERSION",
                                        "SLR_E_CRC", "SLR_E_RANGE", "SLR_E_DECODE"};
    return names[e];
}

static void die(const char *msg)
{
    fprintf(stderr, "slr_check: %s\n", msg);
    exit(1);
}

static void *xmalloc(size_t n)
{
    void *p = malloc(n ? n : 1);
    if (p == NULL) {
        die("out of memory");
    }
    return p;
}

/* ---- write ---- */

static void put(FILE *f, const uint8_t *p, size_t n, size_t *size)
{
    if (fwrite(p, 1, n, f) != n) {
        die("write failed");
    }
    *size += n;
}

static int cmd_write(int argc, char **argv)
{
    if (argc < 7) {
        die("usage: write <out> <strips> <leds> <rgbw> <frames> [lz4] [pad k]");
    }
    unsigned strips = (unsigned)atoi(argv[3]), leds = (unsigned)atoi(argv[4]);
    bool rgbw = atoi(argv[5]) != 0;
    unsigned frames = (unsigned)atoi(argv[6]);
    bool lz4 = argc > 7 ? atoi(argv[7]) != 0 : true;
    unsigned pad = (argc > 9 && strcmp(argv[8], "pad") == 0) ? (unsigned)atoi(argv[9]) : 0;
    uint32_t npx = strips * leds;

    uint8_t *pix = xmalloc((size_t)npx * 4);
    size_t cap = SLR_RECORD_MAX((size_t)npx);
    if (cap < SLR_REC_HEADER_SIZE + 540) {
        cap = SLR_REC_HEADER_SIZE + 540;
    }
    uint8_t *rec = xmalloc(cap);
    void *state = lz4 ? xmalloc(slr_lz4_state_size()) : NULL;
    FILE *f = fopen(argv[2], "wb");
    if (f == NULL) {
        die("cannot open output");
    }
    size_t size = 0;
    uint8_t hdr[SLR_HEADER_SIZE];
    slr_header_encode((uint8_t)strips, rgbw, (uint16_t)leds, 0, FILE_ID, hdr);
    put(f, hdr, sizeof hdr, &size);
    uint64_t t = 0;
    for (unsigned k = 0; k < frames; k++) {
        t = (uint64_t)k * 33333;
        for (uint32_t i = 0; i < npx; i++) {
            pix[4 * i] = (uint8_t)(k + i);
            pix[4 * i + 1] = (uint8_t)(k * 3 + i);
            pix[4 * i + 2] = (uint8_t)(k * 7);
            pix[4 * i + 3] = 0;
        }
        size_t n = slr_frame_encode(FILE_ID, t, pix, npx, state, rec, SLR_RECORD_MAX((size_t)npx));
        if (n == 0) {
            die("frame encode failed");
        }
        put(f, rec, n, &size);
        if (pad != 0 && (k + 1) % pad == 0) {
            size_t gap = (512 - size % 512) % 512;
            if (gap > 0 && gap < SLR_REC_HEADER_SIZE) {
                gap += 512;
            }
            if (gap > 0) {
                size_t pn = slr_pad_encode(FILE_ID, t, (uint32_t)(gap - SLR_REC_HEADER_SIZE), rec, cap);
                if (pn != gap) {
                    die("pad encode failed");
                }
                put(f, rec, pn, &size);
            }
        }
    }
    uint8_t end[SLR_REC_HEADER_SIZE];
    slr_end_encode(FILE_ID, t, end);
    put(f, end, sizeof end, &size);
    if (fclose(f) != 0) {
        die("close failed");
    }
    free(pix);
    free(rec);
    free(state);
    return 0;
}

/* ---- read ---- */

static int cmd_read(int argc, char **argv)
{
    if (argc < 3) {
        die("usage: read <in>");
    }
    FILE *f = fopen(argv[2], "rb");
    if (f == NULL) {
        die("cannot open input");
    }
    fseek(f, 0, SEEK_END);
    long fsize = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t hb[SLR_HEADER_SIZE];
    size_t got = fread(hb, 1, sizeof hb, f);
    slr_header_t h;
    slr_err_t e = slr_header_decode(hb, got, &h);
    if (e != SLR_OK) {
        printf("header=%s\n", err_name(e));
        return 1;
    }

    unsigned frames = 0, lz4 = 0, skipped = 0;
    uint32_t pcrc = 0;
    const char *end = "clean";
    long bad = -1;
    slr_err_t err = SLR_OK;
    long off = h.header_size;

    if (fsize < off) {
        end = "truncated";
        bad = off;
        err = SLR_E_SHORT;
    } else {
        fseek(f, off, SEEK_SET);
        slr_reader_t rd;
        slr_reader_init(&rd, &h);
        for (;;) {
            uint8_t rec[SLR_REC_HEADER_SIZE];
            size_t n = fread(rec, 1, sizeof rec, f);
            if (n == 0) {
                break;
            }
            slr_record_t r;
            if (n < sizeof rec) {
                e = SLR_E_SHORT;
            } else {
                e = slr_reader_next(&rd, rec, &r);
            }
            if (e != SLR_OK) {
                end = "truncated";
                bad = off;
                err = e;
                break;
            }
            if (r.type == SLR_TYPE_FRAME) {
                uint8_t *pl = xmalloc(r.payload_size);
                uint8_t *px = xmalloc((size_t)r.num_pixels * 4);
                if (fread(pl, 1, r.payload_size, f) != r.payload_size) {
                    e = SLR_E_SHORT;
                } else {
                    e = slr_record_payload(&r, rec, pl, px, (size_t)r.num_pixels * 4);
                }
                if (e == SLR_OK) {
                    pcrc = slr_crc32(pcrc, px, (size_t)r.num_pixels * 4);
                    frames++;
                    if (r.codec == SLR_CODEC_LZ4) {
                        lz4++;
                    }
                }
                free(pl);
                free(px);
            } else if (r.type == SLR_TYPE_END) {
                e = slr_record_payload(&r, rec, NULL, NULL, 0);
            } else {
                uint32_t c = slr_record_crc_start(&r, rec);
                uint32_t left = r.payload_size;
                e = SLR_OK;
                while (left > 0) {
                    uint8_t chunk[7];
                    size_t want = left < sizeof chunk ? left : sizeof chunk;
                    if (fread(chunk, 1, want, f) != want) {
                        e = SLR_E_SHORT;
                        break;
                    }
                    c = slr_crc32(c, chunk, want);
                    left -= (uint32_t)want;
                }
                if (e == SLR_OK && c != r.crc) {
                    e = SLR_E_CRC;
                }
                if (e == SLR_OK) {
                    skipped++;
                }
            }
            if (e != SLR_OK) {
                end = "truncated";
                bad = off;
                err = e;
                break;
            }
            if (r.type == SLR_TYPE_END) {
                end = "complete";
                break;
            }
            off += SLR_REC_HEADER_SIZE + (long)r.payload_size;
        }
    }
    char badbuf[24];
    if (bad < 0) {
        strcpy(badbuf, "-");
    } else {
        snprintf(badbuf, sizeof badbuf, "%ld", bad);
    }
    printf("frames=%u end=%s bad_offset=%s lz4=%u skipped=%u crc=%08" PRIx32 " err=%s\n", frames, end,
           badbuf, lz4, skipped, pcrc, err == SLR_OK ? "-" : err_name(err));
    fclose(f);
    return 0;
}

/* ---- selftest ---- */

#define CHECK(cond)                                                                 \
    do {                                                                            \
        if (!(cond)) {                                                              \
            fprintf(stderr, "selftest failed: line %d: %s\n", __LINE__, #cond);     \
            exit(1);                                                                \
        }                                                                           \
    } while (0)

typedef struct {
    unsigned frames;
    bool clean, complete;
    size_t bad;
    slr_err_t err;
} mem_result_t;

/* The end-of-data rules over a buffer in memory. */
static slr_err_t mem_read(const uint8_t *buf, size_t len, mem_result_t *res)
{
    slr_header_t h;
    slr_err_t e = slr_header_decode(buf, len, &h);
    memset(res, 0, sizeof *res);
    if (e != SLR_OK) {
        return e;
    }
    size_t off = h.header_size;
    if (len < off) {
        res->bad = off;
        res->err = SLR_E_SHORT;
        return SLR_OK;
    }
    slr_reader_t rd;
    slr_reader_init(&rd, &h);
    uint8_t px[1024];
    for (;;) {
        if (off == len) {
            res->clean = true;
            return SLR_OK;
        }
        slr_record_t r;
        e = len - off < SLR_REC_HEADER_SIZE ? SLR_E_SHORT : slr_reader_next(&rd, buf + off, &r);
        if (e == SLR_OK && len - off - SLR_REC_HEADER_SIZE < r.payload_size) {
            e = SLR_E_SHORT;
        }
        if (e == SLR_OK) {
            e = slr_record_payload(&r, buf + off, buf + off + SLR_REC_HEADER_SIZE, px, sizeof px);
        }
        if (e != SLR_OK) {
            res->bad = off;
            res->err = e;
            return SLR_OK;
        }
        if (r.type == SLR_TYPE_FRAME) {
            res->frames++;
        } else if (r.type == SLR_TYPE_END) {
            res->complete = true;
            return SLR_OK;
        }
        off += SLR_REC_HEADER_SIZE + r.payload_size;
    }
}

static int cmd_selftest(void)
{
    CHECK(slr_crc32(0, "123456789", 9) == 0xCBF43926u);
    CHECK(slr_crc32(slr_crc32(0, "1234", 4), "56789", 5) == 0xCBF43926u);

    /* golden content, encoded raw-only and with a real LZ4 state, against the embedded bytes */
    CHECK(slr_lz4_state_size() == (size_t)LZ4_sizeofState());
    void *state = xmalloc(slr_lz4_state_size() + 16);
    const uint8_t p1[4] = {1, 2, 3, 0};
    const uint8_t p2[8] = {0xff, 0, 0, 0, 0, 0, 0xff, 0x10};
    for (int use = 0; use < 2; use++) {
        uint8_t out[128], tmp[SLR_RECORD_MAX(2)];
        slr_header_encode(4, false, 2, 0, FILE_ID, out);
        size_t n = slr_frame_encode(FILE_ID, 0, p1, 1, use ? state : NULL, tmp, SLR_RECORD_MAX(1));
        CHECK(n == 32);
        memcpy(out + 32, tmp, n);
        n = slr_frame_encode(FILE_ID, 40000, p2, 2, use ? state : NULL, tmp, SLR_RECORD_MAX(2));
        CHECK(n == 36);
        memcpy(out + 64, tmp, n);
        CHECK(slr_end_encode(FILE_ID, 40000, out + 100) == 28);
        CHECK(memcmp(out, GOLDEN, 128) == 0);
    }

    /* cap too small */
    {
        uint8_t buf[SLR_RECORD_MAX(2)];
        CHECK(slr_frame_encode(FILE_ID, 0, p1, 1, NULL, buf, 27) == 0);
        CHECK(slr_frame_encode(FILE_ID, 0, p2, 2, NULL, buf, 28 + 4 * 2 - 1) == 0);
        CHECK(slr_frame_encode(FILE_ID, 0, p2, 0, NULL, buf, sizeof buf) == 0);
    }

    slr_header_t gh;
    CHECK(slr_header_decode(GOLDEN, 128, &gh) == SLR_OK);
    CHECK(gh.strips == 4 && !gh.rgbw && gh.leds == 2 && gh.file_id == FILE_ID);

    /* PAD: encode, t_us equal to the previous record's, CRC */
    {
        static uint8_t big[70000];
        uint8_t fr[SLR_RECORD_MAX(2)];
        uint8_t pad[128];
        CHECK(slr_pad_encode(FILE_ID, 5000, 100, pad, 128) == 128);
        CHECK(slr_pad_encode(FILE_ID, 5000, 100, pad, 127) == 0);
        CHECK(slr_pad_encode(FILE_ID, 5000, 65537, big, sizeof big) == 0);
        CHECK(slr_pad_encode(FILE_ID, 5000, 65536, big, sizeof big) == 65536 + 28);
        slr_reader_t rd;
        slr_record_t r;
        slr_reader_init(&rd, &gh);
        CHECK(slr_frame_encode(FILE_ID, 5000, p2, 2, NULL, fr, sizeof fr) == 36);
        CHECK(slr_reader_next(&rd, fr, &r) == SLR_OK);
        CHECK(slr_reader_next(&rd, pad, &r) == SLR_OK);
        CHECK(r.type == SLR_TYPE_PAD && r.t_us == 5000);
        CHECK(slr_record_payload(&r, pad, pad + 28, NULL, 0) == SLR_OK);
        pad[40] ^= 1;
        CHECK(slr_record_payload(&r, pad, pad + 28, NULL, 0) == SLR_E_CRC);
    }

    /* a misaligned LZ4 state is not used */
    {
        enum { N = 4096 };
        static uint8_t zeros[N * 4];
        static uint8_t out[SLR_RECORD_MAX(N)];
        uintptr_t a = ((uintptr_t)state + 7) & ~(uintptr_t)7;
        CHECK(slr_frame_encode(FILE_ID, 0, zeros, N, (void *)a, out, sizeof out) < 28 + 4 * N);
        CHECK(out[5] == SLR_CODEC_LZ4);
        CHECK(slr_frame_encode(FILE_ID, 0, zeros, N, (void *)(a + 1), out, sizeof out) == 28 + 4 * N);
        CHECK(out[5] == SLR_CODEC_RAW);
    }

    /* rewind */
    {
        slr_reader_t rd;
        slr_record_t r;
        slr_reader_init(&rd, &gh);
        CHECK(slr_reader_next(&rd, GOLDEN + 32, &r) == SLR_OK);
        CHECK(slr_reader_next(&rd, GOLDEN + 64, &r) == SLR_OK);
        CHECK(slr_reader_next(&rd, GOLDEN + 100, &r) == SLR_OK && r.type == SLR_TYPE_END);
        CHECK(slr_reader_next(&rd, GOLDEN + 32, &r) == SLR_E_RANGE);
        slr_reader_rewind(&rd);
        CHECK(slr_reader_next(&rd, GOLDEN + 32, &r) == SLR_OK && r.t_us == 0);
        CHECK(rd.first_t == 0 && rd.any);
    }

    /* END with a flipped CRC byte; a record from another file; a too-small pixel buffer */
    {
        uint8_t end[28], fr[SLR_RECORD_MAX(2)], px[8];
        slr_record_t r;
        memcpy(end, GOLDEN + 100, 28);
        CHECK(slr_record_decode(end, &gh, &r) == SLR_OK);
        CHECK(slr_record_payload(&r, end, NULL, NULL, 0) == SLR_OK);
        end[24] ^= 1;
        CHECK(slr_record_decode(end, &gh, &r) == SLR_OK);
        CHECK(slr_record_payload(&r, end, NULL, NULL, 0) == SLR_E_CRC);

        CHECK(slr_frame_encode(0x11223345u, 40000, p2, 2, NULL, fr, sizeof fr) == 36);
        CHECK(slr_record_decode(fr, &gh, &r) == SLR_OK);
        CHECK(slr_record_payload(&r, fr, fr + 28, px, sizeof px) == SLR_E_CRC);

        CHECK(slr_record_decode(GOLDEN + 64, &gh, &r) == SLR_OK);
        CHECK(slr_record_payload(&r, GOLDEN + 64, GOLDEN + 92, px, sizeof px) == SLR_OK);
        CHECK(memcmp(px, p2, 8) == 0);
        CHECK(slr_record_payload(&r, GOLDEN + 64, GOLDEN + 92, px, sizeof px - 1) == SLR_E_RANGE);
    }

    /* a hostile num_pixels cannot wrap num_pixels*4 */
    {
        uint8_t rec[28];
        slr_record_t r;
        memcpy(rec, GOLDEN + 32, 28);
        rec[16] = 0x01;
        rec[17] = 0;
        rec[18] = 0;
        rec[19] = 0x40;
        rec[20] = 4;
        CHECK(slr_record_decode(rec, &gh, &r) == SLR_E_RANGE);
    }

    /* every cut of the golden file */
    for (size_t len = 32; len < 128; len++) {
        mem_result_t res;
        CHECK(mem_read(GOLDEN, len, &res) == SLR_OK);
        bool clean = len == 32 || len == 64 || len == 100;
        CHECK(res.clean == clean);
        CHECK(!res.complete);
        CHECK(res.frames == (unsigned)((len >= 64) + (len >= 100)));
        if (!clean) {
            CHECK(res.err == SLR_E_SHORT);
            CHECK(res.bad == (len < 64 ? 32u : len < 100 ? 64u : 100u));
        }
    }
    {
        mem_result_t res;
        CHECK(mem_read(GOLDEN, 128, &res) == SLR_OK && res.complete && res.frames == 2);
    }

    free(state);
    printf("selftest ok\n");
    return 0;
}

int main(int argc, char **argv)
{
    if (argc >= 2 && strcmp(argv[1], "write") == 0) {
        return cmd_write(argc, argv);
    }
    if (argc >= 2 && strcmp(argv[1], "read") == 0) {
        return cmd_read(argc, argv);
    }
    if (argc >= 2 && strcmp(argv[1], "selftest") == 0) {
        return cmd_selftest();
    }
    fprintf(stderr, "usage: slr_check write|read|selftest ...\n");
    return 2;
}
