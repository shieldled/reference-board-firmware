/* Copyright (c) 2025-2026 BlackShield LDA
 * SPDX-License-Identifier: Apache-2.0 */
#include "slr_format.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "lz4.h"

_Static_assert(SLR_RECORD_MAX(4096) - SLR_REC_HEADER_SIZE == LZ4_COMPRESSBOUND(4096 * 4),
               "SLR_RECORD_MAX out of step with LZ4_COMPRESSBOUND");

#define SLR_VERSION        1
#define SLR_MAX_PIXELS     (255u * 65535u)
#define SLR_MAX_UNKNOWN    65536u
#define SLR_T_LIMIT        (UINT64_C(1) << 62)

static const uint8_t HEADER_MAGIC[4] = {0x53, 0x4C, 0x52, 0x1A};
static const uint8_t REC_MAGIC[4] = {0x53, 0x52, 0x45, 0x43};

static uint16_t rd16(const uint8_t *p)
{
    return (uint16_t)(p[0] | (p[1] << 8));
}

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t rd64(const uint8_t *p)
{
    return (uint64_t)rd32(p) | ((uint64_t)rd32(p + 4) << 32);
}

static void wr16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static void wr32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static void wr64(uint8_t *p, uint64_t v)
{
    wr32(p, (uint32_t)v);
    wr32(p + 4, (uint32_t)(v >> 32));
}

uint32_t slr_crc32(uint32_t crc, const void *buf, size_t len)
{
    static const uint32_t nib[16] = {
        0x00000000, 0x1DB71064, 0x3B6E20C8, 0x26D930AC, 0x76DC4190, 0x6B6B51F4, 0x4DB26158, 0x5005713C,
        0xEDB88320, 0xF00F9344, 0xD6D6A3E8, 0xCB61B38C, 0x9B64C2B0, 0x86D3D2D4, 0xA00AE278, 0xBDBDF21C,
    };
    const uint8_t *p = (const uint8_t *)buf;
    uint32_t c = ~crc;
    for (size_t i = 0; i < len; i++) {
        c ^= p[i];
        c = (c >> 4) ^ nib[c & 15];
        c = (c >> 4) ^ nib[c & 15];
    }
    return ~c;
}

/* CRC over file_id (little-endian) then the first 24 record header bytes: the
 * one place the file_id seed lives. */
static uint32_t rec_crc_start(uint32_t file_id, const uint8_t *rec)
{
    uint8_t id[4];
    wr32(id, file_id);
    uint32_t c = slr_crc32(0, id, 4);
    return slr_crc32(c, rec, 24);
}

uint32_t slr_record_crc_start(const slr_record_t *r, const uint8_t rec[SLR_REC_HEADER_SIZE])
{
    return rec_crc_start(r->file_id, rec);
}

void slr_header_encode(uint8_t strips, bool rgbw, uint16_t leds, int64_t created_us,
                       uint32_t file_id, uint8_t out[SLR_HEADER_SIZE])
{
    memset(out, 0, SLR_HEADER_SIZE);
    memcpy(out, HEADER_MAGIC, 4);
    out[4] = SLR_VERSION;
    out[5] = SLR_HEADER_SIZE;
    out[6] = strips;
    out[7] = rgbw ? 1 : 0;
    wr16(out + 8, leds);
    wr64(out + 12, (uint64_t)created_us);
    wr32(out + 20, file_id);
    wr32(out + 28, slr_crc32(0, out, 28));
}

slr_err_t slr_header_decode(const uint8_t *buf, size_t len, slr_header_t *out)
{
    if (len < SLR_HEADER_SIZE) {
        return SLR_E_SHORT;
    }
    if (memcmp(buf, HEADER_MAGIC, 4) != 0) {
        return SLR_E_MAGIC;
    }
    if (buf[4] != SLR_VERSION || buf[5] < SLR_HEADER_SIZE) {
        return SLR_E_VERSION;
    }
    if (rd32(buf + 28) != slr_crc32(0, buf, 28)) {
        return SLR_E_CRC;
    }
    if (buf[6] == 0 || rd16(buf + 8) == 0 || buf[7] > 1) {
        return SLR_E_RANGE;
    }
    out->version = buf[4];
    out->header_size = buf[5];
    out->strips = buf[6];
    out->rgbw = buf[7] == 1;
    out->leds = rd16(buf + 8);
    out->flags = rd16(buf + 10);
    out->created_us = (int64_t)rd64(buf + 12);
    out->file_id = rd32(buf + 20);
    return SLR_OK;
}

