/* Copyright (c) 2025-2026 BlackShield LDA
 * SPDX-License-Identifier: Apache-2.0 */
/* .slr (ShieldLED recording) codec: see docs/slr-format.md. Portable C, no I/O,
 * no allocation: callers own buffers and files. */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define SLR_HEADER_SIZE      32
#define SLR_REC_HEADER_SIZE  28
#define SLR_TYPE_FRAME       1
#define SLR_TYPE_END         2
#define SLR_TYPE_PAD         3
#define SLR_CODEC_RAW        0
#define SLR_CODEC_LZ4        1
/* Largest record for n pixels: header + lz4's compress bound of n*4 bytes,
 * spelled out so this header needs no lz4 header (slr_format.c checks the
 * two agree with a _Static_assert). */
#define SLR_RECORD_MAX(n)    (SLR_REC_HEADER_SIZE + (n) * 4 + ((n) * 4) / 255 + 16)

typedef enum {
    SLR_OK = 0,
    SLR_E_SHORT,      /* not enough bytes */
    SLR_E_MAGIC,
    SLR_E_VERSION,    /* version != 1 or header_size < 32 */
    SLR_E_CRC,
    SLR_E_RANGE,      /* a field out of its bounds */
    SLR_E_DECODE,     /* invalid LZ4 block, or output not exactly num_pixels*4 */
} slr_err_t;

typedef struct {
    uint8_t  version, header_size, strips;
    bool     rgbw;
    uint16_t leds;
    uint16_t flags;
    int64_t  created_us;
    uint32_t file_id;
} slr_header_t;

typedef struct {
    uint8_t  type, codec;
    uint64_t t_us;
    uint32_t num_pixels, payload_size;
    uint32_t crc;            /* as stored */
    uint32_t file_id;        /* copied from the file header by slr_record_decode */
} slr_record_t;

uint32_t slr_crc32(uint32_t crc, const void *buf, size_t len); /* slr_crc32(0, "123456789", 9) == 0xCBF43926;
                                                                  chains: slr_crc32(slr_crc32(0,"1234",4),"56789",5) is the same */
/* CRC over file_id + rec[0..23]; continue it with slr_crc32 over the payload
 * (in chunks if needed) and compare with r->crc. slr_record_payload uses it. */
uint32_t slr_record_crc_start(const slr_record_t *r, const uint8_t rec[SLR_REC_HEADER_SIZE]);

void slr_header_encode(uint8_t strips, bool rgbw, uint16_t leds, int64_t created_us,
                       uint32_t file_id, uint8_t out[SLR_HEADER_SIZE]);
slr_err_t slr_header_decode(const uint8_t *buf, size_t len, slr_header_t *out);

/* Bytes the lz4_state of slr_frame_encode needs (lz4's state size), so
 * callers need no lz4 header. */
size_t slr_lz4_state_size(void);
/* A FRAME record (header + payload) into out. LZ4 when lz4_state is not NULL and
 * the result is strictly smaller than raw, else raw. lz4_state:
 * slr_lz4_state_size() bytes, 8-byte aligned. Returns the record's size, 0 if cap is too small or
 * num_pixels is 0. */
size_t slr_frame_encode(uint32_t file_id, uint64_t t_us, const uint8_t *pixels, uint32_t num_pixels,
                        void *lz4_state, uint8_t *out, size_t cap);
size_t slr_end_encode(uint32_t file_id, uint64_t t_us, uint8_t out[SLR_REC_HEADER_SIZE]);
/* A PAD record of 28 + payload_size bytes (payload zeroed); 0 if cap is too
 * small or payload_size > 65536. */
size_t slr_pad_encode(uint32_t file_id, uint64_t t_us, uint32_t payload_size, uint8_t *out, size_t cap);

/* Parses and bounds-checks a record header against the file header (magic, type
 * rules, num_pixels <= strips*leds, payload_size rules). Does not check the CRC. */
slr_err_t slr_record_decode(const uint8_t rec[SLR_REC_HEADER_SIZE], const slr_header_t *fh,
                            slr_record_t *out);
/* Checks the CRC over file_id + rec[0..23] + payload; for FRAME decodes into pixels
 * (exactly num_pixels*4 bytes; SLR_E_RANGE if cap is smaller). For other types
 * only the CRC: pixels may then be NULL and cap 0. */
slr_err_t slr_record_payload(const slr_record_t *r, const uint8_t rec[SLR_REC_HEADER_SIZE],
                             const uint8_t *payload, uint8_t *pixels, size_t cap);

/* Sequential reading: slr_record_decode plus the t_us order rule. Every reader
 * (slr_check, the device player) uses this, never slr_record_decode alone. */
typedef struct {
    slr_header_t h;
    uint64_t     prev_t;     /* t_us of the last accepted record */
    uint64_t     first_t;    /* t_us of the first record: playback time = t_us - first_t */
    bool         any;        /* a record was accepted since init/rewind */
} slr_reader_t;
void slr_reader_init(slr_reader_t *rd, const slr_header_t *h);
void slr_reader_rewind(slr_reader_t *rd);   /* before reading again from header_size */
slr_err_t slr_reader_next(slr_reader_t *rd, const uint8_t rec[SLR_REC_HEADER_SIZE],
                          slr_record_t *out); /* SLR_E_RANGE when t_us < prev_t or t_us >= 2^62 */
