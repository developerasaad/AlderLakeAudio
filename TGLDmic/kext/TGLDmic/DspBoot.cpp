// Phase 2: boot the cAVS 1.8 (Comet Lake / Cannon Lake) or cAVS 2.5 (Tiger Lake) audio DSP
// with Intel production-signed SOF firmware next to AppleHDA.
// Sequence mirrors Linux sound/soc/sof/intel/hda-loader.c (cl_dsp_init + hda_cl_copy_fw),
// with two deliberate differences:
//   * no stream / IPC interrupts are enabled (the MSI belongs to AppleHDA) - everything is polled;
//   * a spare output stream (highest index) is used for the code loader instead of output 0.
#include "TGLDmic.hpp"
#include "Regs.hpp"
#include "EnhancedChecks.hpp"
#include "AcerDmicProfile.hpp"
#include "MsiDmicProfile.hpp"
#include "Sha256.hpp"
#include "Lifecycle.hpp"
#include "InterfaceInfo.hpp"
#include <IOKit/IOLib.h>

extern "C" const unsigned char kSofTglRi[];
extern "C" const unsigned int kSofTglRiSize;
extern "C" const unsigned char kSofCmlRi[];
extern "C" const unsigned int kSofCmlRiSize;
extern "C" const unsigned char kSofAdlRi[];
extern "C" const unsigned int kSofAdlRiSize;

#define LOG(fmt, ...) logLine(fmt, ##__VA_ARGS__)

namespace {
constexpr uint32_t PCI_PGCTL = 0x44, PCI_PGCTL_ADSPPGD = 1u << 2;
constexpr uint32_t PCI_CGCTL = 0x48, PCI_CGCTL_ADSPDCGE = 1u << 1;
constexpr uint32_t PCI_DEVC  = 0x78; constexpr uint16_t PCI_DEVC_NSNPEN = 1u << 11;
constexpr uint32_t HDA_EM2 = 0x1030, EM2_L1SEN = 1u << 13;
constexpr uint32_t SD_CTL_INT_MASK = 0x1C;                           // IOCE | FEIE | DEIE
// Moved to FailureIsolation.hpp (task 10.4) with the descriptor sequences; values unchanged.
static_assert(FailureIsolation::kSdSts == 0x03 && FailureIsolation::kSdStsMask == 0x1C &&
              FailureIsolation::kLoaderFormat == 0x40, "stream STS / loader format constants");
constexpr uint32_t ROM_IPC_CONTROL = 0x01000000, ROM_IPC_PURGE_FW = 0x00004000;
constexpr uint32_t FSR_MASK = 0x00FFFFFF, FSR_INIT_DONE = 0x1, FSR_FW_ENTERED = 0x5;
constexpr uint32_t CORE0 = 1;                                         // init_core_mask
inline uint32_t SPA(uint32_t m) { return m << 16; }
inline uint32_t CPA(uint32_t m) { return m << 24; }
inline uint32_t CRST(uint32_t m) { return m; }
inline uint32_t CSTALL(uint32_t m) { return m << 8; }
constexpr uint32_t XMAN_MAGIC = 0x6e614d58;                           // "XMan"
constexpr uint32_t VS_D0I3C = 0x104A, D0I3C_I3 = 1u << 2;            // 8-bit
constexpr uint32_t SPB_SPBFCCTL = 0x04, SPB_SPIB_BASE = 0x08, SPB_SPIB_STRIDE = 0x08;  // in SPB capability
constexpr uint32_t VS_DPIB_BASE = 0x1084, VS_DPIB_STRIDE = 0x20;     // DMA position in decoupled mode
// The access guard (HdaAccess.hpp) checks the same registers and bits.
static_assert(PCI_PGCTL == HdaAccess::kPciPgctl && PCI_PGCTL_ADSPPGD == HdaAccess::kPciPgctlAdsppgd &&
              PCI_CGCTL == HdaAccess::kPciCgctl && PCI_CGCTL_ADSPDCGE == HdaAccess::kPciCgctlAdspdcge &&
              PCI_DEVC == HdaAccess::kPciDevc && PCI_DEVC_NSNPEN == HdaAccess::kPciDevcNsnpen &&
              HDA_EM2 == HdaAccess::kEm2 && EM2_L1SEN == HdaAccess::kEm2L1sen &&
              SD_CTL_INT_MASK == HdaAccess::kSdCtlIntMask && SPB_SPBFCCTL == HdaAccess::kSpbFcctl &&
              SPB_SPIB_BASE == HdaAccess::kSpibBase && SPB_SPIB_STRIDE == HdaAccess::kSpibStride &&
              VS_D0I3C == HdaAccess::kD0i3c, "DspBoot register constants must match HdaAccess.hpp");
}

// Task 8.6 hardware fix: a fully scattered firmware buffer (one segment per
// page) still fits one BDL. sof-adl.ri payload: 525056 - 768 = 524288 bytes =
// 128 pages; every shipped image (sof-tgl 525056, sof-cml 557824) is under 1 MiB.
static_assert(DmaSg::worstEntries(525056u - 768u, 0) == 128, "sof-adl.ri payload is 128 pages");
static_assert(DmaSg::worstEntries(1u << 20, 0) <= DmaSg::kMaxEntries, "a 1 MiB firmware fits one BDL");

void TGLDmic::fail(const char *what, uint32_t value) {
    snprintf(bootResult, sizeof(bootResult), "FAIL %s (0x%08x)", what, value);
    LOG("boot: %s", bootResult);
    bootState = 2;
}

bool TGLDmic::pollHda(uint32_t off, uint32_t mask, uint32_t want, uint32_t timeoutUs, uint32_t *last) {
    uint32_t v = 0;
    for (uint32_t t = 0; t <= timeoutUs; t += 10) {
        v = r32(off);
        if (v == 0xFFFFFFFF) break;                     // controller gone (D3/reset)
        if ((v & mask) == want) { if (last) *last = v; return true; }
        IODelay(10);
    }
    if (last) *last = v;
    return false;
}