size_t slr_lz4_state_size(void)
{
    return (size_t)LZ4_sizeofState();
}

static void rec_header(uint8_t *out, uint8_t type, uint8_t codec, uint64_t t_us,
                       uint32_t num_pixels, uint32_t payload_size)
{
    memcpy(out, REC_MAGIC, 4);
    out[4] = type;
    out[5] = codec;
    out[6] = 0;
    out[7] = 0;
    wr64(out + 8, t_us);
    wr32(out + 16, num_pixels);
    wr32(out + 20, payload_size);
}

size_t slr_frame_encode(uint32_t file_id, uint64_t t_us, const uint8_t *pixels, uint32_t num_pixels,
                        void *lz4_state, uint8_t *out, size_t cap)
{
    if (num_pixels == 0 || num_pixels > SLR_MAX_PIXELS) {
        return 0;
    }
    size_t raw = (size_t)num_pixels * 4;
    if (cap < SLR_REC_HEADER_SIZE + raw) {
        return 0;
    }
    if (lz4_state != NULL && ((uintptr_t)lz4_state & 7) != 0) {
        lz4_state = NULL;
    }
    size_t payload = raw;
    uint8_t codec = SLR_CODEC_RAW;
    if (lz4_state != NULL) {
        size_t room = cap - SLR_REC_HEADER_SIZE;
        size_t bound = (size_t)LZ4_COMPRESSBOUND((int)raw);
        int c = LZ4_compress_fast_extState(lz4_state, (const char *)pixels,
                                           (char *)(out + SLR_REC_HEADER_SIZE), (int)raw,
                                           (int)(room < bound ? room : bound), 1);
        if (c > 0 && (size_t)c < raw) {
            payload = (size_t)c;
            codec = SLR_CODEC_LZ4;
        }
    }
    if (codec == SLR_CODEC_RAW) {
        memcpy(out + SLR_REC_HEADER_SIZE, pixels, raw);
    }
    rec_header(out, SLR_TYPE_FRAME, codec, t_us, num_pixels, (uint32_t)payload);
    uint32_t c = rec_crc_start(file_id, out);
    c = slr_crc32(c, out + SLR_REC_HEADER_SIZE, payload);
    wr32(out + 24, c);
    return SLR_REC_HEADER_SIZE + payload;
}

size_t slr_end_encode(uint32_t file_id, uint64_t t_us, uint8_t out[SLR_REC_HEADER_SIZE])
{
    rec_header(out, SLR_TYPE_END, 0, t_us, 0, 0);
    wr32(out + 24, rec_crc_start(file_id, out));
    return SLR_REC_HEADER_SIZE;
}

size_t slr_pad_encode(uint32_t file_id, uint64_t t_us, uint32_t payload_size, uint8_t *out, size_t cap)
{
    if (payload_size > SLR_MAX_UNKNOWN || cap < SLR_REC_HEADER_SIZE + (size_t)payload_size) {
        return 0;
    }
    rec_header(out, SLR_TYPE_PAD, 0, t_us, 0, payload_size);
    memset(out + SLR_REC_HEADER_SIZE, 0, payload_size);
    uint32_t c = rec_crc_start(file_id, out);
    c = slr_crc32(c, out + SLR_REC_HEADER_SIZE, payload_size);
    wr32(out + 24, c);
    return SLR_REC_HEADER_SIZE + (size_t)payload_size;
}

slr_err_t slr_record_decode(const uint8_t rec[SLR_REC_HEADER_SIZE], const slr_header_t *fh,
                            slr_record_t *out)
{
    if (memcmp(rec, REC_MAGIC, 4) != 0) {
        return SLR_E_MAGIC;
    }
    slr_record_t r;
    r.type = rec[4];
    r.codec = rec[5];
    r.t_us = rd64(rec + 8);
    r.num_pixels = rd32(rec + 16);
    r.payload_size = rd32(rec + 20);
    r.crc = rd32(rec + 24);
    r.file_id = fh->file_id;
    if (r.type == SLR_TYPE_FRAME) {
        if (r.codec > SLR_CODEC_LZ4) {
            return SLR_E_RANGE;
        }
        /* bound num_pixels before any multiplication, so a hostile value cannot wrap */
        if (r.num_pixels == 0 || r.num_pixels > (uint32_t)fh->strips * fh->leds) {
            return SLR_E_RANGE;
        }
        uint32_t raw = r.num_pixels * 4;
        if (r.codec == SLR_CODEC_RAW) {
            if (r.payload_size != raw) {
                return SLR_E_RANGE;
            }
        } else if (r.payload_size == 0 || r.payload_size > (uint32_t)LZ4_COMPRESSBOUND(raw)) {
            return SLR_E_RANGE;
        }
    } else if (r.type == SLR_TYPE_END) {
        if (r.codec != 0 || r.num_pixels != 0 || r.payload_size != 0) {
            return SLR_E_RANGE;
        }
    } else if (r.payload_size > SLR_MAX_UNKNOWN) {
        return SLR_E_RANGE;
    }
    *out = r;
    return SLR_OK;
}

