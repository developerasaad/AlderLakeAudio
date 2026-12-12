// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026, TGLDmic contributors.
// Part of TGLDmic (msi-modern14-c12mo branch); see LICENSE at the repository root.
// Host test for the controller-sharing rules (task 10.2, Requirements 9.1, 9.2,
// 9.3, 9.4, 9.9; evidence/hda-resource-audit.md section 5). Covers GCAP
// decoding, the fixed MSI descriptor selection (no fallback), the single-bit
// RMW helpers and the BAR0 / PCI config / BAR4 write guard. No hardware:
//   c++ -std=c++17 -Wall -Wextra -Werror -Ikext/TGLDmic tests/host_hda_access.cpp -o /tmp/host_hda_access
#include "HdaAccess.hpp"
#include "EnhancedChecks.hpp"
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <random>
#ifdef NDEBUG
#error "host_hda_access relies on assert(); build without NDEBUG"
#endif
using namespace HdaAccess;

namespace {
constexpr uint16_t kTgl = 0x9701;   // 7 in, 9 out, 0 bidi, 64OK (TGL evidence; unverified on MSI)
constexpr uint32_t kPp = 0x800, kSpb = 0x700, kMl = 0xC00, kBar = 0x4000;

Layout layout(Policy p, uint16_t gcap = kTgl, uint32_t ml = kMl, uint32_t spb = kSpb) {
    return Layout{ p, kBar, gcap, kPp, spb, ml };
}

// ---- GCAP decoding --------------------------------------------------------
void gcapDecoding() {
    constexpr Gcap t = decodeGcap(kTgl);
    static_assert(t.iss == 7 && t.oss == 9 && t.bss == 0 && t.addr64, "0x9701");
    static_assert(streamCount(decodeGcap(kTgl)) == 16, "16 descriptors");
    const Gcap a = decodeGcap(0x4401);
    assert(a.iss == 4 && a.oss == 4 && a.bss == 0 && a.addr64);
    const Gcap b = decodeGcap(0x3200);
    assert(b.iss == 2 && b.oss == 3 && b.bss == 0 && !b.addr64);
    const Gcap c = decodeGcap(0x4448);            // BSS field [7:3] = 9
    assert(c.iss == 4 && c.oss == 4 && c.bss == 9 && !c.addr64);
    const Gcap d = decodeGcap(0xF7F9);            // 15 out, 7 in, 31 bidi
    assert(d.iss == 7 && d.oss == 15 && d.bss == 31 && d.addr64);
    assert(gcapValid(kTgl) && gcapValid(0x4401) && gcapValid(0x4448));
    assert(!gcapValid(0) && !gcapValid(0xFFFF));
    assert(!gcapValid(0xF7F9));                   // 53 streams > 30 PROCEN bits
    assert(gcapValid(0xFF01));                    // exactly 30
    assert(!gcapValid(0xFF09));                   // 31
}

// ---- Highest-input / highest-output selection ------------------------------
void fixedIndices() {
    static_assert(captureIndex(kTgl) == 6 && captureTag(kTgl) == 7, "in6 tag 7");
    static_assert(loaderIndex(kTgl) == 15 && loaderTag(kTgl) == 9, "out8 = SD15 tag 9");
    static_assert(sdOffset(captureIndex(kTgl)) == 0x140 && sdOffset(loaderIndex(kTgl)) == 0x260, "audit offsets");
    assert(captureIndex(0x4401) == 3 && captureTag(0x4401) == 4);
    assert(loaderIndex(0x4401) == 7 && loaderTag(0x4401) == 4);
    assert(captureIndex(0xFF01) == 14 && loaderIndex(0xFF01) == 29 && loaderTag(0xFF01) == 15);
    // Bidirectional streams come after the outputs: the loader is still the highest OUTPUT.
    assert(loaderIndex(0x9709) == 15 && captureIndex(0x9709) == 6);
    // Fewer than 4 in a direction: no descriptor (audit: too little headroom).
    assert(captureIndex(0x9301) == kNone && captureTag(0x9301) == 0 && loaderIndex(0x9301) == 11);
    assert(loaderIndex(0x3701) == kNone && loaderTag(0x3701) == 0 && captureIndex(0x3701) == 6);
    assert(captureIndex(0) == kNone && loaderIndex(0xFFFF) == kNone);
    assert(allowedStreamMask(kTgl) == ((1u << 6) | (1u << 15)));
    assert(allowedStreamMask(0x3301) == 0);
}

// ---- Refusal when busy, never a fallback -----------------------------------
void refusalNoFallback() {
    uint32_t ctl[30] = {};
    const uint32_t pp = HDA::PPCTL_GPROCEN;
    // AppleHDA-like state: in0/in1 tags 1/2, out0/out1 tags 1/2, TP bit everywhere.
    for (auto &c : ctl) c = 1u << 18;
    ctl[0] |= 1u << 20; ctl[1] |= 2u << 20; ctl[7] |= 1u << 20; ctl[8] |= 2u << 20;
    Selection s = selectCapture(kTgl, ctl, 16, pp, 0);
    assert(s.ok() && s.index == 6 && s.tag == 7);
    s = selectLoader(kTgl, ctl, 16, pp, 0);
    assert(s.ok() && s.index == 15 && s.tag == 9);

    auto refused = [](const Selection &r, Refusal why) { return r.why == why && r.index == kNone && r.tag == 0 && !r.ok(); };
    // Allowed capture descriptor busy: refuse even though SD5..SD2 are idle.
    for (uint32_t busy : { HDA::SD_CTL_RUN, HDA::SD_CTL_SRST, 3u << 20 }) {
        uint32_t t[30]; for (int i = 0; i < 30; i++) t[i] = ctl[i];
        t[6] |= busy;
        assert(refused(selectCapture(kTgl, t, 16, pp, 0), Refusal::Busy));
        t[15] |= busy;
        assert(refused(selectLoader(kTgl, t, 16, pp, 0), Refusal::Busy));
    }
    assert(refused(selectCapture(kTgl, ctl, 16, pp | (1u << 6), 0), Refusal::Decoupled));
    assert(refused(selectLoader(kTgl, ctl, 16, pp | (1u << 15), 0), Refusal::Decoupled));
    assert(refused(selectCapture(kTgl, ctl, 16, pp, 1u << 6), Refusal::SeenRunning));
    assert(refused(selectLoader(kTgl, ctl, 16, pp, 1u << 15), Refusal::SeenRunning));
    // K8: GPROCEN clear -> refuse both (decoupling unavailable).
    assert(refused(selectCapture(kTgl, ctl, 16, 0, 0), Refusal::NoGprocen));
    assert(refused(selectLoader(kTgl, ctl, 16, 0, 0), Refusal::NoGprocen));
    assert(refused(selectCapture(kTgl, ctl, 16, UINT32_MAX, 0), Refusal::Unreadable));
    assert(refused(selectCapture(kTgl, ctl, 15, pp, 0), Refusal::BadInput));
    assert(refused(selectCapture(kTgl, nullptr, 16, pp, 0), Refusal::BadInput));
    assert(refused(selectCapture(0xFFFF, ctl, 30, pp, 0), Refusal::BadGcap));
    assert(refused(selectCapture(0x9301, ctl, 16, pp, 0), Refusal::NoHeadroom));
    assert(refused(selectLoader(0x3701, ctl, 16, pp, 0), Refusal::NoHeadroom));
    {   // Tag collision inside the direction refuses; across directions it does not.
        uint32_t t[30]; for (int i = 0; i < 30; i++) t[i] = ctl[i];
        t[3] = (t[3] & ~kSdCtlTagMask) | (7u << 20);       // input tag 7 on in3
        assert(refused(selectCapture(kTgl, t, 16, pp, 0), Refusal::TagInUse));
        t[3] = ctl[3]; t[10] = (t[10] & ~kSdCtlTagMask) | (7u << 20);   // output tag 7
        assert(selectCapture(kTgl, t, 16, pp, 0).ok());
        t[10] = (t[10] & ~kSdCtlTagMask) | (9u << 20);     // output tag 9 on out3
        assert(refused(selectLoader(kTgl, t, 16, pp, 0), Refusal::TagInUse));
        t[10] = ctl[10]; t[2] = (t[2] & ~kSdCtlTagMask) | (9u << 20);    // input tag 9
        assert(selectLoader(kTgl, t, 16, pp, 0).ok());
        t[2] = UINT32_MAX;
        assert(refused(selectCapture(kTgl, t, 16, pp, 0), Refusal::Unreadable));
    }
    for (int r = 0; r <= (int)Refusal::TagInUse; r++) assert(refusalText((Refusal)r)[0]);

    // Fuzz: whatever the table, the result is the fixed descriptor or a refusal,
    // never another index, and an accepted descriptor satisfies the base idle check.
    std::mt19937 rng(0x10D2);
    const uint16_t gcaps[] = { kTgl, 0x4401, 0x9709, 0xFF01, 0x5501, 0x3701, 0x9301 };
    unsigned accepted = 0;
    for (int it = 0; it < 200000; it++) {
        const uint16_t g = gcaps[rng() % (sizeof(gcaps) / sizeof(gcaps[0]))];
        uint32_t t[30];
        for (auto &c : t) c = (rng() % 3) ? (rng() & (1u << 18)) : rng();   // mostly idle, some random
        const uint32_t ppctl = (rng() % 8 ? HDA::PPCTL_GPROCEN : 0) | (rng() % 4 ? 0 : rng() & kProcenMask);
        const uint32_t seen = rng() % 4 ? 0 : rng();
        const uint32_t n = streamCount(decodeGcap(g));
        const Selection c = selectCapture(g, t, n, ppctl, seen), l = selectLoader(g, t, n, ppctl, seen);
        assert(c.index == kNone || c.index == captureIndex(g));
        assert(l.index == kNone || l.index == loaderIndex(g));
        assert(c.ok() == (c.index != kNone) && l.ok() == (l.index != kNone));
        if (c.ok()) { accepted++; assert(Enhanced::idleStream(t[c.index], ppctl, seen, c.index) && (ppctl & HDA::PPCTL_GPROCEN) && c.tag == captureTag(g)); }
        if (l.ok()) { accepted++; assert(Enhanced::idleStream(t[l.index], ppctl, seen, l.index) && (ppctl & HDA::PPCTL_GPROCEN) && l.tag == loaderTag(g)); }
    }
    assert(accepted > 1000);   // the fuzz reaches the accept path, not only refusals
}

// ---- Single-bit RMW ----------------------------------------------------------
void singleBitRmw() {
    std::mt19937 rng(0xC6C7);
    const uint32_t bits32[] = { kPciCgctlAdspdcge, kPciPgctlAdsppgd, kEm2L1sen };
    for (int it = 0; it < 100000; it++) {
        for (uint32_t m : bits32) {
            const uint32_t cur = rng(), saved = rng();
            assert((setBits(cur, m) & ~m) == (cur & ~m) && (setBits(cur, m) & m) == m);
            assert((clearBits(cur, m) & ~m) == (cur & ~m) && (clearBits(cur, m) & m) == 0);
            const uint32_t r = restoreBits(cur, saved, m);
            assert((r & ~m) == (cur & ~m) && (r & m) == (saved & m));
            assert(changesOnly(cur, r, m) && changesOnly(cur, setBits(cur, m), m) && changesOnly(cur, clearBits(cur, m), m));
            // K11 session model: save, change own bit, another driver flips other bits, restore.
            const uint32_t other = rng() & ~m;
            const uint32_t during = clearBits(saved, m) ^ other;
            const uint32_t after = restoreBits(during, saved, m);
            assert(after == (saved ^ other));        // other driver's change kept, own bit back
        }
        const uint16_t c16 = (uint16_t)rng(), s16 = (uint16_t)rng(), m16 = (uint16_t)kPciDevcNsnpen;
        const uint16_t r16 = restoreBits(c16, s16, m16);
        assert((r16 & ~m16 & 0xFFFF) == (c16 & ~m16 & 0xFFFF) && (r16 & m16) == (s16 & m16));
        const uint32_t a = rng(), b = rng();
        assert(changesOnly(a, b, 0xFFFFFFFFu) && changesOnly(a, a, 0) == true);
        assert(changesOnly(a, b, 0) == (a == b));
    }
}

// ---- Write guard -------------------------------------------------------------
bool inRange(uint32_t off, uint32_t w, uint32_t base, uint32_t len) { return off < base + len && base < off + w; }

// Offsets every policy must refuse (audit "Forbidden"): global block and ML link power.
bool forbiddenAll(uint32_t off, uint32_t w) { return inRange(off, w, 0, 0x80) || inRange(off, w, kMl, kMlSpan); }

// The audit's allowed-write list for the MSI service at GCAP 0x9701.
bool strictExpected(uint32_t off, uint32_t w) {
    for (uint32_t sd : { 0x140u, 0x260u })
        if (off >= sd && off + w <= sd + 0x20) return (off == sd && w == 4) || off >= sd + 3;
    if (w != 4) return false;
    return off == kPp + 4 || off == kSpb + 4 || off == kSpb + 8 + 8 * 6 || off == kSpb + 8 + 8 * 15 || off == kEm2;
}

void bar0Guard() {
    const Layout sh = layout(Policy::Shared), st = layout(Policy::Strict), ro = layout(Policy::ReadOnly);
    unsigned strictAllowed = 0;
    for (uint32_t w : { 1u, 2u, 4u }) {
        for (uint32_t off = 0; off < kBar + 8; off += w) {
            const bool a = bar0WriteAllowed(sh, off, w, 0, 0), s = bar0WriteAllowed(st, off, w, 0, 0);
            assert(!bar0WriteAllowed(ro, off, w, 0, 0));
            if (off + w > kBar) { assert(!a && !s); continue; }
            if (forbiddenAll(off, w)) { assert(!a && !s); continue; }
            assert(s == strictExpected(off, w));
            strictAllowed += s;
            // Shared: everything outside the denylist except partial PPCTL/EM2 writes.
            const bool partialShared = (inRange(off, w, kPp + 4, 4) || inRange(off, w, kEm2, 4)) && w != 4;
            assert(a == !partialShared);
        }
        assert(!bar0WriteAllowed(sh, 0x101, 2, 0, 0) && !bar0WriteAllowed(st, 0x142, 4, 0, 0));   // misaligned
    }
    assert(strictAllowed > 0);
    assert(!bar0WriteAllowed(sh, 0x100, 3, 0, 0));   // odd width

    // Named forbidden registers, every policy, any value.
    const uint32_t named[] = { HDA::GCAP, HDA::GCTL, 0x0C /*WAKEEN*/, HDA::STATESTS, 0x10 /*GSTS*/,
                               HDA::INTCTL, HDA::INTSTS, 0x30 /*WALCLK*/, 0x38 /*SSYNC*/,
                               0x40, 0x44, 0x48, 0x4A, 0x4C /*CORB*/, 0x50, 0x54, 0x58, 0x5A, 0x5C /*RIRB*/,
                               0x60, 0x64, 0x68 /*ICOI/ICII/ICIS*/, 0x70, 0x74 /*DPLBASE/DPUBASE*/,
                               kMl, kMl + 0x40, kMl + 0x44 /*LCTL.SPA*/, kMl + 0x84 };
    for (uint32_t off : named)
        for (Policy p : { Policy::Shared, Policy::Strict, Policy::ReadOnly })
            for (uint32_t w : { 1u, 2u, 4u })
                if (off % w == 0) assert(!bar0WriteAllowed(layout(p), off, w, 0x12345678, 0));
    // Strict only: other descriptors, PPCH/PPSTS, D0I3C, DPIB, GTS.
    for (uint32_t i = 0; i < 16; i++) {
        if (i == 6 || i == 15) continue;
        assert(!bar0WriteAllowed(st, sdOffset(i), 4, 0, 0) && bar0WriteAllowed(sh, sdOffset(i), 4, 0, 0));
        assert(!bar0WriteAllowed(st, kSpb + 8 + 8 * i, 4, 0, 0));
    }
    for (uint32_t off : { kPp + 0u, kPp + 8u, 0x1084u + 0x20u * 6, 0x500u, 0x1000u })
        assert(!bar0WriteAllowed(st, off, 4, 0, 0));
    assert(!bar0WriteAllowed(st, kD0i3c, 1, 0, 0) && bar0WriteAllowed(sh, kD0i3c, 1, 0, 0));

    // Value checks. PPCTL: GPROCEN/PIE never change (all policies, K8).
    const uint32_t g = HDA::PPCTL_GPROCEN;
    assert(bar0WriteAllowed(sh, kPp + 4, 4, g | 1u << 3, g));
    assert(!bar0WriteAllowed(sh, kPp + 4, 4, 0, g));                 // clears GPROCEN
    assert(!bar0WriteAllowed(sh, kPp + 4, 4, g | HDA::PPCTL_PIE, g)); // sets PIE
    assert(!bar0WriteAllowed(st, kPp + 4, 4, g | g, 0));              // sets GPROCEN
    assert(bar0WriteAllowed(st, kPp + 4, 4, g | 1u << 6, g) && bar0WriteAllowed(st, kPp + 4, 4, g | 1u << 15, g));
    assert(bar0WriteAllowed(st, kPp + 4, 4, g, g | 1u << 6 | 1u << 15));
    assert(!bar0WriteAllowed(st, kPp + 4, 4, g | 1u << 5, g) && !bar0WriteAllowed(st, kPp + 4, 4, g, g | 1u << 0));
    // SPBFCCTL: own SPIBE bits only in Strict.
    assert(bar0WriteAllowed(st, kSpb + 4, 4, 1u << 6 | 1u << 15, 0) && !bar0WriteAllowed(st, kSpb + 4, 4, 1u << 7, 0));
    // EM2: L1SEN only (all policies, K11).
    assert(bar0WriteAllowed(sh, kEm2, 4, 0xF0, 0xF0 | kEm2L1sen) && !bar0WriteAllowed(sh, kEm2, 4, 0xF1, 0xF0));
    assert(bar0WriteAllowed(st, kEm2, 4, kEm2L1sen, 0) && !bar0WriteAllowed(st, kEm2, 4, 1u << 12, 0));
    // SD CTL in Strict: no IOCE/FEIE/DEIE (K4), own tag or none.
    assert(bar0WriteAllowed(st, 0x140, 4, HDA::SD_CTL_RUN | 7u << 20 | 1u << 18, 0));
    assert(!bar0WriteAllowed(st, 0x140, 4, HDA::SD_CTL_RUN | kSdCtlIntMask, 0));
    for (uint32_t ie : { 0x4u, 0x8u, 0x10u }) assert(!bar0WriteAllowed(st, 0x260, 4, HDA::SD_CTL_RUN | ie, 0));
    assert(bar0WriteAllowed(sh, 0x260, 4, HDA::SD_CTL_RUN | kSdCtlIntMask, 0));   // Acer loader unchanged
    assert(!bar0WriteAllowed(st, 0x140, 4, 3u << 20, 0) && bar0WriteAllowed(st, 0x260, 4, 9u << 20, 0));
    assert(!bar0WriteAllowed(st, 0x260, 4, 7u << 20, 0));
    assert(bar0WriteAllowed(st, 0x143, 1, 0x1C, 0));                  // STS W1C byte
    // Strict before GCAP is known: no descriptor, nothing in the SD block.
    const Layout early = layout(Policy::Strict, 0);
    for (uint32_t i = 0; i < 30; i++) assert(!bar0WriteAllowed(early, sdOffset(i), 4, 0, 0));
    assert(!bar0WriteAllowed(early, kPp + 4, 4, g | 1u << 6, g));
    // Without SPB/ML capabilities nothing at those offsets becomes writable in Strict.
    const Layout bare = layout(Policy::Strict, kTgl, 0, 0);
    assert(!bar0WriteAllowed(bare, kSpb + 4, 4, 0, 0) && bar0WriteAllowed(bare, 0x140, 4, 0, 0));
    // bar0NeedsCurrent covers exactly the bit-checked shared registers.
    assert(bar0NeedsCurrent(st, kPp + 4, 4) && bar0NeedsCurrent(st, kSpb + 4, 4) && bar0NeedsCurrent(st, kEm2, 4));
    assert(!bar0NeedsCurrent(st, 0x140, 4) && !bar0NeedsCurrent(st, kPp + 4, 2));

    // Fuzz: Strict never allows a PPCTL/SPBFCCTL/EM2 value that changes a bit outside its mask.
    std::mt19937 rng(0x9A1);
    for (int it = 0; it < 200000; it++) {
        const uint32_t cur = rng(), val = rng() % 2 ? rng() : cur ^ (1u << (rng() % 32));
        const bool pp = bar0WriteAllowed(st, kPp + 4, 4, val, cur);
        assert(pp == changesOnly(cur, val, (1u << 6) | (1u << 15)));
        assert(bar0WriteAllowed(sh, kPp + 4, 4, val, cur) == changesOnly(cur, val, kProcenMask));
        assert(bar0WriteAllowed(st, kEm2, 4, val, cur) == changesOnly(cur, val, kEm2L1sen));
        const uint32_t ctl = rng();
        assert(bar0WriteAllowed(st, 0x140, 4, ctl, 0) ==
               (!(ctl & kSdCtlIntMask) && (sdTag(ctl) == 0 || sdTag(ctl) == 7)));
    }
}

void pciGuard() {
    for (uint32_t w : { 1u, 2u, 4u })
        for (uint32_t off = 0; off < 0x1000; off += w) {
            const bool sh = pciWriteAllowed(Policy::Shared, off, w, 0, 0);
            const bool st = pciWriteAllowed(Policy::Strict, off, w, 0, 0);
            assert(!pciWriteAllowed(Policy::ReadOnly, off, w, 0, 0));
            const bool gating = w == 4 && (off == kPciPgctl || off == kPciCgctl);
            assert(st == gating);
            assert(sh == (gating || (w == 2 && off == kPciDevc)));
        }
    // Command (BME/MEM), Status, PMCSR (any PM capability offset): never.
    for (uint32_t off : { 0x04u, 0x06u, 0x50u, 0x54u, 0x60u, 0x64u, 0x80u, 0x84u })
        for (Policy p : { Policy::Shared, Policy::Strict, Policy::ReadOnly })
            assert(!pciWriteAllowed(p, off, 2, 0x0006, 0x0006) && !pciWriteAllowed(p, off & ~3u, 4, 0, 0));
    // K12: DEVC never written on MSI, even as a no-op; Acer may change NSNPEN only.
    assert(!pciWriteAllowed(Policy::Strict, kPciDevc, 2, 0x2800, 0x2800));
    assert(!pciWriteAllowed(Policy::Strict, kPciDevc, 2, 0x2800, 0x2000));
    assert(pciWriteAllowed(Policy::Shared, kPciDevc, 2, 0x2800, 0x2000));
    assert(!pciWriteAllowed(Policy::Shared, kPciDevc, 2, 0x2810, 0x2000));
    // Gating bits only (K11).
    assert(pciWriteAllowed(Policy::Strict, kPciCgctl, 4, 0x40, 0x42) && !pciWriteAllowed(Policy::Strict, kPciCgctl, 4, 0x02, 0x42));
    assert(pciWriteAllowed(Policy::Strict, kPciPgctl, 4, 0x04, 0x00) && !pciWriteAllowed(Policy::Strict, kPciPgctl, 4, 0x05, 0x00));
}

void bar4Guard() {
    for (Policy p : { Policy::Shared, Policy::Strict }) {
        assert(!bar4WriteAllowed(p, DSP::ADSPIC, 4) && !bar4WriteAllowed(p, DSP::HIPCCTL, 4));
        for (uint32_t off : { DSP::ADSPCS, DSP::HIPCIDR, DSP::HIPCIDA, DSP::HIPCTDR, DSP::HIPCTDA, DSP::MBOX_DOWN })
            assert(bar4WriteAllowed(p, off, 4));
        assert(!bar4WriteAllowed(p, DSP::ADSPCS + 1, 4) && !bar4WriteAllowed(p, DSP::ADSPCS, 2));
    }
    for (uint32_t off = 0; off < 0x100000; off += 4) assert(!bar4WriteAllowed(Policy::ReadOnly, off, 4));
}
}  // namespace

int main() {
    gcapDecoding();
    fixedIndices();
    refusalNoFallback();
    singleBitRmw();
    bar0Guard();
    pciGuard();
    bar4Guard();
    std::puts("host_hda_access: all checks passed");
    return 0;
}