bool TGLDmic::pollDsp(uint32_t off, uint32_t mask, uint32_t want, uint32_t timeoutUs, uint32_t *last) {
    uint32_t v = 0;
    for (uint32_t t = 0; t <= timeoutUs; t += 100) {
        v = d32(off);
        if (v == 0xFFFFFFFF) break;
        if ((v & mask) == want) { if (last) *last = v; return true; }
        IODelay(100);
    }
    if (last) *last = v;
    return false;
}

void TGLDmic::gating(bool enable) {
    // Register sequence: FailureIsolation::gatingOff / gatingRestore (host-tested).
    // Task 10.2 (audit K11), all profiles: the restore puts back only the one
    // bit this driver changed in each register, from a fresh read, so a change
    // the HDA driver made to any other bit during the session is kept. A
    // register that reads all-ones (function gone) is skipped.
    HdaRegs r = regs();
    if (!enable) {
        if (FailureIsolation::gatingOff(r, gatingState))
            LOG("boot: clock/power gating off (CGCTL 0x%08x PGCTL 0x%08x EM2 0x%08x)",
                gatingState.savedCgctl, gatingState.savedPgctl, gatingState.savedEm2);
    } else if (FailureIsolation::gatingRestore(r, gatingState)) {
        LOG("boot: clock/power gating restored (own bits only: CGCTL 0x%08x PGCTL 0x%08x EM2 0x%08x)",
            pci->configRead32(PCI_CGCTL), pci->configRead32(PCI_PGCTL), r32(HDA_EM2));
    }
}

// PCI DEVC (0x78) bit 11 NSNPEN "no-snoop enable". The DSP ROM needs it SET to load firmware:
// Ventura/AppleHDA leaves DEVC 0x2800 and the boot works; with the bit cleared (HDAUniversal on
// Tahoe, or v0.4.8-0.4.10 which cleared it) the ROM halts right after the FW manifest (FSR 0x80000003).
// Set it for the boot and restore the HDA driver's value afterwards.
// tgldmicsnoop=0: never touch DEVC; =2: set it and leave it set.
void TGLDmic::setNoSnoop(bool on) {
    if (accessPolicy() != HdaAccess::Policy::Shared) {
        // MSI profile (task 10.2, audit K12): DEVC NSNPEN switches the snoop
        // policy of the whole controller, including AppleHDA's playback DMA, so
        // it is never written here (tgldmicsnoop is ignored). bootDsp refuses
        // before any write if the HDA driver left the bit clear.
        if (on) LOG("boot: DEVC 0x%04x read only on the MSI profile", pci->configRead16(PCI_DEVC));
        return;
    }
    int mode = 1;
    PE_parse_boot_argn("tgldmicsnoop", &mode, sizeof(mode));
    if (mode == 0) { if (on) LOG("boot: DEVC 0x%04x left as is (tgldmicsnoop=0)", pci->configRead16(PCI_DEVC)); return; }
    if (on) {
        savedDevc = pci->configRead16(PCI_DEVC);
        devcChanged = !(savedDevc & PCI_DEVC_NSNPEN);
        if (devcChanged) cfgWrite16(PCI_DEVC, savedDevc | PCI_DEVC_NSNPEN);
        LOG("boot: DEVC 0x%04x -> 0x%04x (no-snoop enable %s)", savedDevc, pci->configRead16(PCI_DEVC),
            devcChanged ? "set for the boot" : "already set");
    } else if (devcChanged && mode != 2) {
        uint16_t cur = pci->configRead16(PCI_DEVC);
        cfgWrite16(PCI_DEVC, HdaAccess::restoreBits(cur, savedDevc, PCI_DEVC_NSNPEN));
        LOG("boot: DEVC restored to 0x%04x", pci->configRead16(PCI_DEVC));
        devcChanged = false;
    }
}

// "PreBootRegs": PCI config 0x00-0xFF, HDA 0x000-0x0FF (globals), PP/SPB/ML caps (64 B each) and the
// Intel vendor block 0x1000-0x10FF, as the HDA driver left them. tools/diff-regs.py compares two OSes.
void TGLDmic::snapshotRegs() {
    static const struct { uint16_t base, len; } kHda[] = { {0x000, 0x100}, {0x700, 0x40}, {0x800, 0x40}, {0xC00, 0x40}, {0x1000, 0x100} };
    uint32_t buf[(0x100 + 0x100 + 0x40 * 3 + 0x100) / 4];
    uint32_t n = 0;
    for (uint32_t o = 0; o < 0x100; o += 4) buf[n++] = pci->configRead32(o);
    for (auto &r : kHda)
        for (uint32_t o = r.base; o < r.base + r.len; o += 4) buf[n++] = r32(o);
    if (auto d = OSData::withBytes(buf, n * 4)) { setProperty("PreBootRegs", d); d->release(); }
    LOG("boot: register snapshot saved (PreBootRegs, %u bytes)", n * 4);
}

bool TGLDmic::streamStopReset(uint32_t sd) {
    // FailureIsolation::stopReset: RUN off (300 us, then the 20 ms stalled-DMA
    // drain), STS cleared, SRST pulse (2 x 300 us). Poll bounds are the
    // Lifecycle stop-budget constants (Req 8.3).
    HdaRegs r = regs();
    if (FailureIsolation::stopReset(r, sd)) return true;
    LOG("stream @0x%x: stop/reset failed (CTL 0x%08x)", sd, r32(sd));
    return false;
}

