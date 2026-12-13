// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026, TGLDmic contributors.
// Part of TGLDmic (msi-modern14-c12mo branch); see LICENSE at the repository root.
// Scatter-gather description of a DMA buffer for the HDA stream descriptors
// (task 8.6 hardware fix). Pure, <stdint.h>/<stddef.h> only: compiles in the
// kernel and on the host (tests/host_dma_sg.cpp, tests/host_lifecycle.cpp).
//
// Why: every on-demand capture session ends with the DSP powered down
// (Req 8.4), so every start boots the firmware again. The base allocated the
// 512 KiB firmware buffer physically contiguous below 4 GB
// (kIOMemoryPhysicallyContiguous -> kmem_alloc_contig, 128 pages under PFN
// 0xFFFFF). On the MSI, after some uptime, the kernel logged
// "vm_page_find_contiguous(num=128,low=1048575): found 0 pages" and the start
// failed with "FAIL DMA alloc (<4GB contiguous)". The buffers are now
// allocated page by page below 4 GB (KMA_LOMEM, no contiguity) and described
// to the controller by a multi-entry BDL, as Linux does.
//
// Behaviour followed (Linux v6.12, not copied):
//   * sound/soc/sof/intel/hda-loader.c hda_cl_prepare: the code-loader buffer
//     is SNDRV_DMA_TYPE_DEV_SG, period_bytes 0 (one period = the whole image);
//   * sound/soc/sof/pcm.c: PCM buffers are SNDRV_DMA_TYPE_DEV_SG too;
//   * sound/soc/sof/intel/hda-stream.c hda_dsp_stream_setup_bdl /
//     hda_setup_bdle: per period, one BDL entry per physically contiguous
//     chunk (snd_sgbuf_get_chunk_size), at most HDA_DSP_MAX_BDL_ENTRIES
//     (HDA_DSP_BDL_SIZE 4096 / 16 = 256) entries;
//   * sound/soc/sof/sof-utils.c snd_sof_create_page_table: one 20-bit PFN per
//     page, packed 2.5 bytes each.
// Two deliberate differences from Linux: every address stays below 4 GB (the
// page table holds 20-bit PFNs, and the base always used a 32-bit DMA spec),
// and a BDL always has at least 2 entries (HDA LVI >= 1; Linux writes LVI 0
// for a one-run loader buffer). A one-run buffer is split in two halves
// rounded down to 128 bytes, which is exactly the hardware-proven base BDL.
#pragma once
#include <stdint.h>
#include <stddef.h>

