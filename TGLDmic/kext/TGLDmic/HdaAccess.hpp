// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026, TGLDmic contributors.
// Part of TGLDmic (msi-modern14-c12mo branch); see LICENSE at the repository root.
// Pure, hardware-free rules for sharing the HDA controller with AppleHDA
// (task 10.2, Requirements 9.1, 9.2, 9.3, 9.4, 9.9). The rules are the
// "DMIC-safe set" of evidence/hda-resource-audit.md section 5.
//
// The kext uses this header three ways:
//   * descriptor selection for the MSI profile: exactly one capture descriptor
//     SD[ISS-1] and one loader descriptor SD[ISS+OSS-1], computed from GCAP at
//     run time, with no fallback (audit K5) and PPCTL.GPROCEN required (K8);
//   * single-bit read-modify-write helpers for shared registers (K11);
//   * a write guard: every BAR0 write (TGLDmic::w32/w16/w8), every PCI config
//     write (TGLDmic::cfgWrite32/16) and every BAR4 write (TGLDmic::dw32) is
//     checked here first and dropped if the offset or the changed bits are not
//     the driver's (K1-K4, K8, K11, K12).
// tests/host_hda_access.cpp covers all of it without hardware:
//   c++ -std=c++17 -Wall -Wextra -Werror -Ikext/TGLDmic tests/host_hda_access.cpp -o /tmp/host_hda_access
#pragma once
#include <stdint.h>
#include "Regs.hpp"