bool TGLDmic::prepareLoaderStream(uint32_t idx, uint32_t tag, size_t fwBytes, uint32_t bdlEntries) {
    uint32_t sd = sdOffset(idx);
    // The BDL (DmaSg::build in bootDsp, task 8.6 hardware fix) is already in
    // bdlBuf: one entry per contiguous run of the scatter-gather firmware
    // buffer, 2..256 entries (two halves when the buffer is one run, as the
    // base), no IOC. The engine reads it only after RUN.
    if (bdlEntries < DmaSg::kMinEntries || bdlEntries > DmaSg::kMaxEntries) { fail("loader BDL entry count", bdlEntries); return false; }
    bdlBuf.sync(); clBuf.sync();
    // FailureIsolation::claimLoader, same register order as the base: decouple
    // (PROCEN, so the DMA goes to the DSP and not the HDA link), stop/reset,
    // program the descriptor, then (Linux hda_data_stream_prepare) SPIB enable
    // with the full size: with SPIB enabled and SPIB = 0 the engine fetches
    // nothing. The claim records each change so the release restores it.
    HdaRegs r = regs();
    if (!FailureIsolation::claimLoader(r, hdaCaps(), ldrClaim, idx, tag, (uint32_t)fwBytes, bdlBuf.iova,
                                       (uint16_t)(bdlEntries - 1))) {
        fail("loader stream reset", r32(sd)); return false;
    }
    if (spbOffset) {
        const uint32_t spib = spbOffset + SPB_SPIB_BASE + SPB_SPIB_STRIDE * idx;
        LOG("boot: SPIB: SPBFCCTL 0x%08x -> 0x%08x, SPIB[%u] %u -> %u, MAXFIFO %u", ldrClaim.spibeSaved,
            r32(spbOffset + SPB_SPBFCCTL), idx, ldrClaim.spibSaved, r32(spib), r32(spib + 4));
    } else {
        LOG("boot: no SPB capability");
    }
    LOG("boot: PPCTL 0x%08x (PROCEN bit %u %s)", r32(ppOffset + HDA::PP_PPCTL), idx,
        (r32(ppOffset + HDA::PP_PPCTL) & (1u << idx)) ? "set" : "NOT set");
    LOG("boot: loader stream %u (sd 0x%x) tag %u, fw %zu bytes in %u segment(s) from @iova 0x%llx, bdl @0x%llx LVI %u",
        idx, sd, tag, fwBytes, clBuf.segments(), (unsigned long long)clBuf.iova, (unsigned long long)bdlBuf.iova,
        bdlEntries - 1);
    return true;
}

// FailureIsolation::releaseClaim: stop/reset, then SPIB, SPIBE, BDL pointers,
// tag and PROCEN back to what they were before the claim (own bits, fresh
// reads). A descriptor that does not stop keeps all of it (stuck).
bool TGLDmic::releaseLoaderStream(uint32_t idx) {
    if (!ldrClaim.active()) return true;
    if (ldrClaim.index != idx) { LOG("boot: loader release for SD%u but SD%u is claimed", idx, ldrClaim.index); idx = ldrClaim.index; }
    HdaRegs r = regs();
    if (FailureIsolation::releaseClaim(r, hdaCaps(), ldrClaim)) return true;
    LOG("boot: loader SD%u did not stop/reset (CTL 0x%08x)", idx, r32(sdOffset(idx)));
    return false;
}

uint32_t TGLDmic::targetCoreMask() const {
    if (platformFamily == kPlatformAlderLake) return CORE0;
    int maskArg = -1;
    if (PE_parse_boot_argn("tgldmiccoremask", &maskArg, sizeof(maskArg)) && maskArg >= 1)
        return (uint32_t)maskArg;
    // On Comet Lake/Cannon Lake (cAVS 1.8), Linux SOF specifies host_managed_cores_mask = 0xF.
    // Tiger Lake uses BIT(0) = 0x1.
    return (platformFamily == kPlatformCometLake) ? 0x0F : CORE0;
}

bool TGLDmic::corePowerUp() {
    uint32_t mask = targetCoreMask();
    dw32(DSP::ADSPCS, d32(DSP::ADSPCS) | SPA(mask));
    uint32_t v = 0;
    if (!pollDsp(DSP::ADSPCS, CPA(mask), CPA(mask), FailureIsolation::kCorePollUs, &v)) {
        // If multi-core power up timed out on CPA, check if core 0 powered up
        if (mask != CORE0 && (v & CPA(CORE0)) == CPA(CORE0)) {
            LOG("boot: core0 powered (CPA 0x%08x), continuing", v);
            return true;
        }
        // Fallback: try core 0 only
        dw32(DSP::ADSPCS, (d32(DSP::ADSPCS) & ~SPA(mask)) | SPA(CORE0));
        if (!pollDsp(DSP::ADSPCS, CPA(CORE0), CPA(CORE0), FailureIsolation::kCorePollUs, &v)) {
            fail("core0 power up (CPA)", v);
            return false;
        }
    }
    LOG("boot: core powered, ADSPCS 0x%08x", v);
    return true;
}

bool TGLDmic::coreRun() {
    dw32(DSP::ADSPCS, d32(DSP::ADSPCS) & ~CRST(CORE0));
    uint32_t v;
    if (!pollDsp(DSP::ADSPCS, CRST(CORE0), 0, FailureIsolation::kCorePollUs, &v)) { fail("core0 leave reset", v); return false; }
    dw32(DSP::ADSPCS, d32(DSP::ADSPCS) & ~CSTALL(CORE0));
    v = d32(DSP::ADSPCS);
    if ((v & (CPA(CORE0) | SPA(CORE0) | CRST(CORE0) | CSTALL(CORE0))) != (CPA(CORE0) | SPA(CORE0))) {
        fail("core0 not running", v); return false;
    }
    LOG("boot: core0 running, ADSPCS 0x%08x", v);
    return true;
}