/* Walks an LZ4 block's sequences against the expected output size raw: false on
 * an offset of 0, a walk past the input, output past raw, or a match that starts
 * after raw - 12 or ends after raw - 5. LZ4_decompress_safe accepts offset 0 and,
 * in its two-stage shortcut, a match ending in the last 5 bytes; other decoders
 * refuse both. */
static bool lz4_walk_ok(const uint8_t *in, size_t n, size_t raw)
{
    size_t ip = 0, op = 0;
    while (true) {
        if (ip >= n) {
            return false;
        }
        uint8_t token = in[ip++];
        size_t lit = token >> 4;
        if (lit == 15) {
            uint8_t s;
            do {
                if (ip >= n) {
                    return false;
                }
                s = in[ip++];
                lit += s;
                if (lit > n) {
                    return false;
                }
            } while (s == 255);
        }
        if (lit > n - ip || lit > raw - op) {
            return false;
        }
        ip += lit;
        op += lit;
        if (ip == n) {
            return true;
        }
        if (n - ip < 2) {
            return false;
        }
        if ((in[ip] | in[ip + 1]) == 0) {
            return false;
        }
        ip += 2;
        size_t mlen = 4 + (size_t)(token & 15);
        if ((token & 15) == 15) {
            uint8_t s;
            do {
                if (ip >= n) {
                    return false;
                }
                s = in[ip++];
                mlen += s;
                if (mlen > raw) {
                    return false;
                }
            } while (s == 255);
        }
        if (op > raw || raw - op < 12 || mlen > raw - op || raw - op - mlen < 5) {
            return false;
        }
        op += mlen;
    }
}

slr_err_t slr_record_payload(const slr_record_t *r, const uint8_t rec[SLR_REC_HEADER_SIZE],
                             const uint8_t *payload, uint8_t *pixels, size_t cap)
{
    uint32_t c = rec_crc_start(r->file_id, rec);
    c = slr_crc32(c, payload, r->payload_size);
    if (c != r->crc) {
        return SLR_E_CRC;
    }
    if (r->type != SLR_TYPE_FRAME) {
        return SLR_OK;
    }
    size_t raw = (size_t)r->num_pixels * 4;
    if (cap < raw) {
        return SLR_E_RANGE;
    }
    if (r->codec == SLR_CODEC_RAW) {
        memcpy(pixels, payload, raw);
        return SLR_OK;
    }
    if (!lz4_walk_ok(payload, r->payload_size, raw)) {
        return SLR_E_DECODE;
    }
    int n = LZ4_decompress_safe((const char *)payload, (char *)pixels, (int)r->payload_size, (int)raw);
    if (n < 0 || (size_t)n != raw) {
        return SLR_E_DECODE;
    }
    return SLR_OK;
}

void slr_reader_init(slr_reader_t *rd, const slr_header_t *h)
{
    rd->h = *h;
    slr_reader_rewind(rd);
}

void slr_reader_rewind(slr_reader_t *rd)
{
    rd->prev_t = 0;
    rd->first_t = 0;
    rd->any = false;
}

slr_err_t slr_reader_next(slr_reader_t *rd, const uint8_t rec[SLR_REC_HEADER_SIZE],
                          slr_record_t *out)
{
    slr_err_t e = slr_record_decode(rec, &rd->h, out);
    if (e != SLR_OK) {
        return e;
    }
    if (out->t_us >= SLR_T_LIMIT) {
        return SLR_E_RANGE;
    }
    if (rd->any && out->t_us < rd->prev_t) {
        return SLR_E_RANGE;
    }
    if (!rd->any) {
        rd->first_t = out->t_us;
        rd->any = true;
    }
    rd->prev_t = out->t_us;
    return SLR_OK;
}