namespace HdaAccess {

// ---- Register map used by the rules (BAR0 unless noted) --------------------
constexpr uint32_t kGlobalEnd    = 0x80;      // GCAP..DPUBASE: GCTL, WAKEEN, STATESTS, INTCTL,
                                              // INTSTS, SSYNC, CORB/RIRB, ICOI/ICII/ICIS, DPLBASE
constexpr uint32_t kMlSpan       = 0x200;     // ML header + link blocks (LCTL.SPA = link power)
constexpr uint32_t kSdCtlIntMask = 0x1C;      // IOCE | FEIE | DEIE
constexpr uint32_t kSdCtlTagMask = 0xFu << HDA::SD_CTL_TAG_SHIFT;
constexpr uint32_t kSdCtlIdleMask = kSdCtlTagMask | HDA::SD_CTL_RUN | HDA::SD_CTL_SRST;
constexpr uint32_t kSdCtlBytes   = 3;         // SD CTL is bytes 0-2, STS is byte 3
constexpr uint32_t kProcenMask   = 0x3FFFFFFFu;          // PPCTL PROCEN[29:0]
constexpr uint32_t kSpbFcctl     = 0x04;      // SPB capability + 0x04
constexpr uint32_t kSpibBase     = 0x08, kSpibStride = 0x08;
constexpr uint32_t kEm2          = 0x1030, kEm2L1sen = 1u << 13;
constexpr uint32_t kD0i3c        = 0x104A;
// PCI configuration space
constexpr uint32_t kPciPgctl = 0x44, kPciPgctlAdsppgd  = 1u << 2;
constexpr uint32_t kPciCgctl = 0x48, kPciCgctlAdspdcge = 1u << 1;
constexpr uint32_t kPciDevc  = 0x78, kPciDevcNsnpen    = 1u << 11;

constexpr uint32_t kMaxStreams = 30;          // PPCTL has 30 PROCEN bits
constexpr uint32_t kMinStreamsPerDirection = 4;  // headroom above AppleHDA's bottom-up use
constexpr uint32_t kNone = UINT32_MAX;

constexpr uint32_t sdOffset(uint32_t index) { return HDA::SD_BASE + HDA::SD_STRIDE * index; }
constexpr uint32_t sdTag(uint32_t ctl) { return (ctl & kSdCtlTagMask) >> HDA::SD_CTL_TAG_SHIFT; }

// ---- GCAP ------------------------------------------------------------------
struct Gcap {
    uint32_t iss, oss, bss;   // input, output, bidirectional stream counts
    bool addr64;              // 64OK
};
constexpr Gcap decodeGcap(uint16_t g) {
    return Gcap{ (g >> 8) & 0xFu, (g >> 12) & 0xFu, (g >> 3) & 0x1Fu, (g & 1u) != 0 };
}
constexpr uint32_t streamCount(const Gcap &g) { return g.iss + g.oss + g.bss; }
constexpr bool gcapValid(uint16_t g) {
    return g != 0 && g != 0xFFFF && streamCount(decodeGcap(g)) <= kMaxStreams;
}

// The DMIC-safe descriptors (audit section 5). Descriptors are ordered inputs,
// then outputs, then bidirectional; tags are per direction and the tag of the
// n-th descriptor of a direction is n (1-based), as the base driver used.
constexpr uint32_t captureIndex(uint16_t g) {
    return gcapValid(g) && decodeGcap(g).iss >= kMinStreamsPerDirection ? decodeGcap(g).iss - 1 : kNone;
}
constexpr uint32_t captureTag(uint16_t g) { return captureIndex(g) == kNone ? 0 : decodeGcap(g).iss; }
constexpr uint32_t loaderIndex(uint16_t g) {
    return gcapValid(g) && decodeGcap(g).oss >= kMinStreamsPerDirection
               ? decodeGcap(g).iss + decodeGcap(g).oss - 1 : kNone;
}
constexpr uint32_t loaderTag(uint16_t g) { return loaderIndex(g) == kNone ? 0 : decodeGcap(g).oss; }
constexpr uint32_t bit(uint32_t index) { return index < 32 ? 1u << index : 0u; }
constexpr uint32_t allowedStreamMask(uint16_t g) { return bit(captureIndex(g)) | bit(loaderIndex(g)); }

// ---- Fixed-descriptor selection (K5, K8) -----------------------------------
enum class Refusal : uint32_t {
    None = 0,
    BadGcap,        // GCAP unreadable or more than 30 streams
    NoHeadroom,     // fewer than 4 descriptors in the direction
    BadInput,       // caller did not supply every descriptor's CTL
    Unreadable,     // PPCTL or an SD CTL read all-ones (controller in D3/reset)
    NoGprocen,      // PPCTL.GPROCEN = 0: decoupling is not available (K8)
    Busy,           // allowed descriptor has a tag, RUN or SRST set
    Decoupled,      // allowed descriptor already has PROCEN set
    SeenRunning,    // allowed descriptor was observed running
    TagInUse,       // another descriptor of the direction carries the tag
};
constexpr const char *refusalText(Refusal r) {
    switch (r) {
        case Refusal::None:        return "ok";
        case Refusal::BadGcap:     return "GCAP unreadable or invalid";
        case Refusal::NoHeadroom:  return "fewer than 4 descriptors in this direction";
        case Refusal::BadInput:    return "descriptor table incomplete";
        case Refusal::Unreadable:  return "PPCTL or SD CTL reads all-ones";
        case Refusal::NoGprocen:   return "PPCTL.GPROCEN is 0";
        case Refusal::Busy:        return "descriptor has tag/RUN/SRST set";
        case Refusal::Decoupled:   return "descriptor PROCEN already set";
        case Refusal::SeenRunning: return "descriptor was seen running";
        case Refusal::TagInUse:    return "stream tag used by another descriptor";
    }
    return "unknown";
}
struct Selection {
    uint32_t index;   // global descriptor index, kNone if refused
    uint32_t tag;     // stream tag, 0 if refused
    Refusal why;
    constexpr bool ok() const { return why == Refusal::None; }
};

namespace detail {
constexpr Selection refuse(Refusal r) { return Selection{ kNone, 0, r }; }
// Checks only `index`; never looks at another candidate (no fallback).
constexpr Selection fixed(uint16_t gcap, uint32_t index, uint32_t tag, uint32_t dirFirst, uint32_t dirCount,
                          const uint32_t *ctl, uint32_t ctlCount, uint32_t ppctl, uint32_t observed) {
    if (!gcapValid(gcap)) return refuse(Refusal::BadGcap);
    if (index == kNone) return refuse(Refusal::NoHeadroom);
    if (!ctl || ctlCount < streamCount(decodeGcap(gcap))) return refuse(Refusal::BadInput);
    if (ppctl == UINT32_MAX || ctl[index] == UINT32_MAX) return refuse(Refusal::Unreadable);
    if (!(ppctl & HDA::PPCTL_GPROCEN)) return refuse(Refusal::NoGprocen);
    if (ctl[index] & kSdCtlIdleMask) return refuse(Refusal::Busy);
    if (ppctl & bit(index)) return refuse(Refusal::Decoupled);
    if (observed & bit(index)) return refuse(Refusal::SeenRunning);
    for (uint32_t j = dirFirst; j < dirFirst + dirCount; ++j) {
        if (j == index) continue;
        if (ctl[j] == UINT32_MAX) return refuse(Refusal::Unreadable);
        if (sdTag(ctl[j]) == tag) return refuse(Refusal::TagInUse);
    }
    return Selection{ index, tag, Refusal::None };
}
}

// MSI capture: SD[ISS-1] with tag ISS, or a refusal. `ctl` holds the SD CTL of
// every descriptor (global index order), `observed` the "seen running" mask.
constexpr Selection selectCapture(uint16_t gcap, const uint32_t *ctl, uint32_t ctlCount,
                                  uint32_t ppctl, uint32_t observed) {
    return detail::fixed(gcap, captureIndex(gcap), captureTag(gcap), 0, decodeGcap(gcap).iss,
                         ctl, ctlCount, ppctl, observed);
}
// MSI DSP code loader: SD[ISS+OSS-1] with tag OSS, or a refusal.
constexpr Selection selectLoader(uint16_t gcap, const uint32_t *ctl, uint32_t ctlCount,
                                 uint32_t ppctl, uint32_t observed) {
    return detail::fixed(gcap, loaderIndex(gcap), loaderTag(gcap), decodeGcap(gcap).iss, decodeGcap(gcap).oss,
                         ctl, ctlCount, ppctl, observed);
}

// ---- Single-bit read-modify-write (K11) ------------------------------------
// `cur` is always a fresh read of the register; only `mask` bits change.
template <typename T> constexpr T setBits(T cur, T mask) { return static_cast<T>(cur | mask); }
template <typename T> constexpr T clearBits(T cur, T mask) { return static_cast<T>(cur & static_cast<T>(~mask)); }
// Put back only the `mask` bits from `saved`; every other bit keeps its current value.
template <typename T> constexpr T restoreBits(T cur, T saved, T mask) {
    return static_cast<T>((cur & static_cast<T>(~mask)) | (saved & mask));
}
// True if `after` differs from `before` only inside `mask`.
constexpr bool changesOnly(uint32_t before, uint32_t after, uint32_t mask) {
    return ((before ^ after) & ~mask) == 0;
}

// ---- Write guard ------------------------------------------------------------
enum class Policy : uint8_t {
    Shared,     // Acer and legacy TGL/CML paths: denylist only (behaviour unchanged)
    Strict,     // MSI capture service: allowlist = the audit's DMIC-safe set
    ReadOnly,   // MSI observer: no write at all
};
struct Layout {
    Policy policy;
    uint32_t barLength;   // BAR0 length
    uint16_t gcap;        // raw GCAP read by tryInit (0 before)
    uint32_t ppOffset, spbOffset, mlOffset;   // capability offsets, 0 if absent
};

namespace detail {
constexpr bool overlaps(uint64_t off, uint64_t width, uint64_t base, uint64_t len) {
    return off < base + len && base < off + width;
}
constexpr bool exact(uint32_t off, uint32_t width, uint32_t base, uint32_t baseWidth) {
    return base != 0 && off == base && width == baseWidth;
}
constexpr bool sdWriteOk(uint32_t off, uint32_t width, uint32_t value, uint32_t index, uint32_t tag, bool &matched) {
    matched = false;
    if (index == kNone) return false;
    const uint32_t sd = sdOffset(index);
    if (off < sd || uint64_t(off) + width > uint64_t(sd) + HDA::SD_STRIDE) return false;
    matched = true;
    if (off == sd && width == 4)   // CTL+STS: no interrupt enables (K4), own tag or none
        return (value & kSdCtlIntMask) == 0 && (sdTag(value) == 0 || sdTag(value) == tag);
    return off >= sd + kSdCtlBytes;   // no partial CTL writes; STS byte and the rest are fine
}
}

// True if the value of the register at `off` must be read first and passed as
// `current` to bar0WriteAllowed (shared registers checked bit by bit).
constexpr bool bar0NeedsCurrent(const Layout &l, uint32_t off, uint32_t width) {
    return width == 4 && ((l.ppOffset && off == l.ppOffset + HDA::PP_PPCTL) ||
                          (l.spbOffset && off == l.spbOffset + kSpbFcctl) || off == kEm2);
}

constexpr bool bar0WriteAllowed(const Layout &l, uint32_t off, uint32_t width, uint32_t value, uint32_t current) {
    using namespace detail;
    if (l.policy == Policy::ReadOnly) return false;
    if ((width != 1 && width != 2 && width != 4) || off % width) return false;
    if (uint64_t(off) + width > l.barLength) return false;
    if (overlaps(off, width, 0, kGlobalEnd)) return false;                       // K1-K3
    if (l.mlOffset && overlaps(off, width, l.mlOffset, kMlSpan)) return false;   // K2 link power
    const uint32_t ppctl = l.ppOffset ? l.ppOffset + HDA::PP_PPCTL : 0;
    if (ppctl && overlaps(off, width, ppctl, 4) && !exact(off, width, ppctl, 4)) return false;
    if (overlaps(off, width, kEm2, 4) && !exact(off, width, kEm2, 4)) return false;
    if (exact(off, width, kEm2, 4)) return changesOnly(current, value, kEm2L1sen);  // K11
    if (l.policy == Policy::Shared) {
        // GPROCEN and PIE are never the driver's (K8); PROCEN bits are.
        if (exact(off, width, ppctl, 4)) return changesOnly(current, value, kProcenMask);
        return true;
    }
    // Strict: allowlist.
    const uint32_t cap = captureIndex(l.gcap), ldr = loaderIndex(l.gcap), own = allowedStreamMask(l.gcap);
    bool matched = false;
    bool ok = sdWriteOk(off, width, value, cap, captureTag(l.gcap), matched);
    if (matched) return ok;
    ok = sdWriteOk(off, width, value, ldr, loaderTag(l.gcap), matched);
    if (matched) return ok;
    if (exact(off, width, ppctl, 4)) return changesOnly(current, value, own);   // own PROCEN bits only
    if (l.spbOffset) {
        const uint32_t fcctl = l.spbOffset + kSpbFcctl;
        if (exact(off, width, fcctl, 4)) return changesOnly(current, value, own);   // own SPIBE bits only
        if (cap != kNone && exact(off, width, l.spbOffset + kSpibBase + kSpibStride * cap, 4)) return true;
        if (ldr != kNone && exact(off, width, l.spbOffset + kSpibBase + kSpibStride * ldr, 4)) return true;
    }
    return false;   // GTS, other descriptors, PPCH/PPSTS, D0I3C, DPIB, vendor block ...
}

// PCI configuration writes. Only the DSP gating bits (and, outside Strict, the
// DEVC no-snoop bit) may change; Command, PMCSR and everything else never.
constexpr bool pciWriteAllowed(Policy p, uint32_t off, uint32_t width, uint32_t value, uint32_t current) {
    if (p == Policy::ReadOnly) return false;
    if (off == kPciPgctl && width == 4) return changesOnly(current, value, kPciPgctlAdsppgd);
    if (off == kPciCgctl && width == 4) return changesOnly(current, value, kPciCgctlAdspdcge);
    if (off == kPciDevc && width == 2)                                           // K12
        return p == Policy::Shared && changesOnly(current & 0xFFFFu, value & 0xFFFFu, kPciDevcNsnpen);
    return false;
}

// BAR4 (DSP) writes: never the DSP/IPC interrupt enables, so no DSP interrupt
// can reach AppleHDA's MSI vector (K3). The observer writes nothing.
constexpr bool bar4WriteAllowed(Policy p, uint32_t off, uint32_t width) {
    if (p == Policy::ReadOnly || width != 4 || off % 4) return false;
    return off != DSP::ADSPIC && off != DSP::HIPCCTL;
}

}  // namespace HdaAccess