void TGLDmic::corePowerDown() {
    if (!dsp) return;
    if (!controllerReachable()) {
        // Task 10.4: no BAR4 write to a function that is not in D0 or not
        // decoding memory; the DSP loses power with the controller anyway.
        LOG("boot: DSP power-down skipped: controller not in D0 or not decoding memory");
        setNoSnoop(false);
        return;
    }
    uint32_t mask = targetCoreMask();
    dw32(DSP::ADSPCS, d32(DSP::ADSPCS) | CSTALL(CORE0));
    dw32(DSP::ADSPCS, d32(DSP::ADSPCS) | CRST(CORE0));
    pollDsp(DSP::ADSPCS, CRST(CORE0), CRST(CORE0), FailureIsolation::kCorePollUs);
    dw32(DSP::ADSPCS, d32(DSP::ADSPCS) & ~(SPA(mask) | SPA(CORE0)));
    uint32_t v = 0;
    pollDsp(DSP::ADSPCS, CPA(CORE0), 0, FailureIsolation::kCorePollUs, &v);
    LOG("boot: core powered down, ADSPCS 0x%08x", v);
    setNoSnoop(false);                  // DSP off: give the HDA driver its DEVC back
}

// Firmware integrity check (task 8.4, Requirements 7.6/7.7/7.8).
// Verifies that the firmware image actually used (the full `size` bytes, before
// the extended-manifest skip) has a SHA-256 equal to the hash pinned for the
// selected hardware profile. IOKit has no libcrypto, so the digest is computed
// with the embedded Sha256 routine over the in-kernel image bytes.
//   * match    -> returns true; the caller loads the image UNMODIFIED (Req 7.8).
//   * mismatch -> logs expected-vs-actual (hash and, if wrong, size), sets the
//                 failure state via fail(), and returns false so the caller
//                 refuses to boot the DSP and performs NO DSP/HDA write (Req 7.7).
// The pinned hash/size come from the matched profile (e.g. MsiDmic::firmwareSha256),
// never a global constant, so each profile gates on its own firmware identity.
bool TGLDmic::verifyFirmwareIntegrity(const unsigned char *fw, size_t size,
                                      size_t pinnedSize, const char *pinnedSha256,
                                      const char *profile) {
    if (!fw || !pinnedSha256) { fwIntegrityState = InterfaceInfo::kFwRejected; fail("firmware integrity: no image/pin", 0); return false; }
    // Size must match the pinned size exactly before hashing (a wrong size is
    // already a mismatch; refuse without touching the DSP).
    if (size != pinnedSize) {
        LOG("boot: %s firmware integrity FAIL: size %zu != pinned %zu", profile, size, pinnedSize);
        fwIntegrityState = InterfaceInfo::kFwRejected;
        fail("firmware size mismatch", (uint32_t)size);
        return false;
    }
    uint8_t digest[32];
    Sha256::hash(reinterpret_cast<const uint8_t *>(fw), size, digest);
    char got[65];
    Sha256::toHex(digest, got);
    if (!Sha256::equalsHex(digest, pinnedSha256)) {
        LOG("boot: %s firmware integrity FAIL: SHA-256 mismatch", profile);
        LOG("boot:   expected %s", pinnedSha256);
        LOG("boot:   actual   %s", got);
        setProperty("FirmwareIntegrity", "FAIL (SHA-256 mismatch)");
        setProperty("FirmwareSha256Expected", pinnedSha256);
        setProperty("FirmwareSha256Actual", got);
        fwIntegrityState = InterfaceInfo::kFwRejected;
        fail("firmware SHA-256 mismatch", 0);
        return false;
    }
    LOG("boot: %s firmware integrity OK: SHA-256 %s (%zu bytes) matches pinned hash", profile, got, size);
    setProperty("FirmwareIntegrity", "OK");
    setProperty("FirmwareSha256Verified", got);
    fwIntegrityState = InterfaceInfo::kFwVerified;
    return true;
}

// FailureIsolation::unwind adapter for the end of bootDsp (task 10.4).
struct TGLDmic::BootOps {
    TGLDmic *self;
    uint32_t idx;
    bool adl;
    const char *stuckWhy {nullptr};
    bool stopCapture() { return true; }               // the boot never claims the capture descriptor
    bool stopLoader() {
        // ADL: RUN must clear within 20 ms after the load before anything is released.
        if (adl && !self->pollHda(self->sdOffset(idx), HDA::SD_CTL_RUN, 0, FailureIsolation::kLoaderRunClearUs)) {
            self->ldrClaim.stuck = true;
            stuckWhy = "loader RUN stuck; reboot required, DMA retained";
            return false;
        }
        if (!self->releaseLoaderStream(idx)) { stuckWhy = "loader reset failed; reboot required, DMA retained"; return false; }
        return true;
    }
    FailureIsolation::DspOff dspOff() {
        self->corePowerDown();                          // also hands DEVC back (Shared policy)
        if (!self->dsp || !self->controllerReachable()) return FailureIsolation::DspOff::Off;   // left to the power loss
        const uint32_t cs = self->d32(DSP::ADSPCS);
        return (cs != UINT32_MAX && (cs & CPA(CORE0))) ? FailureIsolation::DspOff::Stuck : FailureIsolation::DspOff::Off;
    }
    void restoreGating() { self->gating(true); self->setNoSnoop(false); }
    void releaseCaptureDma() {}
    void releaseLoaderDma() { self->clBuf.release(); self->bdlBuf.release(); }
    void releasePower() {}                              // Lifecycle::abandonBoot drops the power request
};