namespace DmaSg {

constexpr uint64_t kPageBytes = 4096;
constexpr uint64_t kAddrLimit = 1ull << 32;   // no byte at or above 4 GB
constexpr uint32_t kAlign = 128;              // HDA: BDL base and each buffer start 128-byte aligned
constexpr uint32_t kEntryBytes = 16;          // address lo/hi, length, IOC
constexpr uint32_t kMaxEntries = 256;         // LVI is 8 bits; Linux HDA_DSP_MAX_BDL_ENTRIES
constexpr uint32_t kMinEntries = 2;           // HDA: LVI >= 1
constexpr uint32_t kBdlBytes = kMaxEntries * kEntryBytes;
constexpr uint32_t kMaxSegments = kMaxEntries;   // a segment list never needs more entries than the BDL

struct Segment { uint64_t addr; uint64_t len; };
struct Bdle { uint32_t lo, hi, len, ioc; };
static_assert(sizeof(Bdle) == kEntryBytes, "HDA BDL entry is 16 bytes");
static_assert(kBdlBytes == kPageBytes, "a full BDL fits one page");

// Bus segments of one buffer, in buffer order. Storage is the caller's.
struct List {
    Segment *seg;
    uint32_t cap;
    uint32_t count;
    uint64_t total;
};

enum class Error : uint8_t {
    None,
    Empty,           // no bytes, no storage, or a zero-length segment/entry
    Full,            // more discontiguous segments than the list may hold
    Short,           // the segments (or entries) do not cover exactly the requested bytes
    Above4G,         // a byte at or above 4 GB
    Misaligned,      // an entry start not 128-byte aligned, a non-final length not a multiple of 128,
                     // or (page table) a page not page-aligned
    TooManyEntries,  // more than kMaxEntries BDL entries (or fewer than kMinEntries)
    BadPeriod,       // period not a multiple of 128 bytes
    TooLarge,        // more than the 32-bit CBL can describe, or page table storage too small
};

constexpr const char *errorText(Error e) {
    switch (e) {
        case Error::None: return "ok";
        case Error::Empty: return "empty buffer or zero-length segment";
        case Error::Full: return "too many discontiguous segments";
        case Error::Short: return "segments do not cover the buffer";
        case Error::Above4G: return "segment at or above 4 GB";
        case Error::Misaligned: return "BDL entry not 128-byte aligned";
        case Error::TooManyEntries: return "BDL entry count outside 2..256";
        case Error::BadPeriod: return "period not a multiple of 128 bytes";
        case Error::TooLarge: return "buffer larger than the descriptor can hold";
    }
    return "?";
}

inline void reset(List &l) { l.count = 0; l.total = 0; }

// Append one bus segment. A segment that starts where the previous one ends
// is merged into it (one contiguous run, as snd_sgbuf_get_chunk_size reports).
inline Error append(List &l, uint64_t addr, uint64_t len) {
    if (!l.seg || !len) return Error::Empty;
    if (addr >= kAddrLimit || len > kAddrLimit - addr) return Error::Above4G;
    if (l.count && l.seg[l.count - 1].addr + l.seg[l.count - 1].len == addr) {
        l.seg[l.count - 1].len += len;
        l.total += len;
        return Error::None;
    }
    if (l.count >= l.cap) return Error::Full;
    l.seg[l.count++] = Segment{addr, len};
    l.total += len;
    return Error::None;
}

// Bus address of buffer byte `off`.
inline bool addrAt(const List &l, uint64_t off, uint64_t &addr) {
    for (uint32_t i = 0; l.seg && i < l.count; i++) {
        if (off < l.seg[i].len) { addr = l.seg[i].addr + off; return true; }
        off -= l.seg[i].len;
    }
    return false;
}

constexpr uint64_t entryAddr(const Bdle &b) { return (uint64_t(b.hi) << 32) | b.lo; }
constexpr Bdle entry(uint64_t addr, uint32_t len) {
    return Bdle{uint32_t(addr), uint32_t(addr >> 32), len, 0};
}

// HDA BDL rules for a built list of `n` entries describing `bytes` bytes:
// 2..256 entries, every entry non-empty, starting on a 128-byte boundary,
// every non-final length a multiple of 128, no byte at or above 4 GB (so no
// entry crosses the 4 GB limit), lengths summing to `bytes`. IOC is never set
// (positions are polled; the stream interrupts belong to AppleHDA).
inline Error check(const Bdle *b, uint32_t n, uint64_t bytes) {
    if (!b) return Error::Empty;
    if (n < kMinEntries || n > kMaxEntries) return Error::TooManyEntries;
    uint64_t sum = 0;
    for (uint32_t i = 0; i < n; i++) {
        const uint64_t a = entryAddr(b[i]), len = b[i].len;
        if (!len) return Error::Empty;
        if (a % kAlign || (i + 1 < n && len % kAlign)) return Error::Misaligned;
        if (a >= kAddrLimit || len > kAddrLimit - a) return Error::Above4G;
        if (b[i].ioc) return Error::Misaligned;
        sum += len;
    }
    return sum == bytes ? Error::None : Error::Short;
}

struct Built { Error error; uint32_t entries; };

// Build the BDL for buffer bytes [0, bytes) into `out` (room for maxEntries,
// at most kMaxEntries). periodBytes 0 = one period (the code loader);
// otherwise an entry never spans a period boundary (the capture ring, so a
// contiguous ring gives exactly one entry per period, as the base did).
inline Built build(const List &l, uint64_t bytes, uint32_t periodBytes, Bdle *out, uint32_t maxEntries) {
    if (!out || !l.seg || !bytes || !l.count) return Built{Error::Empty, 0};
    if (bytes > 0xFFFFFFFFull) return Built{Error::TooLarge, 0};
    if (periodBytes % kAlign) return Built{Error::BadPeriod, 0};
    if (l.total < bytes) return Built{Error::Short, 0};
    if (maxEntries > kMaxEntries) maxEntries = kMaxEntries;
    const uint64_t period = periodBytes ? periodBytes : bytes;
    uint32_t n = 0, si = 0;
    uint64_t off = 0, inSeg = 0;
    while (off < bytes) {
        while (si < l.count && inSeg == l.seg[si].len) { si++; inSeg = 0; }
        if (si == l.count) return Built{Error::Short, 0};
        const uint64_t periodEnd = (off / period + 1) * period;
        uint64_t chunk = (periodEnd < bytes ? periodEnd : bytes) - off;
        if (chunk > l.seg[si].len - inSeg) chunk = l.seg[si].len - inSeg;
        if (n >= maxEntries) return Built{Error::TooManyEntries, 0};
        out[n++] = entry(l.seg[si].addr + inSeg, uint32_t(chunk));
        off += chunk;
        inSeg += chunk;
    }
    if (n == 1) {
        // HDA LVI >= 1: two halves of the one run, the first rounded down to
        // 128 bytes (the base's loader BDL, hardware-proven on the MSI).
        const uint32_t half = (out[0].len / 2) & ~(kAlign - 1);
        if (!half || maxEntries < kMinEntries) return Built{Error::TooManyEntries, 0};
        out[1] = entry(entryAddr(out[0]) + half, out[0].len - half);
        out[0].len = half;
        n = 2;
    }
    const Error e = check(out, n, bytes);
    return Built{e, e == Error::None ? n : 0};
}

// SOF IPC3 page table for buffer bytes [0, bytes): one 20-bit PFN per page,
// packed 2.5 bytes each (snd_sof_create_page_table). Every page must be
// page-aligned and below 4 GB. Each even entry writes its 4 bytes whole; each
// odd entry keeps the low nibble the even entry before it wrote.
inline Error pageTable(const List &l, uint64_t bytes, uint8_t *pt, size_t ptBytes) {
    if (!pt || !bytes) return Error::Empty;
    const uint64_t pages = (bytes + kPageBytes - 1) / kPageBytes;
    if (((5 * (pages - 1)) >> 1) + 4 > ptBytes) return Error::TooLarge;
    for (uint64_t i = 0; i < pages; i++) {
        uint64_t a = 0;
        if (!addrAt(l, i * kPageBytes, a)) return Error::Short;
        if (a % kPageBytes) return Error::Misaligned;
        if (a >= kAddrLimit) return Error::Above4G;
        const uint32_t pfn = uint32_t(a >> 12);
        uint8_t *p = pt + ((5 * i) >> 1);
        const uint32_t v = (i & 1) ? ((p[0] & 0xFu) | (pfn << 4)) : pfn;
        p[0] = uint8_t(v); p[1] = uint8_t(v >> 8); p[2] = uint8_t(v >> 16); p[3] = uint8_t(v >> 24);
    }
    return Error::None;
}

// True if every segment starts on a page and is a whole number of pages
// (what IOBufferMemoryDescriptor gives for a page-rounded buffer).
inline bool pageAligned(const List &l) {
    for (uint32_t i = 0; l.seg && i < l.count; i++)
        if (l.seg[i].addr % kPageBytes || l.seg[i].len % kPageBytes) return false;
    return l.seg && l.count;
}

// Worst-case BDL entry count for `bytes` in `period` periods over fully
// discontiguous pages: one entry per page, plus one per period boundary that
// falls inside a page. Used to size the segment lists statically.
constexpr uint64_t worstEntries(uint64_t bytes, uint64_t period) {
    return (bytes + kPageBytes - 1) / kPageBytes +
           ((period && period % kPageBytes) ? (bytes + period - 1) / period : 0);
}

}  // namespace DmaSg
