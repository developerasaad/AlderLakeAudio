// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026, TGLDmic contributors.
// Part of TGLDmic (msi-modern14-c12mo branch); see LICENSE at the repository root.
// Host test for the scatter-gather BDL and page-table builder (DmaSg.hpp,
// task 8.6 hardware fix): the code loader's firmware BDL and the capture
// ring's BDL and SOF page table, built from page segments below 4 GB as Linux
// v6.12 does (hda-loader.c hda_cl_prepare: SNDRV_DMA_TYPE_DEV_SG;
// hda-stream.c hda_setup_bdle; sof-utils.c snd_sof_create_page_table).
// Checks: segment/entry count bounds (2..256), total length equals the
// firmware size, 128-byte alignment of every entry (HDA BDL rule), every
// address below 4 GB and no entry crossing it, plus randomized segment layouts.
//   c++ -std=c++17 -Wall -Wextra -Werror -Ikext/TGLDmic tests/host_dma_sg.cpp -o /tmp/host_dma_sg
#include "DmaSg.hpp"
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>
#ifdef NDEBUG
#error "host_dma_sg relies on assert(); build without NDEBUG"
#endif
using namespace DmaSg;

namespace {

constexpr uint64_t kFwBytes = 525056 - 768;   // sof-adl.ri payload after the extended manifest
constexpr uint64_t kRing = 0x10000, kPeriod = 0x4000;
static_assert(kFwBytes == 128 * kPageBytes, "sof-adl.ri payload is 128 pages");

struct Store {
    std::vector<Segment> seg;
    List l;
    explicit Store(uint32_t cap) : seg(cap), l{seg.data(), cap, 0, 0} {}
};

// Every rule a built BDL must meet, checked independently of DmaSg::check.
void verify(const List &l, const Bdle *b, uint32_t n, uint64_t bytes, uint64_t period) {
    assert(n >= 2 && n <= 256);
    uint64_t off = 0;
    for (uint32_t i = 0; i < n; i++) {
        const uint64_t a = entryAddr(b[i]), len = b[i].len;
        assert(len > 0);
        assert(a % 128 == 0);                                   // HDA: buffer start 128-byte aligned
        if (i + 1 < n) assert(len % 128 == 0);                  // so the next entry stays aligned
        assert(a < kAddrLimit && a + len <= kAddrLimit);        // below 4 GB, no entry crosses it
        assert(b[i].ioc == 0);
        // The entry is one contiguous run of the buffer at its offset.
        uint64_t first = 0, last = 0;
        assert(addrAt(l, off, first) && first == a);
        assert(addrAt(l, off + len - 1, last) && last == a + len - 1);
        // No entry spans a period boundary (except the forced two-halves split, which
        // only ever happens when the whole buffer is one period).
        if (period && period < bytes) assert(off / period == (off + len - 1) / period);
        off += len;
    }
    assert(off == bytes);                                       // total = buffer size
    assert(check(b, n, bytes) == Error::None);
}

void testContiguousLoaderMatchesBase() {
    // One run: two halves, exactly the base's hardware-proven loader BDL.
    Store s(256);
    const uint64_t base = 0x2513f000;                          // the address the MSI log showed
    assert(append(s.l, base, kFwBytes) == Error::None);
    Bdle b[256] {};
    const Built r = build(s.l, kFwBytes, 0, b, 256);
    assert(r.error == Error::None && r.entries == 2);
    const uint32_t half = uint32_t(kFwBytes / 2) & ~0x7Fu;
    assert(entryAddr(b[0]) == base && b[0].len == half);
    assert(entryAddr(b[1]) == base + half && b[1].len == kFwBytes - half);
    verify(s.l, b, r.entries, kFwBytes, 0);
}

void testScatteredLoader() {
    // Fully scattered: 128 pages, every other page of a low range, one entry each.
    Store s(256);
    for (uint64_t i = 0; i < 128; i++) assert(append(s.l, 0x10000000 + 2 * i * kPageBytes, kPageBytes) == Error::None);
    assert(s.l.count == 128 && s.l.total == kFwBytes);
    Bdle b[256] {};
    const Built r = build(s.l, kFwBytes, 0, b, 256);
    assert(r.error == Error::None && r.entries == 128);       // LVI 127
    for (uint32_t i = 0; i < 128; i++) assert(entryAddr(b[i]) == 0x10000000 + 2ull * i * kPageBytes && b[i].len == kPageBytes);
    verify(s.l, b, r.entries, kFwBytes, 0);
    // Adjacent pages are merged into one run (fewer entries, same bytes).
    Store m(256);
    for (uint64_t i = 0; i < 128; i++) assert(append(m.l, 0x20000000 + i * kPageBytes, kPageBytes) == Error::None);
    assert(m.l.count == 1 && m.l.seg[0].len == kFwBytes);
}

void testCountBounds() {
    // 256 discontiguous segments: the largest list and BDL allowed.
    Store s(256);
    for (uint64_t i = 0; i < 256; i++) assert(append(s.l, 0x30000000 + 2 * i * kPageBytes, kPageBytes) == Error::None);
    Bdle b[256] {};
    Built r = build(s.l, 256 * kPageBytes, 0, b, 256);
    assert(r.error == Error::None && r.entries == 256);
    verify(s.l, b, r.entries, 256 * kPageBytes, 0);
    // A 257th discontiguous segment does not fit: the allocation is refused.
    assert(append(s.l, 0x30000000 + 2 * 256 * kPageBytes, kPageBytes) == Error::Full);
    assert(s.l.count == 256);
    // A caller cap below the need refuses; it never writes past maxEntries.
    Bdle small[9] {};
    small[8].len = 0xA5A5A5A5;
    r = build(s.l, 256 * kPageBytes, 0, small, 8);
    assert(r.error == Error::TooManyEntries && r.entries == 0 && small[8].len == 0xA5A5A5A5);
    // maxEntries above 256 is clamped to the HDA limit.
    Store t(300);
    for (uint64_t i = 0; i < 257; i++) assert(append(t.l, 0x40000000 + 2 * i * kPageBytes, kPageBytes) == Error::None);
    std::vector<Bdle> big(300);
    r = build(t.l, 257 * kPageBytes, 0, big.data(), 300);
    assert(r.error == Error::TooManyEntries);
    // check(): fewer than 2 or more than 256 entries.
    Bdle one[1] = {entry(0x1000, 4096)};
    assert(check(one, 1, 4096) == Error::TooManyEntries);
    assert(check(big.data(), 257, 257 * kPageBytes) == Error::TooManyEntries);
    // worstEntries: one entry per page, plus period splits inside pages.
    static_assert(worstEntries(kFwBytes, 0) == 128, "loader worst case");
    static_assert(worstEntries(kRing, kPeriod) == 16, "ring worst case (period is page-aligned)");
    static_assert(worstEntries(0x3000, 0x1800) == 3 + 2, "period boundary inside a page");
}

void testFourGigabyteLimit() {
    Store s(8);
    assert(append(s.l, 0xFFFFF000, 0x1000) == Error::None);     // last page below 4 GB: allowed
    assert(append(s.l, 0xFFFFF000, 0x2000) == Error::Above4G);  // would cross 4 GB
    assert(append(s.l, 0x100000000ull, 0x1000) == Error::Above4G);
    assert(append(s.l, 0x1FFFFF000ull, 0x1000) == Error::Above4G);
    assert(s.l.count == 1);
    // check() catches a crossing entry even if built by hand.
    Bdle b[2] = {entry(0xFFFFE000, 0x1000), entry(0xFFFFF000, 0x2000)};
    assert(check(b, 2, 0x3000) == Error::Above4G);
    Bdle c[2] = {entry(0x100000000ull, 0x1000), entry(0x2000, 0x1000)};
    assert(check(c, 2, 0x2000) == Error::Above4G);
}

void testAlignment() {
    // An entry start that is not 128-byte aligned is refused.
    Store s(4);
    assert(append(s.l, 0x10000040, 0x1000) == Error::None);
    assert(append(s.l, 0x20000000, 0x1000) == Error::None);
    Bdle b[8] {};
    assert(build(s.l, 0x2000, 0, b, 8).error == Error::Misaligned);
    // A non-final entry whose length is not a multiple of 128 is refused.
    Store t(4);
    assert(append(t.l, 0x10000000, 100) == Error::None);
    assert(append(t.l, 0x20000000, 0x1000) == Error::None);
    assert(build(t.l, 0x1000 + 100, 0, b, 8).error == Error::Misaligned);
    // A final entry may be any non-zero length (Linux: bufsize = firmware size).
    Store u(4);
    assert(append(u.l, 0x10000000, 0x1000) == Error::None);
    assert(append(u.l, 0x20000000, 0x1000) == Error::None);
    const Built r = build(u.l, 0x1000 + 100, 0, b, 8);
    assert(r.error == Error::None && r.entries == 2 && b[1].len == 100);
    verify(u.l, b, r.entries, 0x1000 + 100, 0);
    // Period must be a multiple of 128.
    assert(build(u.l, 0x2000, 100, b, 8).error == Error::BadPeriod);
    // IOC set by hand is refused (positions are polled; interrupts are AppleHDA's).
    Bdle d[2] = {entry(0x1000, 0x1000), entry(0x3000, 0x1000)};
    d[1].ioc = 1;
    assert(check(d, 2, 0x2000) == Error::Misaligned);
}

void testShortAndEmpty() {
    Store s(4);
    Bdle b[8] {};
    assert(build(s.l, 0x1000, 0, b, 8).error == Error::Empty);           // no segments
    assert(append(s.l, 0x10000000, 0) == Error::Empty);
    assert(append(s.l, 0x10000000, 0x1000) == Error::None);
    assert(build(s.l, 0x2000, 0, b, 8).error == Error::Short);           // buffer smaller than asked
    assert(build(s.l, 0, 0, b, 8).error == Error::Empty);
    assert(build(s.l, 0x1000, 0, nullptr, 8).error == Error::Empty);
    Bdle e[2] = {entry(0x1000, 0x1000), entry(0x3000, 0x1000)};
    assert(check(e, 2, 0x3000) == Error::Short);                          // lengths do not sum
    e[1].len = 0;
    assert(check(e, 2, 0x1000) == Error::Empty);
}

// Page table as the base computed it for a contiguous ring.
void basePageTable(uint64_t ringIova, uint8_t *pt) {
    for (uint32_t i = 0; i < kRing / 4096; i++) {
        uint32_t pfn = (uint32_t)((ringIova + i * 4096ULL) >> 12);
        uint8_t *p = pt + ((5 * i) >> 1);
        uint32_t v = (i & 1) ? ((p[0] & 0xF) | (pfn << 4)) : pfn;
        p[0] = v & 0xFF; p[1] = (v >> 8) & 0xFF; p[2] = (v >> 16) & 0xFF; p[3] = (v >> 24) & 0xFF;
    }
}
uint32_t unpackPfn(const uint8_t *pt, uint32_t i) {
    const uint8_t *p = pt + ((5 * i) >> 1);
    const uint32_t v = uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
    return (i & 1) ? (v >> 4) & 0xFFFFF : v & 0xFFFFF;
}

void testRing() {
    // Contiguous ring: the base's 4 x 16 KiB BDL and byte-identical page table.
    Store s(16);
    const uint64_t base = 0x24068000;                          // the address the MSI log showed
    assert(append(s.l, base, kRing) == Error::None);
    Bdle b[256] {};
    Built r = build(s.l, kRing, kPeriod, b, 256);
    assert(r.error == Error::None && r.entries == 4);         // LVI 3, as the base
    for (uint32_t i = 0; i < 4; i++) assert(entryAddr(b[i]) == base + i * kPeriod && b[i].len == kPeriod);
    verify(s.l, b, r.entries, kRing, kPeriod);
    uint8_t pt[4096] {}, ref[4096] {};
    assert(pageTable(s.l, kRing, pt, sizeof(pt)) == Error::None);
    basePageTable(base, ref);
    assert(std::memcmp(pt, ref, sizeof(pt)) == 0);
    // Fully scattered ring (16 pages, reversed order): 16 entries, one PFN per page.
    Store t(16);
    for (uint32_t i = 0; i < 16; i++) assert(append(t.l, 0x30000000 + (15 - i) * 2 * kPageBytes, kPageBytes) == Error::None);
    r = build(t.l, kRing, kPeriod, b, 256);
    assert(r.error == Error::None && r.entries == 16);
    verify(t.l, b, r.entries, kRing, kPeriod);
    uint8_t pt2[4096] {};
    assert(pageTable(t.l, kRing, pt2, sizeof(pt2)) == Error::None);
    for (uint32_t i = 0; i < 16; i++) assert(unpackPfn(pt2, i) == ((0x30000000 + (15 - i) * 2 * kPageBytes) >> 12));
    // A page table refuses a page that is not page-aligned, and a short list.
    Store u(4);
    assert(append(u.l, 0x10000800, kRing) == Error::None);
    assert(pageTable(u.l, kRing, pt2, sizeof(pt2)) == Error::Misaligned);
    Store v(4);
    assert(append(v.l, 0x10000000, 0x8000) == Error::None);
    assert(pageTable(v.l, kRing, pt2, sizeof(pt2)) == Error::Short);
    assert(pageTable(s.l, kRing, pt2, 8) == Error::TooLarge);
    assert(pageAligned(s.l) && pageAligned(t.l) && !pageAligned(u.l));
}

// Randomized layouts (fixed seed, reproducible): a low-memory pool split into
// runs of 1..40 pages with gaps, buffers of random size and period.
void testRandomLayouts() {
    uint64_t seed = 0x8606u;
    auto rnd = [&seed](uint64_t n) { seed = seed * 6364136223846793005ull + 1442695040888963407ull; return (seed >> 33) % n; };
    unsigned built = 0, refused = 0;
    for (int run = 0; run < 3000; run++) {
        Store s(256);
        // Pages: start somewhere below 4 GB; near the top on some runs, to probe the limit.
        uint64_t addr = rnd(4) == 0 ? (kAddrLimit - (600 + rnd(400)) * kPageBytes)
                                    : (0x100 + rnd(0xF0000)) * kPageBytes;   // PFN 0x100 .. 0xF00FF
        const uint64_t pages = 1 + rnd(256);
        uint64_t have = 0;
        bool full = false;
        while (have < pages) {
            const uint64_t want = 1 + rnd(40);
            const uint64_t runPages = want > pages - have ? pages - have : want;
            const Error e = append(s.l, addr, runPages * kPageBytes);
            if (e == Error::Above4G) break;
            if (e == Error::Full) { full = true; break; }
            assert(e == Error::None);
            have += runPages;
            addr += (runPages + rnd(3)) * kPageBytes;   // gap 0 (merged) .. 2 pages
        }
        if (full || !s.l.count) continue;
        for (uint32_t i = 0; i < s.l.count; i++) {
            assert(s.l.seg[i].addr < kAddrLimit && s.l.seg[i].addr + s.l.seg[i].len <= kAddrLimit);
            if (i) assert(s.l.seg[i - 1].addr + s.l.seg[i - 1].len != s.l.seg[i].addr);   // merged when adjacent
        }
        // Buffer size: a multiple of 128 up to the list size (the firmware case), or the whole list.
        const uint64_t bytes = rnd(2) ? s.l.total : 128 * (1 + rnd(s.l.total / 128));
        const uint32_t period = rnd(2) ? 0 : uint32_t(128 * (1 + rnd(256)));
        const uint32_t cap = rnd(4) == 0 ? uint32_t(2 + rnd(30)) : 256;
        std::vector<Bdle> b(cap);
        const Built r = build(s.l, bytes, period, b.data(), cap);
        if (r.error == Error::None) {
            verify(s.l, b.data(), r.entries, bytes, period);
            assert(r.entries <= worstEntries(bytes, period) + 1);
            ++built;
        } else {
            // The only refusal for a valid page list: more entries than allowed.
            assert(r.error == Error::TooManyEntries && r.entries == 0);
            std::vector<Bdle> all(256);
            const Built a = build(s.l, bytes, period, all.data(), 256);
            assert(a.error == Error::TooManyEntries || a.entries > cap);
            ++refused;
        }
    }
    assert(built > 2000 && refused > 0);
    std::printf("host_dma_sg: random layouts: %u built and verified, %u refused (over the entry cap)\n", built, refused);
}

}  // namespace

int main() {
    testContiguousLoaderMatchesBase();
    testScatteredLoader();
    testCountBounds();
    testFourGigabyteLimit();
    testAlignment();
    testShortAndEmpty();
    testRing();
    testRandomLayouts();
    std::printf("host_dma_sg: all scatter-gather checks passed (contiguous loader = base 2-entry BDL, "
                "128-page scattered loader, 2..256 entry bounds, 4 GB limit, 128-byte alignment, "
                "ring BDL + page table = base when contiguous, 16 entries when scattered)\n");
    return 0;
}