bool TGLDmic::bootDsp() {
    const bool adl = platformFamily == kPlatformAlderLake;
    // Only an explicitly authorized, exact PCI candidate may attempt the ADL ROM
    // test: the Acer boot profile (adlBootOnly) or the opted-in MSI capture
    // service (msiService). The MSI boot is on-demand only: it is reached from
    // gatedStart after the IPC3-script guard passes (task 8.6), and refused here
    // too while the script is pending, before any DSP/HDA/firmware access.
    if (loaderQuarantined) { fail("loader or DSP quarantined by an earlier failure; reboot required", 0); return false; }
    if ((adl && !adlBootOnly && !msiService) || platformFamily == kPlatformUnknown) {
        fail("unsupported firmware platform", 0);
        return false;
    }
    if (msiService && !Lifecycle::msiStartAllowed(MsiDmic::ipc3ScriptAvailable)) {
        fail("MSI IPC3 script pending (task 13.3)", 0);
        return false;
    }
    lastBootFailed = bootState == 2;   // a failed boot stays at 2 until the next attempt
    bootState = 0;
    bootAttempts++;
    LOG("boot: === phase 2 DSP boot attempt (%s) ===", platformName());
    if (!ready || !memoryDecoded() || !inD0()) { fail("controller not ready", 0); return false; }
    if (!ppOffset || !numOut || numIn + numOut > 30) { fail("invalid PP or stream count", numOut); return false; }
    if (msiService) {
        // Task 10.2 MSI preconditions, all checked by reads before any DSP,
        // HDA or PCI write (Requirements 9.1-9.4).
        if (guardRejects) { fail("MSI: access guard refused a write earlier", guardRejects); return false; }
        // K12: the DSP ROM needs DEVC.NSNPEN = 1. DEVC is controller-wide and
        // the HDA driver's, so the MSI profile never sets it; it refuses instead.
        const uint16_t devc = pci->configRead16(PCI_DEVC);
        setProperty("PciDEVC", devc, 16);
        setProperty("PciDevcNoSnoop", (devc & PCI_DEVC_NSNPEN) != 0);
        if (devc == 0xFFFF || !(devc & PCI_DEVC_NSNPEN)) {
            fail("MSI: DEVC no-snoop (NSNPEN) clear; DEVC not written", devc); return false;
        }
        // K5/K8: only SD[ISS+OSS-1], idle, with PPCTL.GPROCEN = 1. No fallback.
        const HdaAccess::Selection sel = msiSelect(true);
        if (!sel.ok()) {
            char what[80];
            snprintf(what, sizeof(what), "MSI loader SD[ISS+OSS-1] refused: %s", HdaAccess::refusalText(sel.why));
            fail(what, HdaAccess::loaderIndex(gcapRaw)); return false;
        }
        // The DSP is booted only for capture: do not power it if the capture
        // descriptor SD[ISS-1] is not available either (startService re-checks).
        const HdaAccess::Selection cap = msiSelect(false);
        if (!cap.ok()) {
            char what[80];
            snprintf(what, sizeof(what), "MSI capture SD[ISS-1] refused: %s", HdaAccess::refusalText(cap.why));
            fail(what, HdaAccess::captureIndex(gcapRaw)); return false;
        }
    }
    const uint32_t rejectsAtEntry = guardRejects;
    if (!dsp) {
        bar4 = pci->mapDeviceMemoryWithRegister(kIOPCIConfigBaseAddress4);
        if (!bar4) { fail("map BAR4", 0); return false; }
        dsp = reinterpret_cast<volatile uint8_t *>(bar4->getVirtualAddress());
    }
    if (!bar4 || bar4->getLength() < DSP::MBOX_DOWN + 256u) { fail("BAR4 too small", 0); return false; }
    uint32_t adspcs = d32(DSP::ADSPCS);
    LOG("boot: ADSPCS 0x%08x PPCTL 0x%08x before boot", adspcs, r32(ppOffset + HDA::PP_PPCTL));
    if (adspcs == 0xFFFFFFFF) { fail("ADSPCS unreadable", adspcs); return false; }
    if (adl && (adspcs & (CPA(0xF) | SPA(0xF)))) { fail("DSP already owned or powered", adspcs); return false; }
    if (adspcs & CPA(CORE0)) { LOG("boot: core0 already powered - resetting first"); corePowerDown(); }

    // Select firmware according to detected platform family or user boot-arg override
    const unsigned char *fwData = nullptr;
    unsigned int fwTotalSize = 0;
    const char *fwName = nullptr;

    char fwArg[16] = {};
    if (adl) {
        fwData = kSofAdlRi; fwTotalSize = kSofAdlRiSize; fwName = "sof-adl.ri (pinned Intel SOF 2.2)";
    } else if (PE_parse_boot_argn("tgldmicfw", fwArg, sizeof(fwArg))) {
        if (strcmp(fwArg, "cml") == 0 || strcmp(fwArg, "cnl") == 0) {
            fwData = kSofCmlRi; fwTotalSize = kSofCmlRiSize; fwName = "sof-cml.ri (manual)";
        } else if (strcmp(fwArg, "tgl") == 0) {
            fwData = kSofTglRi; fwTotalSize = kSofTglRiSize; fwName = "sof-tgl.ri (manual)";
        }
    }

    if (!fwData) {
        if (platformFamily == kPlatformCometLake) {
            fwData = kSofCmlRi; fwTotalSize = kSofCmlRiSize; fwName = "sof-cml.ri (cAVS 1.8 Comet Lake)";
        } else {
            fwData = kSofTglRi; fwTotalSize = kSofTglRiSize; fwName = "sof-tgl.ri (cAVS 2.5 Tiger Lake)";
        }
    }

    // Firmware: skip the SOF extended manifest ("XMan" header, full_size at +4)
    if (!fwData || fwTotalSize < 8 || (adl && fwTotalSize != 525056u)) { fail("missing firmware", fwTotalSize); return false; }
    const uint32_t *w = reinterpret_cast<const uint32_t *>(fwData);
    size_t skip = (w[0] == XMAN_MAGIC) ? w[1] : 0;
    if (skip >= fwTotalSize || (adl && (skip != 768 || w[0] != XMAN_MAGIC))) { fail("bad firmware manifest", (uint32_t)skip); return false; }
    size_t fwBytes = fwTotalSize - skip;
    LOG("boot: %s, %u bytes total, payload %zu bytes after %zu-byte ext manifest", fwName, fwTotalSize, fwBytes, skip);

    // Firmware integrity (Req 7.6/7.7/7.8): before any DMA copy, DSP or HDA
    // write, verify the whole firmware image SHA-256 equals the hash pinned for
    // the selected profile. The MSI profile keys the check off its own pinned
    // hash/size (MsiDmic::firmwareSha256 / firmwareBytes), not a global constant.
    // On mismatch bootDsp refuses here: nothing has been written to the DSP/HDA
    // and no DMA buffer has been allocated yet. The Acer firmware path is left
    // exactly as it was (its existing size/manifest/ABI checks still apply).
    if (adl && msiCandidate &&
        !verifyFirmwareIntegrity(fwData, fwTotalSize, MsiDmic::firmwareBytes,
                                 MsiDmic::firmwareSha256, "MSI")) {
        return false;
    }

    // Spare output stream: highest output descriptor (AppleHDA starts from output 0)
    uint32_t outIdx = numOut - 1, idx = numIn + outIdx, tag = outIdx + 1;
    if (adl) {
        // No ownership API for shared HDA: reject descriptors with a tag, RUN, reset, PROCEN or prior RUN.
        bool found = false;
        if (msiService) {
            // MSI (task 10.2, audit K5): the one allowed loader descriptor, never a lower one.
            const HdaAccess::Selection sel = msiSelect(true);
            if (sel.ok()) { idx = sel.index; tag = sel.tag; found = true; }
        } else {
            // Acer: unchanged scan from the highest output down.
            for (uint32_t n = numOut; n > 0; --n) {
                const uint32_t candidate = numIn + n - 1;
                if (Enhanced::idleStream(r32(sdOffset(candidate)), r32(ppOffset + HDA::PP_PPCTL), everRunning, candidate)) {
                    idx = candidate; tag = n; found = true; break;
                }
            }
        }
        if (!found || !spbOffset || spbOffset + SPB_SPIB_BASE + SPB_SPIB_STRIDE * idx + 8 > bar0->getLength()) {
            fail("no idle loader or SPIB", idx); return false;
        }
        if (!(pci->configRead16(kIOPCIConfigCommand) & kIOPCICommandBusMaster) || (r8(VS_D0I3C) & D0I3C_I3)) {
            fail("HDA bus mastering off or in D0i3", idx); return false;
        }
    }
    if ((r32(sdOffset(idx)) & HDA::SD_CTL_RUN) && !(r32(ppOffset + HDA::PP_PPCTL) & (1u << idx))) {
        fail("spare output stream in use by the HDA driver", idx); return false;
    }

    // Task 8.6 hardware fix: the firmware buffer is scatter-gather below 4 GB
    // (DmaBuffer.hpp, DmaSg.hpp; Linux hda_cl_prepare uses SNDRV_DMA_TYPE_DEV_SG).
    // The base allocated it physically contiguous and, after some uptime, every
    // on-demand start failed here (kmem_alloc_contig found no 128-page run below
    // 4 GB). Each boot allocates it again and bootDsp frees it at the end, as
    // before, so no DMA buffer outlives the session (Req 8.11). The BDL is built
    // and checked here, before any DSP, HDA or PCI write: a refusal writes nothing.
    if (!clBuf.alloc(pci, fwBytes, DmaSg::kMaxSegments) || !bdlBuf.alloc(pci, DmaSg::kBdlBytes)) {
        const uint32_t which = clBuf.mem ? 1u : 0u;   // 0: firmware buffer, 1: BDL page
        clBuf.release(); bdlBuf.release();
        fail("DMA alloc (<4GB scatter-gather)", which); return false;
    }
    memcpy(clBuf.virt, fwData + skip, fwBytes);
    const DmaSg::Built ldrBdl = DmaSg::build(clBuf.list, fwBytes, 0, reinterpret_cast<DmaSg::Bdle *>(bdlBuf.virt),
                                             DmaSg::kMaxEntries);
    if (ldrBdl.error != DmaSg::Error::None) {
        LOG("boot: loader BDL refused: %s (%u segments)", DmaSg::errorText(ldrBdl.error), clBuf.segments());
        clBuf.release(); bdlBuf.release();
        fail("loader BDL refused", (uint32_t)ldrBdl.error); return false;
    }
    {
        IOMapper *m = IOMapper::copyMapperForDevice(pci);
        LOG("boot: DMA device mapper %s, mode %s, fw phys 0x%llx -> bus 0x%llx, %u segment(s), %u BDL entries",
            m ? m->getMetaClass()->getClassName() : "none", clBuf.physical ? "physical" : "mapped",
            (unsigned long long)clBuf.mem->getPhysicalSegment(0, nullptr, kIOMemoryMapperNone),
            (unsigned long long)clBuf.iova, clBuf.segments(), ldrBdl.entries);
        OSSafeReleaseNULL(m);
    }

    if (adl && (!memoryDecoded() || !inD0() || !Enhanced::idleStream(r32(sdOffset(idx)), r32(ppOffset + HDA::PP_PPCTL), everRunning, idx) ||
                (msiService && msiSelect(true).index != idx))) {
        clBuf.release(); bdlBuf.release(); fail("loader no longer idle", idx); return false;
    }
    // DMA needs PCI bus mastering; AppleHDA may only enable it while it plays.
    uint16_t cmd = pci->configRead16(kIOPCIConfigCommand);
    bool forcedBme = false;
    if (adl && (!(cmd & kIOPCICommandBusMaster) || (r8(VS_D0I3C) & D0I3C_I3))) {
        clBuf.release(); bdlBuf.release(); fail("controller power changed", cmd); return false;
    }
    // PCI Command belongs to IOPCIFamily/AppleHDA: only the legacy (Shared) path may ever force
    // BME. ADL (Acer, MSI) already refused above when BME is off (audit K13).
    if (!(cmd & kIOPCICommandBusMaster) && accessPolicy() == HdaAccess::Policy::Shared) {
        pci->setBusMasterEnable(true); forcedBme = true;
        LOG("boot: bus master was OFF (CMD 0x%04x) - enabled for the boot", cmd);
    }
    uint8_t d0i3 = r8(VS_D0I3C);
    if (d0i3 & D0I3C_I3) {
        w8(VS_D0I3C, d0i3 & ~D0I3C_I3);
        LOG("boot: controller was in D0i3 (D0I3C 0x%02x) - cleared", d0i3);
    }
    if (!adl && !regSnapTaken) { snapshotRegs(); regSnapTaken = true; }   // state left by the HDA driver, for OS diffs
    setNoSnoop(true);
    gating(false);
    bool ok = false;
    uint32_t v = 0;
    do {
        if (!prepareLoaderStream(idx, tag, fwBytes, ldrBdl.entries)) break;
        // cl_dsp_init step 1..4
        if (!corePowerUp()) break;
        dw32(DSP::HIPCIDR, DSP::IPC_BUSY | ROM_IPC_CONTROL | ROM_IPC_PURGE_FW | ((tag - 1) << 9));
        if (!coreRun()) break;
        if (!pollDsp(DSP::HIPCIDA, DSP::IPC_DONE, DSP::IPC_DONE, FailureIsolation::kRomIpcAckUs, &v)) { fail("ROM IPC ack (HIPCIDA)", v); break; }
        dw32(DSP::HIPCIDA, d32(DSP::HIPCIDA) | DSP::IPC_DONE);               // W1C
        if (!pollDsp(DSP::ROM_STATUS, FSR_MASK, FSR_INIT_DONE, FailureIsolation::kRomInitUs, &v)) { fail("ROM init done", v); break; }
        LOG("boot: ROM init done, FSR 0x%08x", v);
        // hda_cl_copy_fw: run the stream, wait for FW_ENTERED, stop
        uint32_t sd = sdOffset(idx), dpib = VS_DPIB_BASE + VS_DPIB_STRIDE * idx;
        LOG("boot: pre-run CMD 0x%04x INTCTL 0x%08x SD CTL 0x%08x CBL %u LVI %u FMT 0x%04x BDP 0x%08x%08x",
            pci->configRead16(kIOPCIConfigCommand), r32(HDA::INTCTL), r32(sd), r32(sd + HDA::SD_CBL),
            r16(sd + HDA::SD_LVI), r16(sd + HDA::SD_FMT), r32(sd + HDA::SD_BDPU), r32(sd + HDA::SD_BDPL));
        // Acer/legacy: same bits Linux sets (RUN + IOCE/FEIE/DEIE); INTCTL stays untouched.
        // MSI (task 10.2, audit K4): RUN only, interrupt enables off, as the capture path does,
        // so a loader FIFO/descriptor error can never raise a stream interrupt on AppleHDA's MSI.
        w32(sd, r32(sd) | HDA::SD_CTL_RUN | (msiService ? 0u : SD_CTL_INT_MASK));
        // Trace FSR state/module/halted changes until FW_ENTERED, HALTED or 3 s. The wait field toggles
        // (wait 5 = DMA buffer full) every ~32 KB during the load: count those, don't log them.
        uint32_t lastFsr = d32(DSP::ROM_STATUS), t = 0, waitToggles = 0;
        // Task 13.2 (Req 12.4): every on-demand start boots the DSP again, and
        // these lines carry timings, so the rate limit would not catch them.
        // The per-change trace runs on the first boot since load and after a
        // failed boot; other boots log the trace-end summary only.
        const bool traceFsr = bootAttempts == 1 || lastBootFailed;
        if (traceFsr) LOG("boot: t=0us FSR 0x%08x", lastFsr);
        while (t < FailureIsolation::kFwLoadTraceUs) {
            IODelay(20); t += 20;
            uint32_t f = d32(DSP::ROM_STATUS);
            if (f == lastFsr) continue;
            bool onlyWait = ((f ^ lastFsr) & ~0x0F000000u) == 0;
            lastFsr = f;
            if (onlyWait) { waitToggles++; continue; }
            if (traceFsr && logRing && logRing->getCount() < 120)
                LOG("boot: t=%uus FSR 0x%08x (mod %u wait %u state 0x%x%s) DPIB %u, %u wait toggles", t, f, (f >> 28) & 7,
                    (f >> 24) & 0xF, f & FSR_MASK, (f & 0x80000000u) ? " HALTED" : "", r32(dpib), waitToggles);
            if ((f & FSR_MASK) == FSR_FW_ENTERED || (f & 0x80000000u)) break;
        }
        LOG("boot: trace end t=%uus FSR 0x%08x DPIB %u, %u wait toggles", t, lastFsr, r32(dpib), waitToggles);
        bool entered = pollDsp(DSP::ROM_STATUS, FSR_MASK, FSR_FW_ENTERED, FailureIsolation::kFwEnteredUs, &v);
        uint32_t lpib = r32(sd + HDA::SD_LPIB), dp = r32(dpib), ctl = r32(sd);
        w32(sd, r32(sd) & ~(HDA::SD_CTL_RUN | SD_CTL_INT_MASK));
        if (!entered) {
            fail("FW_ENTERED", v);
            // ROM error code (HDA_DSP_SRAM_REG_ROM_ERROR): 40 CSE error, 41 CSE wrong response,
            // 42 IMR too small, 43 base FW not found, 44 CSE validation failed, 45 IPC fatal ...
            LOG("boot: ROM error code %u (0x%08x)", d32(DSP::ROM_STATUS + 4), d32(DSP::ROM_STATUS + 4));
            LOG("boot: SRAM 0x80000: %08x %08x %08x %08x %08x %08x %08x %08x",
                d32(0x80000), d32(0x80004), d32(0x80008), d32(0x8000C), d32(0x80010), d32(0x80014), d32(0x80018), d32(0x8001C));
            LOG("boot: HIPCTDR 0x%08x HIPCTDD 0x%08x HIPCIDR 0x%08x HIPCIDA 0x%08x ADSPCS 0x%08x",
                d32(DSP::HIPCTDR), d32(DSP::HIPCTDD), d32(DSP::HIPCIDR), d32(DSP::HIPCIDA), d32(DSP::ADSPCS));
            LOG("boot: loader CTL 0x%08x LPIB %u DPIB %u of %zu, INTSTS 0x%08x, GCTL 0x%08x", ctl, lpib, dp, fwBytes,
                r32(HDA::INTSTS), r32(HDA::GCTL));
            break;
        }
        LOG("boot: code loader FW_ENTERED, FSR 0x%08x, LPIB %u DPIB %u", v, lpib, dp);
        // FW_READY arrives as a DSP->host IPC in HIPCTDR
        if (!pollDsp(DSP::HIPCTDR, DSP::IPC_BUSY, DSP::IPC_BUSY, FailureIsolation::kFwReadyUs, &v)) { fail("FW_READY (HIPCTDR)", v); break; }
        uint32_t msg = v & 0x7FFFFFFF;
        uint32_t hdr0 = d32(DSP::MBOX_UP), hdr1 = d32(DSP::MBOX_UP + 4);
        LOG("boot: DSP message 0x%08x, mailbox hdr size %u cmd 0x%08x", msg, hdr0, hdr1);
        // Copy version before acknowledging the DSP, which may reuse the mailbox.
        uint32_t abi = (adl && hdr0 >= 68 && hdr0 <= 4096) ? d32(DSP::MBOX_UP + 64) : 0;
        dw32(DSP::HIPCTDR, v | DSP::IPC_BUSY);                           // W1C: accept
        dw32(DSP::HIPCTDA, d32(DSP::HIPCTDA) | DSP::IPC_DONE);              // done
        if (adl) {
            // sof_ipc_fw_ready.version.abi_version at byte 64 (Linux include/sound/sof/info.h).
            setProperty("FirmwareABI", abi, 32);
            // Each profile checks its own FW_READY ABI (MSI: 3:22:1, confirmed by the MSI trace).
            const uint32_t wantAbi = msiCandidate ? MsiDmic::firmwareAbi : AcerDmic::firmwareAbi;
            if (abi != wantAbi) { fail("FW_READY ABI mismatch", abi); break; }
        }
        if (msg != DSP::FW_READY || (adl && (hdr0 < 68 || hdr0 > 4096 || hdr1 != DSP::FW_READY))) { fail("unexpected first DSP message", msg); break; }
        // Task 10.4: a write the MSI guard dropped during this boot means the
        // sequence did not run as written. Refuse; the latch holds until reboot.
        if (msiService && guardRejects != rejectsAtEntry) { fail("MSI: access guard refused a write during the boot", guardRejects); break; }
        ok = true;
    } while (false);

    // Task 10.4: one teardown for success and failure (FailureIsolation::unwind).
    // 1. The loader descriptor is always released. If its DMA does not stop,
    //    it is quarantined until reboot with its programming and its memory
    //    (never unmap buffers the device may still DMA into), and the boot fails.
    BootOps bops {this, idx, adl};
    FailureIsolation::Held lh {};
    lh.loader = true;
    lh.loaderDma = true;
    if (FailureIsolation::unwind(bops, lh).loaderStuck) {
        loaderQuarantined = true;
        fail(bops.stuckWhy ? bops.stuckWhy : "loader stuck; reboot required, DMA retained", idx);
        ok = false;
    }
    if (ok) {
        snprintf(bootResult, sizeof(bootResult), "OK FW_READY");
        bootState = 1;
        LOG("boot: SUCCESS - SOF firmware running (FW_READY)");
        if (captureRequested) {
            if (adl) captureAcer(); else captureTest();
        }
        if (captureQuarantined) { fail("capture DMA quarantined; reboot required", 0); ok = false; }
    }
    // 2. Unless the service keeps the DSP running, the DSP is powered down and
    //    the gating bits (and DEVC on the Shared policy) go back, also after a
    //    quarantine. BME and D0i3 (legacy only) follow.
    const bool stayUp = ok && keepRunning;     // service mode: DSP keeps running, gating stays off
    if (!stayUp) {
        FailureIsolation::Held dh {};
        dh.dsp = true;
        dh.gating = gatingState.off;
        if (FailureIsolation::unwind(bops, dh).dsp == FailureIsolation::DspOff::Stuck) {
            // Keep the first failure as the reason; the latch is reported either way.
            if (ok) fail("DSP core 0 did not power down; reboot required", d32(DSP::ADSPCS));
            else LOG("boot: DSP core 0 did not power down (ADSPCS 0x%08x); reboot required", d32(DSP::ADSPCS));
            loaderQuarantined = true;
            ok = false;
        }
    }
    if (forcedBme && !stayUp) pci->setBusMasterEnable(false);
    if ((d0i3 & D0I3C_I3) && !stayUp) w8(VS_D0I3C, d0i3);
    LOG("boot: PPCTL 0x%08x after boot, AppleHDA streams untouched", r32(ppOffset + HDA::PP_PPCTL));
    return ok;
}
