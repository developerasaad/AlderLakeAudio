// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026, TGLDmic contributors.
// Part of TGLDmic (msi-modern14-c12mo branch); see LICENSE at the repository root.
// SHA-256 (FIPS 180-4), self-contained for the TGLDmic kext firmware integrity
// check (task 8.4, Requirements 7.6/7.7/7.8). IOKit has no libcrypto, so the
// DMIC_Driver embeds this small digest routine to verify the SOF firmware image
// SHA-256 against the hash pinned in the selected hardware profile before any
// DSP/HDA write.
//
// Clean-room implementation of the published FIPS 180-4 algorithm (no third-
// party source copied). Dependency-free: it uses only <stdint.h>/<stddef.h> and
// its own byte loops (no memcpy/memset), so it compiles unchanged both in the
// kernel (-mkernel -fapple-kext -fno-builtin) and in a host unit test. No heap,
// no locks, no I/O; operates entirely on caller-provided buffers.
#pragma once
#include <stdint.h>
#include <stddef.h>

namespace Sha256 {

struct Ctx {
    uint32_t state[8];
    uint64_t bitlen;
    uint8_t  buf[64];
    uint32_t buflen;
};

inline uint32_t rotr(uint32_t x, uint32_t n) { return (x >> n) | (x << (32 - n)); }

inline void transform(Ctx &c, const uint8_t *p) {
    static const uint32_t k[64] = {
        0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
        0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
        0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
        0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
        0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
        0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
        0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
        0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
    };
    uint32_t w[64];
    for (uint32_t i = 0; i < 16; i++)
        w[i] = (uint32_t(p[i * 4]) << 24) | (uint32_t(p[i * 4 + 1]) << 16) |
               (uint32_t(p[i * 4 + 2]) << 8) | uint32_t(p[i * 4 + 3]);
    for (uint32_t i = 16; i < 64; i++) {
        uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = c.state[0], b = c.state[1], cc = c.state[2], d = c.state[3];
    uint32_t e = c.state[4], f = c.state[5], g = c.state[6], h = c.state[7];
    for (uint32_t i = 0; i < 64; i++) {
        uint32_t S1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
        uint32_t ch = (e & f) ^ (~e & g);
        uint32_t t1 = h + S1 + ch + k[i] + w[i];
        uint32_t S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
        uint32_t maj = (a & b) ^ (a & cc) ^ (b & cc);
        uint32_t t2 = S0 + maj;
        h = g; g = f; f = e; e = d + t1; d = cc; cc = b; b = a; a = t1 + t2;
    }
    c.state[0] += a; c.state[1] += b; c.state[2] += cc; c.state[3] += d;
    c.state[4] += e; c.state[5] += f; c.state[6] += g; c.state[7] += h;
}

inline void init(Ctx &c) {
    c.state[0] = 0x6a09e667; c.state[1] = 0xbb67ae85; c.state[2] = 0x3c6ef372; c.state[3] = 0xa54ff53a;
    c.state[4] = 0x510e527f; c.state[5] = 0x9b05688c; c.state[6] = 0x1f83d9ab; c.state[7] = 0x5be0cd19;
    c.bitlen = 0;
    c.buflen = 0;
}

inline void update(Ctx &c, const uint8_t *data, size_t len) {
    for (size_t i = 0; i < len; i++) {
        c.buf[c.buflen++] = data[i];
        if (c.buflen == 64) {
            transform(c, c.buf);
            c.bitlen += 512;
            c.buflen = 0;
        }
    }
}

inline void final(Ctx &c, uint8_t out[32]) {
    uint64_t total = c.bitlen + uint64_t(c.buflen) * 8;
    uint32_t i = c.buflen;
    c.buf[i++] = 0x80;
    if (i > 56) {
        while (i < 64) c.buf[i++] = 0;
        transform(c, c.buf);
        i = 0;
    }
    while (i < 56) c.buf[i++] = 0;
    for (int s = 7; s >= 0; s--) c.buf[i++] = uint8_t(total >> (s * 8));
    transform(c, c.buf);
    for (uint32_t j = 0; j < 8; j++) {
        out[j * 4]     = uint8_t(c.state[j] >> 24);
        out[j * 4 + 1] = uint8_t(c.state[j] >> 16);
        out[j * 4 + 2] = uint8_t(c.state[j] >> 8);
        out[j * 4 + 3] = uint8_t(c.state[j]);
    }
}

// One-shot convenience wrapper: digest `len` bytes of `data` into out[32].
inline void hash(const uint8_t *data, size_t len, uint8_t out[32]) {
    Ctx c;
    init(c);
    update(c, data, len);
    final(c, out);
}

// Format a 32-byte digest as 64 lowercase hex chars + NUL (out must be >= 65).
inline void toHex(const uint8_t digest[32], char out[65]) {
    static const char hex[] = "0123456789abcdef";
    for (uint32_t i = 0; i < 32; i++) {
        out[i * 2]     = hex[(digest[i] >> 4) & 0xF];
        out[i * 2 + 1] = hex[digest[i] & 0xF];
    }
    out[64] = '\0';
}

// Case-insensitive compare of a digest against a 64-char lowercase/uppercase hex
// string. Returns false if `expectedHex` is null or not exactly 64 hex chars.
inline bool equalsHex(const uint8_t digest[32], const char *expectedHex) {
    if (!expectedHex) return false;
    char got[65];
    toHex(digest, got);
    for (uint32_t i = 0; i < 64; i++) {
        char e = expectedHex[i];
        if (e >= 'A' && e <= 'F') e = char(e - 'A' + 'a');   // normalize to lowercase
        if (e != got[i]) return false;                        // also catches a short string (NUL != hex)
    }
    return expectedHex[64] == '\0';
}

} // namespace Sha256
