#include "TGLDmic.hpp"
#include "Regs.hpp"
#include "EnhancedChecks.hpp"
#include "MsiDmicProfile.hpp"
#include "Lifecycle.hpp"
#include "NhltCheck.hpp"
#include "TGLDmicShared.h"
#include <IOKit/IOLib.h>
#include <IOKit/acpi/IOACPIPlatformExpert.h>
#include <IOKit/acpi/IOACPIPlatformDevice.h>
#include <libkern/version.h>
#include <kern/clock.h>

extern "C" const unsigned char kSofAdlRi[];
extern "C" const unsigned int kSofAdlRiSize;

// One-profile rule (Requirement 7.3): the Acer and MSI gates key on mutually
// exclusive subsystem words, so a single configRead32(0x2C) can satisfy at most
// one of adlBootCandidate / msiBootCandidate. Lock that invariant at compile
// time. See EnhancedChecks.hpp Enhanced::atMostOneProfile and tools/msi_gate.py.
static_assert(0x16161025u != 0x13FE1462u,
              "Acer and MSI PCI subsystem words must be distinct for the one-profile rule");

#define super IOService
OSDefineMetaClassAndStructors(TGLDmic, IOService)

#include <stdarg.h>
#define LOG(fmt, ...) logLine(fmt, ##__VA_ARGS__)
static constexpr unsigned kLogLines = 128;

static constexpr uint32_t kPollMs = 2000;      // stream observation interval
static constexpr uint32_t kPollCount = 90;     // 3 minutes, then stop polling

static bool bootArg(const char *name) {
    char buf[16];
    return PE_parse_boot_argn(name, buf, sizeof(buf));
}

static IOPMPowerState gPowerStates[2] = {
    { kIOPMPowerStateVersion1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 },
    { kIOPMPowerStateVersion1, kIOPMPowerOn | kIOPMDeviceUsable, kIOPMPowerOn, kIOPMPowerOn, 0, 0, 0, 0, 0, 0, 0, 0 },
};

// Become a power child of the HDA driver, but only once it has attached (v0.4.4 joined the PCI device at
// load time, before AppleHDA, and the function idled before AppleHDA could initialize it). While we hold
// state 1 the HDA driver cannot enter its idle state, in which it holds the controller in reset (CRST=0)
// and the DSP loses everything. Never joins the PCI device directly.
void TGLDmic::joinPowerParent() {
    if (pmJoined || !serviceMode) return;
    IOService *parent = nullptr;
    if (OSIterator *it = pci->getChildIterator(gIOServicePlane)) {
        while (OSObject *o = it->getNextObject()) {
            IOService *s = OSDynamicCast(IOService, o);
            if (!s || s == this || s->isInactive()) continue;
            const char *cn = s->getMetaClass()->getClassName();
            if (cn && strnstr(const_cast<char *>(cn), "HDA", 64)) { parent = s; break; }
        }
        it->release();
    }
    if (!parent) {                                    // retry from the timer (every 2 s), give up after 60 s
        if (++pmSearchTicks == 30) { LOG("PM: no HDA driver on this controller - no power hold (unsupported setup)"); pmSearchTicks = 1000; }
        return;
    }
    // Only AppleHDA idles the controller into reset while it stays the PCI device's driver; that is
    // what the power hold is for. HDAUniversal keeps the controller up by itself, and a power child
    // asking for "off" made it power the function down to D3 (audio out lost, v0.4.8 on Tahoe).
    // tgldmicpm=1 forces joining, tgldmicpm=0 never joins.
    const char *pcn = parent->getMetaClass()->getClassName();
    int pmArg = -1;
    PE_parse_boot_argn("tgldmicpm", &pmArg, sizeof(pmArg));
    bool join = pmArg == 1 || (pmArg != 0 && strnstr(const_cast<char *>(pcn), "AppleHDA", 64));
    if (!join) {
        LOG("PM: HDA driver is %s - not joining its power tree (it keeps the controller powered)%s", pcn,
            pmArg == 0 ? " [tgldmicpm=0]" : "");
        pmSearchTicks = 1000;
        return;
    }
    PMinit();
    parent->joinPMtree(this);
    if (registerPowerDriver(this, gPowerStates, 2) != kIOReturnSuccess) {
        PMstop();
        LOG("PM: registerPowerDriver failed - running without power holds");
        pmSearchTicks = 1000;
        return;
    }
    pmParent = parent; pmParent->retain();
    pmJoined = true;
    changePowerStateTo(0);                             // idle until a client records
    LOG("PM: power child of %s (power state %u)", parent->getMetaClass()->getClassName(), (unsigned)parent->getPowerState());
}

// Task 10.3 (Requirements 9.6, 9.7). TGLDmic is a power child of the HDA
// driver object (AppleHDAController), which is the power child of the HDEF
// IOPCIDevice. When system sleep lowers that power domain while we hold state
// 1, IOKit calls this with state 0 before the HDA driver's own setPowerState,
// and the parent waits for our acknowledgement. The quiesce (gatedSleep: stop
// capture DMA, DSP off, power hold released) runs synchronously on our gate
// and is bounded (SleepWake::quiesceWorstUs), so returning kIOPMAckImplied
// means "done". State 0 after our own releasePower (pmWanted false) is the
// normal idle drop and needs nothing. Wake: no call reaches us (our request
// is 0 by then); the next client start asks for power again.
IOReturn TGLDmic::setPowerState(unsigned long state, IOService *) {
    const unsigned long old = pmState;
    if (state == 0 && old == 1 && pmWanted && gate) {
        powerLossPending = true;      // a start holding the gate stops at its next step
        pmState = 0;
        gate->runAction(gatedSleep);  // clears powerLossPending
        return kIOPMAckImplied;
    }
    pmState = state;
    return kIOPMAckImplied;
}

const char *TGLDmic::platformName() const {
    switch (platformFamily) {
        case kPlatformCometLake: return "Comet Lake / Cannon Lake (cAVS 1.8)";
        case kPlatformTigerLake: return "Tiger Lake (cAVS 2.5)";
        case kPlatformAlderLake: return "Alder Lake (cAVS 2.5 candidate, PCI-only)";
        default: return "Unknown";
    }
}

// ---- MSI profile hardware gate (task 8.3, Requirements 7.1, 7.3, 7.4, 7.5) ----
// The canonical predicate is tools/msi_gate.py; the pure checks live in
// EnhancedChecks.hpp (Enhanced::msiBootCandidate / msiNhltEp0Match). This file
// only reads the hardware identity and the NHLT and feeds those pure checks.

// A 16-bit id read from an IORegistry property (OSData little-endian, or OSNumber).
// This is the registry-REPORTED id, which OpenCore DeviceProperties injection can
// spoof; the hardware-read id comes from configRead32 (physical PCI config space).
// Requirement 7.5 records both so a spoof is visible, never silently trusted.
static uint32_t registryId16(IOService *p, const char *key) {
    OSObject *o = p ? p->getProperty(key) : nullptr;
    if (auto d = OSDynamicCast(OSData, o)) {
        uint32_t v = 0; unsigned n = d->getLength();
        if (n > 4) n = 4;
        if (const void *b = d->getBytesNoCopy()) memcpy(&v, b, n);  // little-endian
        return v & 0xFFFFu;
    }
    if (auto num = OSDynamicCast(OSNumber, o)) return (uint32_t)(num->unsigned32BitValue() & 0xFFFFu);
    return 0xFFFFu;   // absent / unknown
}

// The NHLT header validation, the EP0 walk (tools/nhlt.py layout) and the
// ACPI-before-registry source rule are pure and host-tested: NhltCheck.hpp,
// tests/host_nhlt.cpp (real MSI NHLT.bin and corrupted copies).

// Primary NHLT source: the kernel's ACPI tables. macOS does not publish ACPI
// tables in the IORegistry (task 8.3 hardware fix: `ioreg -a -l` has no "ACPI
// Tables" and the earlier registry-only lookup found nothing on the MSI).
// IOACPIPlatformExpert::getACPITableData is protected in the SDK header
// (IOKit/acpi/IOACPIPlatformExpert.h); the public entry point is
// IOACPIPlatformDevice::getACPITableData, which IOACPIFamily implements as
// `return _platform->getACPITableData(tableName, tableInstance);`. So: confirm
// the platform expert is an IOACPIPlatformExpert, then ask the PCI device's
// ACPI companion (its "acpi-device" property; HDEF -> _SB.PC00.HDAS on the
// MSI), else the nearest IOACPIPlatformDevice provider (PC00).
//
// Reference: the getter returns `const OSData *` that the caller does not own
// (no copy/create in the name, no release in IOACPIFamily). We take our own
// reference for the time we read it and the caller releases that one.
static const OSData *copyAcpiNhlt(IOService *pci) {
    if (!pci || !OSDynamicCast(IOACPIPlatformExpert, IOService::getPlatform())) return nullptr;
    IOACPIPlatformDevice *acpi = OSDynamicCast(IOACPIPlatformDevice, pci->getProperty("acpi-device"));
    for (IOService *s = pci->getProvider(); !acpi && s; s = s->getProvider())
        acpi = OSDynamicCast(IOACPIPlatformDevice, s);
    if (!acpi) return nullptr;
    acpi->retain();
    const OSData *table = acpi->getACPITableData("NHLT", 0);
    if (table) table->retain();
    acpi->release();
    return table;
}

// Secondary NHLT source: an "NHLT"/"nhlt" data property on the PCI device or
// its providers (e.g. injected by a bootloader). Used only when the kernel has
// no NHLT table (NhltCheck::select). Returns a retained reference or null.
static const OSData *copyRegistryNhlt(IOService *start) {
    static const char *keys[] = { "NHLT", "nhlt" };
    for (IOService *s = start; s; s = s->getProvider())
        for (auto k : keys)
            if (auto blob = OSDynamicCast(OSData, s->getProperty(k))) { blob->retain(); return blob; }
    return nullptr;
}

bool TGLDmic::matchMsiProfile() {
    if (!pci) return false;

    // --- HARDWARE-READ identity (physical PCI config space) -----------------
    uint32_t hwVendorDevice = pciId;                   // configRead32(0x00)
    uint32_t hwSubsystem    = pci->configRead32(0x2C); // (subDevice << 16) | subVendor

    // --- IORegistry-REPORTED identity (may be spoofed by DeviceProperties) --
    IOService *prov = pci;
    uint32_t regVendor  = registryId16(prov, "vendor-id");
    uint32_t regDevice  = registryId16(prov, "device-id");
    uint32_t regSubVen  = registryId16(prov, "subsystem-vendor-id");
    uint32_t regSubDev  = registryId16(prov, "subsystem-id");
    uint32_t regVendorDevice = (regDevice << 16) | regVendor;   // same packing as hw word
    uint32_t regSubsystem    = (regSubDev << 16) | regSubVen;

    // Record BOTH identities (Requirement 7.5).
    setProperty("HwPciVendorDeviceId", hwVendorDevice, 32);
    setProperty("HwPciSubsystemId", hwSubsystem, 32);
    setProperty("RegistryPciVendorDeviceId", regVendorDevice, 32);
    setProperty("RegistryPciSubsystemId", regSubsystem, 32);
    setProperty("PciIdentitySpoofed", hwVendorDevice != regVendorDevice || hwSubsystem != regSubsystem);

    // --- MSI PCI/subsystem/firmware gate (canonical: tools/msi_gate.py) -----
    bool msiOptedIn = bootArg("-tgldmicmsiboot") || bootArg("-tgldmicmsicap") || bootArg("-tgldmicmsisvc");
    bool msiPci = Enhanced::msiBootCandidate(hwVendorDevice, hwSubsystem, kSofAdlRiSize, msiOptedIn);

    // --- NHLT PDM endpoint identity (Requirement 7.1) -----------------------
    // ACPI table first; a registry blob never overrides a present ACPI table.
    msiNhltMatch = false;
    const OSData *acpiNhlt = copyAcpiNhlt(pci);        // retained by us, or null
    const OSData *regNhlt  = copyRegistryNhlt(pci);    // retained by us, or null
    const NhltCheck::Selected sel = NhltCheck::select(
        acpiNhlt ? (const uint8_t *)acpiNhlt->getBytesNoCopy() : nullptr, acpiNhlt ? acpiNhlt->getLength() : 0,
        regNhlt ? (const uint8_t *)regNhlt->getBytesNoCopy() : nullptr, regNhlt ? regNhlt->getLength() : 0);
    const bool nhlt = sel.source != NhltCheck::Source::None;
    NhltCheck::Result nr = NhltCheck::evaluate(sel.data, sel.length);
    msiNhltMatch = nhlt && nr.header == NhltCheck::Header::Ok && nr.ep0Match;
    setProperty("NhltSource", NhltCheck::sourceName(sel.source));
    setProperty("NhltPresent", nhlt);
    setProperty("NhltMsiEp0Match", msiNhltMatch);
    bool nhltLinuxHash = false;
    if (nhlt) {
        setProperty("NhltHeader", NhltCheck::headerName(nr.header));
        setProperty("NhltLength", nr.declaredLen, 32);
        setProperty("NhltChecksum", nr.checksum, 8);
        if (nr.header == NhltCheck::Header::Ok) {
            char hex[65];
            nhltLinuxHash = NhltCheck::sha256Equals(sel.data, nr.tableLen, MsiDmic::nhltLinuxSha256, hex);
            setProperty("NhltSha256", hex);
        }
    }
    setProperty("NhltSha256MatchesLinuxCapture", nhltLinuxHash);   // reported, not gated
    LOG("NHLT: source %s, %u bytes (data %u), header %s, checksum 0x%02x, MSI EP0 %s, Linux SHA-256 %s",
        NhltCheck::sourceName(sel.source), (unsigned)nr.declaredLen, (unsigned)sel.length,
        nhlt ? NhltCheck::headerName(nr.header) : "-", (unsigned)nr.checksum,
        msiNhltMatch ? "match" : "no match", nhltLinuxHash ? "equal" : "different/unchecked");
    if (acpiNhlt) acpiNhlt->release();
    if (regNhlt) regNhlt->release();
    const NhltCheck::Header nhltHeader = nr.header;

    // Full MSI gate = PCI/subsystem/firmware AND NHLT EP0 (mirrors is_msi_full).
    msiCandidate = msiPci && msiNhltMatch;
    // Task 10.4: say why the profile did not match (registry only). An
    // unmatched board stays a PCI-only observer: BAR0 is never mapped, nothing
    // is written, and AppleHDA keeps the controller exactly as it had it.
    msiGateReason = msiCandidate ? nullptr
                  : !msiOptedIn ? "not opted in (no -tgldmicmsiboot/-tgldmicmsicap/-tgldmicmsisvc)"
                  : !msiPci ? "PCI id, subsystem or firmware size is not the MSI Modern 14 C12MO"
                  : !nhlt ? "no NHLT table from getACPITableData(\"NHLT\") and no NHLT registry property"
                  : nhltHeader != NhltCheck::Header::Ok ? "NHLT header rejected (signature, length or checksum; see NhltHeader)"
                  : "NHLT unparsable or without the MSI EP0 PDM capture endpoint";
    if (msiGateReason) setProperty("MsiProfileReason", msiGateReason);

    // One-profile rule (Requirement 7.3): Acer and MSI are mutually exclusive.
    if (msiCandidate && adlBootOnly) {
        setProperty("MsiProfileReason", "Acer and MSI gates both matched: one-profile rule refuses both");
        LOG("MSI/Acer gate conflict (subsystem 0x%08x) - refusing both profiles", hwSubsystem);
        msiCandidate = false;
        return false;
    }
    return msiCandidate;
}

IOService *TGLDmic::probe(IOService *provider, SInt32 *score) {
    if (bootArg("-tgldmicoff")) return nullptr;
    auto dev = OSDynamicCast(IOPCIDevice, provider);
    if (!dev) return nullptr;

    pciId = dev->configRead32(kIOPCIConfigVendorID);
    uint16_t vendor = pciId & 0xFFFF;
    uint16_t device = (pciId >> 16) & 0xFFFF;

    if (vendor != 0x8086) {
        IOLog("TGLDmic: probe: unexpected PCI vendor %04x (id %08x), not attaching\n", vendor, pciId);
        return nullptr;
    }

    // Physical PCI configuration wins over spoofed registry properties and boot overrides.
    // Do not let ADL fall through to the existing TGL/CML firmware paths.
    if (device == 0x51C8) {
        platformFamily = kPlatformAlderLake;
        IOLog("TGLDmic: Alder Lake candidate 8086:51c8; PCI-only observer\n");
        return super::probe(provider, score);
    }

    platformFamily = kPlatformUnknown;
    switch (device) {
        // Comet Lake / Cannon Lake / Coffee Lake family (cAVS 1.8)
        case 0x02C8: // Comet Lake PCH-LP (Lenovo ThinkPad X1 Carbon Gen 7 i7-10710U / i5-10210U)
        case 0x9DC8: // Cannon Lake / Whiskey Lake PCH-LP (Lenovo ThinkPad X1 Carbon Gen 7 i7-8565U)
        case 0x06C8: // Comet Lake PCH-H
        case 0xA348: // Cannon Point / Coffee Lake PCH-H
            platformFamily = kPlatformCometLake;
            break;

        // Tiger Lake family (cAVS 2.5)
        case 0xA0C8: // Tiger Lake-LP (11th-gen Core, UP3/UP4)
        case 0x43C8: // Tiger Lake-H
            platformFamily = kPlatformTigerLake;
            break;

        // Spoofed IDs (e.g. OpenCore spoof for AppleALC)
        case 0x34C8: // Ice Lake-LP spoof
            // Default to Comet Lake if running on Comet Lake/Cannon Lake hardware
            platformFamily = kPlatformCometLake;
            break;

        default:
            break;
    }

    // Explicit boot-arg overrides:
    // -tgldmiccml: force Comet Lake / Cannon Lake mode
    // -tgldmictgl: force Tiger Lake mode
    // -tgldmicforce: attach regardless of PCI ID
    if (bootArg("-tgldmiccml")) {
        platformFamily = kPlatformCometLake;
    } else if (bootArg("-tgldmictgl")) {
        platformFamily = kPlatformTigerLake;
    }

    if (platformFamily == kPlatformUnknown) {
        if (bootArg("-tgldmicforce")) {
            platformFamily = kPlatformCometLake;
            IOLog("TGLDmic: probe: forced attach on unlisted PCI ID 8086:%04x (-tgldmicforce)\n", device);
        } else {
            IOLog("TGLDmic: probe: unrecognised PCI id 8086:%04x (id %08x), not attaching (use -tgldmiccml or -tgldmicforce to override)\n",
                  device, pciId);
            return nullptr;
        }
    }

    IOLog("TGLDmic: probe: attaching to %s (PCI 8086:%04x)\n", platformName(), device);
    return super::probe(provider, score);
}

// Task 13.2 (Requirement 12.4): one rate limit for every kext log line. A key
// (the line's text, or a logKeyed key) is written to IOLog and the "Log" ring
// at most once per 60 s; the next written line of that key says how many were
// dropped. Rules and table: LogLimit.hpp (host-tested, tests/host_loglimit.cpp).
static uint64_t uptimeNs() {
    uint64_t ns = 0;
    absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
    return ns;
}

void TGLDmic::emitLine(uint64_t key, char *buf, size_t cap) {
    if (logLock) IOLockLock(logLock);
    const LogLimit::Decision d = logLimit.check(key, uptimeNs());
    if (!d.emit) {
        logSuppressed++;
    } else {
        if (d.suppressed) {
            const size_t n = strnlen(buf, cap);
            if (n + 1 < cap) snprintf(buf + n, cap - n, " [%u repeats suppressed]", d.suppressed);
        }
        if (!logRing) logRing = OSArray::withCapacity(kLogLines);
        if (logRing) {
            if (logRing->getCount() >= kLogLines) logRing->removeObject(0);
            if (auto s = OSString::withCString(buf)) { logRing->setObject(s); s->release(); }
        }
    }
    if (logLock) IOLockUnlock(logLock);
    if (d.emit) IOLog("TGLDmic: %s\n", buf);
}

void TGLDmic::logLine(const char *fmt, ...) {
    char buf[240];
    va_list ap; va_start(ap, fmt); vsnprintf(buf, sizeof(buf), fmt, ap); va_end(ap);
    emitLine(LogLimit::hash(buf), buf, sizeof(buf));
}

// For a call site whose text changes on every call (the watchdog line carries
// the uptime): limited by `key`, not by the text.
void TGLDmic::logKeyed(const char *key, const char *fmt, ...) {
    char buf[240];
    va_list ap; va_start(ap, fmt); vsnprintf(buf, sizeof(buf), fmt, ap); va_end(ap);
    emitLine(LogLimit::hash(key), buf, sizeof(buf));
}

bool TGLDmic::memoryDecoded() {
    return pci->configRead16(kIOPCIConfigCommand) & kIOPCICommandMemorySpace;
}

// ---- Controller access guard (task 10.2, Requirements 9.1-9.4) ------------
// The rules are pure (HdaAccess.hpp, host-tested by tests/host_hda_access.cpp).
// MSI service: allowlist of the audit's DMIC-safe set. MSI observer: no write.
// Acer and legacy: denylist only (GCTL/WAKEEN/STATESTS/INTCTL/INTSTS/CORB/RIRB/
// DPLBASE, ML link power, PPCTL GPROCEN/PIE, EM2 bits other than L1SEN, PCI
// config other than the gating/no-snoop bits). Those paths never wrote any of
// these, so for them the guard changes nothing.
HdaAccess::Policy TGLDmic::accessPolicy() const {
    if (msiCandidate) return msiService ? HdaAccess::Policy::Strict : HdaAccess::Policy::ReadOnly;
    return HdaAccess::Policy::Shared;
}

HdaAccess::Layout TGLDmic::hdaLayout() const {
    return HdaAccess::Layout{ accessPolicy(), bar0 ? (uint32_t)bar0->getLength() : 0u, gcapRaw,
                              ppOffset, spbOffset, mlOffset };
}

void TGLDmic::guardReject(const char *space, uint32_t off, uint32_t value) {
    guardRejects++;
    snprintf(guardLast, sizeof(guardLast), "%s 0x%04x <- 0x%08x", space, off, value);
    if (guardRejects <= 8)
        LOG("guard: %s write 0x%04x <- 0x%08x refused (outside the DMIC-safe set)", space, off, value);
}

bool TGLDmic::bar0WriteOk(uint32_t off, uint32_t width, uint32_t value) {
    if (!hda) return false;
    const HdaAccess::Layout l = hdaLayout();
    const uint32_t cur = HdaAccess::bar0NeedsCurrent(l, off, width) ? r32(off) : 0;
    if (HdaAccess::bar0WriteAllowed(l, off, width, value, cur)) return true;
    guardReject("BAR0", off, value);
    return false;
}

bool TGLDmic::cfgWrite32(uint32_t off, uint32_t v) {
    if (!HdaAccess::pciWriteAllowed(accessPolicy(), off, 4, v, pci->configRead32(off))) { guardReject("PCI", off, v); return false; }
    pci->configWrite32(off, v);
    return true;
}

bool TGLDmic::cfgWrite16(uint32_t off, uint16_t v) {
    if (!HdaAccess::pciWriteAllowed(accessPolicy(), off, 2, v, pci->configRead16(off))) { guardReject("PCI", off, v); return false; }
    pci->configWrite16(off, v);
    return true;
}

// MSI fixed descriptor check (audit K5/K8): SD[ISS-1] for capture or
// SD[ISS+OSS-1] for the loader, from GCAP, never another one. Reads only.
HdaAccess::Selection TGLDmic::msiSelect(bool loader) {
    uint32_t ctl[HdaAccess::kMaxStreams] {};
    const uint32_t n = HdaAccess::gcapValid(gcapRaw) ? HdaAccess::streamCount(HdaAccess::decodeGcap(gcapRaw)) : 0;
    if (!hda || !bar0 || HdaAccess::sdOffset(n) > bar0->getLength()) return HdaAccess::Selection{ HdaAccess::kNone, 0, HdaAccess::Refusal::BadGcap };
    for (uint32_t i = 0; i < n; i++) ctl[i] = r32(sdOffset(i));
    const uint32_t ppctl = ppOffset ? r32(ppOffset + HDA::PP_PPCTL) : UINT32_MAX;
    return loader ? HdaAccess::selectLoader(gcapRaw, ctl, n, ppctl, everRunning)
                  : HdaAccess::selectCapture(gcapRaw, ctl, n, ppctl, everRunning);
}

// Read-only register state for hardware checks H1-H5 (audit section 6), MSI
// profile only (observer and service). Only side-effect-free reads: GCTL, GCAP,
// SD CTL/STS dwords, INTCTL, PPCTL, SPBFCCTL, EM2 and PCI DEVC/CGCTL/PGCTL. No
// RIRB, CORB, INTSTS-clearing or FIFO register is touched. Skipped while the
// controller is in D3, not decoding memory, or held in reset (CRST = 0).
void TGLDmic::publishHdaObserver() {
    if (!msiCandidate || !ready || !hda || !pci || !memoryDecoded() || !inD0()) return;
    const uint32_t gctl = r32(HDA::GCTL);
    setProperty("GCTL", gctl, 32);
    if (gctl == UINT32_MAX || !(gctl & 1)) { setProperty("HdaObserverState", "not sampled: controller in reset"); return; }
    setProperty("HdaObserverState", "sampled");
    const uint16_t gcap = r16(HDA::GCAP);
    setProperty("GCAP", gcap, 16);
    const uint32_t n = HdaAccess::gcapValid(gcap) ? HdaAccess::streamCount(HdaAccess::decodeGcap(gcap)) : 0;
    if (n && HdaAccess::sdOffset(n) <= bar0->getLength()) {
        uint32_t ctl[HdaAccess::kMaxStreams] {};
        uint8_t tags[HdaAccess::kMaxStreams] {};
        for (uint32_t i = 0; i < n; i++) { ctl[i] = r32(sdOffset(i)); tags[i] = (uint8_t)HdaAccess::sdTag(ctl[i]); }
        // StreamCTL: n little-endian uint32 (SD CTL bytes 0-2 + STS byte 3), global index order.
        if (auto d = OSData::withBytes(ctl, n * 4)) { setProperty("StreamCTL", d); d->release(); }
        if (auto d = OSData::withBytes(tags, n)) { setProperty("StreamTags", d); d->release(); }
    }
    setProperty("INTCTL", r32(HDA::INTCTL), 32);
    if (spbOffset) setProperty("SPBFCCTL", r32(spbOffset + HdaAccess::kSpbFcctl), 32);
    if (ppOffset) {
        const uint32_t pp = r32(ppOffset + HDA::PP_PPCTL);
        setProperty("PPCTLGprocen", pp != UINT32_MAX && (pp & HDA::PPCTL_GPROCEN));
    }
    setProperty("EM2", r32(HdaAccess::kEm2), 32);
    const uint16_t devc = pci->configRead16(HdaAccess::kPciDevc);
    setProperty("PciDEVC", devc, 16);
    setProperty("PciDevcNoSnoop", (devc & HdaAccess::kPciDevcNsnpen) != 0);
    setProperty("PciCGCTL", pci->configRead32(HdaAccess::kPciCgctl), 32);
    setProperty("PciPGCTL", pci->configRead32(HdaAccess::kPciPgctl), 32);
    // The two MSI descriptors and whether each would be accepted right now.
    setProperty("MsiCaptureStream", (unsigned long long)HdaAccess::captureIndex(gcap), 32);
    setProperty("MsiCaptureTag", (unsigned long long)HdaAccess::captureTag(gcap), 32);
    setProperty("MsiLoaderStream", (unsigned long long)HdaAccess::loaderIndex(gcap), 32);
    setProperty("MsiLoaderTag", (unsigned long long)HdaAccess::loaderTag(gcap), 32);
    setProperty("MsiCaptureCheck", captureOwned ? "in use by TGLDmic (capturing)" : HdaAccess::refusalText(msiSelect(false).why));
    setProperty("MsiLoaderCheck", HdaAccess::refusalText(msiSelect(true).why));
}

// Only trust BAR0 once memory decoding is on, the device is in D0 and GCAP looks sane.
bool TGLDmic::tryInit() {
    if (ready) return true;
    if (!hda || !memoryDecoded() || !inD0()) return false;
    if (r32(HDA::GCTL) == UINT32_MAX || !(r32(HDA::GCTL) & 1)) {                     // CRST=0: HDA driver idle; registers read 0 until it wakes
        if (!resetLogged) { LOG("controller held in reset (GCTL 0x%08x) - HDA driver idle", r32(HDA::GCTL)); resetLogged = true; }
        return false;
    }
    uint16_t gcap = r16(HDA::GCAP);
    if (gcap == 0xFFFF || gcap == 0) { badReads++; return false; }
    gcapRaw = gcap;
    if (!(r32(HDA::LLCH) & HDA::CAP_NEXT_MASK)) { badReads++; return false; }   // capability list not readable yet
    numOut = (gcap >> 12) & 0xF; numIn = (gcap >> 8) & 0xF; numBidi = (gcap >> 3) & 0x1F;
    // Task 13.2 (Req 12.4): tryInit runs from the 2 s / 10 s timer until it
    // succeeds. Only the first attempt logs GCAP and the capability walk;
    // retries log one line each (at most 3), an implausible stream count once,
    // and a later success one summary line.
    const bool firstAttempt = capRetries == 0 && !gcapRangeLogged;
    if (numIn + numOut + numBidi > 30) {
        if (!gcapRangeLogged) LOG("GCAP 0x%04x reports %u streams - not trusted, waiting", gcap, numIn + numOut + numBidi);
        gcapRangeLogged = true;
        return false;
    }
    if (firstAttempt)
        LOG("GCAP 0x%04x: %u in, %u out, %u bidi; HDA %u.%u; GCTL 0x%08x STATESTS 0x%04x (after %u bad reads)",
            gcap, numIn, numOut, numBidi, r8(HDA::VMAJ), r8(HDA::VMIN), r32(HDA::GCTL), r16(HDA::STATESTS), badReads);
    ppOffset = mlOffset = spbOffset = drsmOffset = 0;
    walkCapabilities(firstAttempt);
    if (!ppOffset) {                                  // controller went away mid-walk (D3/reset): try again
        if (++capRetries <= 3) LOG("capability list unreadable (LLCH 0x%08x) - retrying", memoryDecoded() ? r32(HDA::LLCH) : 0);
        mlOffset = spbOffset = drsmOffset = 0;
        return false;
    }
    if (!firstAttempt)
        LOG("GCAP 0x%04x: %u in, %u out, %u bidi; capabilities PP 0x%04x ML 0x%04x SPB 0x%04x DRSM 0x%04x "
            "(after %u retries, %u bad reads)", gcap, numIn, numOut, numBidi, ppOffset, mlOffset, spbOffset,
            drsmOffset, capRetries, badReads);
    capInIndex = (numIn > 6) ? 6 : (numIn > 0 ? numIn - 1 : 0);
    int inArg = -1;
    const bool inOverride = PE_parse_boot_argn("tgldmicin", &inArg, sizeof(inArg));
    if (msiCandidate) {
        // MSI (task 10.2, audit K5): capture uses only SD[ISS-1], from GCAP. No override.
        if (HdaAccess::captureIndex(gcap) != HdaAccess::kNone) capInIndex = HdaAccess::captureIndex(gcap);
        if (inOverride) LOG("cap: tgldmicin=%d ignored on the MSI profile (fixed descriptor SD[ISS-1])", inArg);
        LOG("MSI descriptors from GCAP 0x%04x: capture SD%d tag %u, loader SD%d tag %u", gcap,
            (int)HdaAccess::captureIndex(gcap), HdaAccess::captureTag(gcap),
            (int)HdaAccess::loaderIndex(gcap), HdaAccess::loaderTag(gcap));
    } else if (inOverride && inArg >= 0 && (uint32_t)inArg < numIn) {
        capInIndex = (uint32_t)inArg;
    }
    capStreamTag = capInIndex + 1;
    LOG("cap: configured input stream %u, tag %u", capInIndex, capStreamTag);
    ready = true;
    snapshot(true);
    return true;
}

bool TGLDmic::inD0() {
    uint8_t pm = 0;
    if (!pci->findPCICapability(kIOPCIPowerManagementCapability, &pm)) return true;
    return (pci->configRead16(pm + 4) & 0x3) == 0;   // PMCSR.PowerState
}

bool TGLDmic::start(IOService *provider) {
    if (!logLock) logLock = IOLockAlloc();     // before the first logLine; freed in free()
    if (!super::start(provider)) return false;
    pci = OSDynamicCast(IOPCIDevice, provider);
    if (!pci) return false;
    pci->retain();
    if (platformFamily == kPlatformAlderLake) {
        // Runtime PCI match plus explicit opt-in; never enable the HP capture pipeline.
        adlBootOnly = Enhanced::adlBootCandidate(pciId, pci->configRead32(0x2C), kSofAdlRiSize,
                                                bootArg("-tgldmicadlboot") || bootArg("-tgldmicadlcap") || bootArg("-tgldmicadlsvc"));
        adlService = adlBootOnly && bootArg("-tgldmicadlsvc") && !bootArg("-tgldmicadlcap");
        adlCapture = adlBootOnly && (bootArg("-tgldmicadlcap") || adlService);
        setProperty("PlatformFamily", platformName());
        setProperty("PciVendorDeviceId", pciId, 32);
        setProperty("PciSubsystemVendorDeviceId", pci->configRead32(0x2C), 32);
        setProperty("TGLDmicPhase", 1ULL, 32);
        setProperty("EnhancedObserverOnly", !adlBootOnly);
        setProperty("FirmwareBootAllowed", adlBootOnly);
        setProperty("ADLCaptureAllowed", adlCapture);
        setProperty("ADLProfile", "Acer A515-57 / IPC3 / 2ch 48k");
        setProperty("CaptureChannels", 2ULL, 32);
        setProperty("CaptureFrameBytes", 8ULL, 32);
        setProperty("CaptureSampleRate", 48000ULL, 32);
        setProperty("FirmwareCandidate", "sof-adl.ri");
        setProperty("FirmwareCandidateBytes", kSofAdlRiSize, 32);

        // MSI Modern 14 C12MO profile (task 8.3). Evaluate the MSI gate beside
        // the unchanged Acer gate, recording both PCI identities (Req 7.5). At
        // most one profile matches (Req 7.3). A matched MSI board records its
        // profile here; NO DSP/HDA/firmware write happens in start() (Req 7.4).
        // The MSI service programs the DSP only on a client start.
        matchMsiProfile();
        setProperty("MsiProfileMatched", msiCandidate);
        // MSI on-demand capture service (task 8.6): opt-in with -tgldmicmsisvc,
        // mirroring the Acer -tgldmicadlsvc. The service may run only on a matched
        // MSI board (Req 7.1/7.3/7.4). Whether it actually powers the DSP is a
        // further gate: MsiDmic::ipc3ScriptAvailable (task 8.5). Mutually
        // exclusive with the one-shot capture arg, as adlService is with adlCapture.
        msiService = msiCandidate && bootArg("-tgldmicmsisvc") && !bootArg("-tgldmicmsicap");
        // Task 10.2: a matched MSI board without the service is a read-only
        // observer. It maps BAR0 to publish register state for the hardware
        // checks; the write guard (HdaAccess::Policy::ReadOnly) refuses every write.
        msiObserver = msiCandidate && !msiService;
        setProperty("AccessPolicy", msiService ? "MSI strict (DMIC-safe set)" : msiObserver ? "MSI read-only observer" : "shared");
        if (msiCandidate) {
            // PDM endpoint advertises 16-bit; the SOF IPC3 host pipeline widens
            // to S32_LE (frameBytes 8) — task 8.5, evidence/dmic-params.md.
            setProperty("MsiProfile", "MSI Modern 14 C12MO / sof-adl.ri / 2ch 48k (PDM 16-bit, host S32_LE)");
            setProperty("MsiCaptureChannels", (unsigned long long)MsiDmic::channels, 32);
            setProperty("MsiCaptureSampleRate", (unsigned long long)MsiDmic::rate, 32);
            setProperty("MsiCaptureBits", (unsigned long long)MsiDmic::bitsPerSample, 32);
            setProperty("MsiCaptureFrameBytes", (unsigned long long)MsiDmic::frameBytes, 32);
            setProperty("MsiHdaFormat", (unsigned long long)MsiDmic::hdaFormat, 32);
            setProperty("MsiFirmwareCandidate", MsiDmic::firmwareName);
            setProperty("MsiFirmwareBytes", (unsigned long long)MsiDmic::firmwareBytes, 32);
            setProperty("MsiFirmwareSha256", MsiDmic::firmwareSha256);
            // Capture-ready needs the service, the IPC3 script (task 8.5) and
            // the firmware SHA-256 match; publish() sets the service's value
            // from getInfo's capability bits. The read-only observer never captures.
            setProperty("MsiCaptureReady", false);
            setProperty("MsiServiceEnabled", msiService);
            setProperty("MsiIpc3ScriptAvailable", MsiDmic::ipc3ScriptAvailable);
            LOG("MSI Modern 14 C12MO identity matched (subsystem 0x%08x, NHLT EP0 PDM 2ch/48k); "
                "service %s, capture %s",
                pci->configRead32(0x2C),
                msiService ? "enabled (-tgldmicmsisvc)" : "read-only observer (no -tgldmicmsisvc)",
                MsiDmic::ipc3ScriptAvailable ? "IPC3 script built in (Linux trace)" : "pending IPC3 script - no DSP/HDA writes");
        }

        if (!adlBootOnly && !msiService && !msiObserver) {
            // Neither the Acer profile nor a matched MSI board: no DSP/HDA/
            // firmware write. Report the (possibly unmatched) identity (Req 7.4).
            LOG("Alder Lake: PCI-only observer; firmware and capture disabled");
            return true;
        }
        if (adlBootOnly)
            LOG("Alder Lake: %s", adlService ? "experimental CoreAudio service, on-demand DSP" : adlCapture ? "one-shot stereo capture" : "boot-only experiment");
        else if (msiService)
            LOG("MSI Modern 14 C12MO: on-demand DSP capture service; %s",
                MsiDmic::ipc3ScriptAvailable ? "DSP powered and programmed only on a client capture request"
                                             : "IPC3 script pending, no DSP/HDA writes");
        else
            LOG("MSI Modern 14 C12MO: read-only register observer (enable capture with -tgldmicmsisvc); no DSP/HDA/PCI writes");
    }
    readDsp = bootArg("-tgldmicdsp");
    captureRequested = bootArg("-tgldmiccap");
    serviceMode = bootArg("-tgldmic") && !captureRequested;
    bootRequested = bootArg("-tgldmicboot") || captureRequested || serviceMode;
    if (serviceMode) { keepRunning = false; bootDelaySec = 10; }   // boot-time boot = self-test, then power down
    uint32_t delay = 0;
    if (PE_parse_boot_argn("tgldmicdelay", &delay, sizeof(delay)) && delay >= 10 && delay <= 170) bootDelaySec = delay;
    keepRunning = bootArg("-tgldmickeep");
    if (adlBootOnly) {
        readDsp = keepRunning = false;
        serviceMode = adlService;
        captureRequested = adlCapture && !adlService;
        bootRequested = !adlService;
        bootDelaySec = 60; // observe candidate streams before the one-shot ROM test
    }
    if (msiService) {
        // On-demand DSP only (task 8.6, Req 8.12): no boot-time or background DSP
        // boot and no one-shot capture. The DSP is powered solely on a client
        // capture request via gatedStart, and only once the IPC3 script lands.
        readDsp = keepRunning = false;
        serviceMode = true;
        captureRequested = false;
        bootRequested = false;
        bootDelaySec = 60;
        // Task 8.5 / 9.1: check the embedded firmware image against the pinned
        // SHA-256 before the service registers, so getInfo reports CaptureReady
        // (and the HAL publishes) only after a match; a mismatch reports
        // FirmwareFail. CPU only: no DSP, HDA or PCI access. bootDsp checks
        // again before every boot.
        if (MsiDmic::ipc3ScriptAvailable)
            verifyFirmwareIntegrity(kSofAdlRi, kSofAdlRiSize, MsiDmic::firmwareBytes, MsiDmic::firmwareSha256, "MSI");
    }
    if (msiObserver) {
        // Read-only observer: no DSP access, no boot, no capture, no service.
        readDsp = keepRunning = false;
        serviceMode = captureRequested = bootRequested = false;
    }

    LOG("TGLDmic v%s on %s (Darwin %d.%d), dsp-reads=%s, dsp-boot=%s%s",
        kTGLDmicVersionString, provider->getName(), version_major, version_minor, readDsp ? "on" : "off",
        bootRequested ? "ON" : "off", keepRunning ? " (keep running)" : "");
    if (bootRequested) LOG("DSP boot%s scheduled %u s after the controller is ready%s", captureRequested ? " + capture" : "",
                           bootDelaySec, serviceMode ? " (service mode: DSP stays up, mic exposed to Core Audio)" : "");

    bar0 = pci->mapDeviceMemoryWithRegister(kIOPCIConfigBaseAddress0);
    if (!bar0 || bar0->getLength() < 0x1100) { LOG("BAR0 missing or too small"); OSSafeReleaseNULL(bar0); return false; }
    hda = reinterpret_cast<volatile uint8_t *>(bar0->getVirtualAddress());
    LOG("BAR0 phys 0x%llx len 0x%llx", (unsigned long long)bar0->getPhysicalAddress(),
        (unsigned long long)bar0->getLength());

    if (readDsp) {
        bar4 = pci->mapDeviceMemoryWithRegister(kIOPCIConfigBaseAddress4);
        if (bar4) {
            dsp = reinterpret_cast<volatile uint8_t *>(bar4->getVirtualAddress());
            LOG("BAR4 phys 0x%llx len 0x%llx", (unsigned long long)bar4->getPhysicalAddress(),
                (unsigned long long)bar4->getLength());
        } else LOG("cannot map BAR4");
    }

    LOG("at start: PCI CMD 0x%04x, D0=%d", pci->configRead16(kIOPCIConfigCommand), inD0());
    if (!tryInit()) LOG("controller not decoded yet (AppleHDA not started?) - retrying from timer");

    workLoop = IOWorkLoop::workLoop();      // own loop: boot polling must not block the provider's
    if (workLoop) {
        gate = IOCommandGate::commandGate(this);
        if (gate && workLoop->addEventSource(gate) != kIOReturnSuccess) OSSafeReleaseNULL(gate);
        timer = IOTimerEventSource::timerEventSource(this, timerFired);
        if (timer && workLoop->addEventSource(timer) == kIOReturnSuccess)
            timer->setTimeoutMS(kPollMs);
    }
    if ((adlService || msiService) && !(gate && timer)) {
        // Task 10.4 (Req 12.3): an on-demand service without its gate or timer
        // is never registered (no user client, no HAL device, no DSP/HDA
        // write). start still returns true, so IOKit keeps the PCI device and
        // AppleHDAController exactly as they are; the reason is published.
        FailureIsolation::recordLatch(failState);
        snprintf(failReason, sizeof(failReason), "start: no work loop, command gate or timer; service not registered");
        LOG("%s (until reboot)", failReason);
    }
    publish();
    // On-demand services (Acer, MSI) are published only with a working gate +
    // timer, so a user client can never reach an ungated lifecycle.
    // The MSI observer is never registered: no user client, no HAL device.
    if ((!adlBootOnly && !msiService && !msiObserver) || ((adlService || msiService) && gate && timer)) registerService();
    return true;
}

void TGLDmic::walkCapabilities(bool verbose) {
    uint32_t off = r32(HDA::LLCH) & HDA::CAP_NEXT_MASK;
    for (int n = 0; off && !(off & 3) && off + 12u <= bar0->getLength() && n < 10; n++) {
        uint32_t hdr = r32(off);
        uint32_t id = (hdr & HDA::CAP_ID_MASK) >> HDA::CAP_ID_SHIFT;
        switch (id) {
            case HDA::CAP_PP:   ppOffset = off; break;
            case HDA::CAP_ML:   mlOffset = off; break;
            case HDA::CAP_SPB:  spbOffset = off; break;
            case HDA::CAP_DRSM: drsmOffset = off; break;
        }
        if (verbose) LOG("ext cap @0x%04x id %u hdr 0x%08x", off, id, hdr);
        off = hdr & HDA::CAP_NEXT_MASK;
    }
    if (ppOffset && verbose)
        LOG("PP: PPCH 0x%08x PPCTL 0x%08x PPSTS 0x%08x", r32(ppOffset + HDA::PP_PPCH),
            r32(ppOffset + HDA::PP_PPCTL), r32(ppOffset + HDA::PP_PPSTS));
}

void TGLDmic::snapshot(bool verbose) {
    uint32_t total = numIn + numOut + numBidi;
    if (total > 30) total = 30;
    // Decoupled descriptors (PPCTL PROCEN) feed the DSP: those are TGLDmic's own streams, never the
    // HDA driver's link streams. Also skip our capture descriptor while we own it.
    uint32_t ours = ppOffset ? (r32(ppOffset + HDA::PP_PPCTL) & 0x3FFFFFFF) : 0;
    if (ours == 0x3FFFFFFF) ours = 0;                    // all-ones read: ignore
    if (streaming || setupDone || captureOwned) ours |= 1u << capInIndex;
    for (uint32_t i = 0; i < total; i++) {
        if (ours & (1u << i)) continue;
        uint32_t base = HDA::SD_BASE + i * HDA::SD_STRIDE;
        uint32_t ctl = r32(base + HDA::SD_CTL);
        if (ctl == 0xFFFFFFFF) { badReads++; return; }   // controller went away (D3/reset): skip this sample
        uint32_t tag = (ctl >> HDA::SD_CTL_TAG_SHIFT) & 0xF;
        bool run = ctl & HDA::SD_CTL_RUN;
        if (tag) tagsSeen[i] = tag;
        if (run && !(everRunning & (1u << i))) {
            everRunning |= 1u << i;
            LOG("stream %u (%s%u) started: CTL 0x%08x tag %u FMT 0x%04x CBL %u LVI %u",
                i, i < numIn ? "in" : "out", i < numIn ? i : i - numIn, ctl, tag,
                r16(base + HDA::SD_FMT), r32(base + HDA::SD_CBL), r16(base + HDA::SD_LVI));
        } else if (verbose) {
            LOG("stream %u (%s%u): CTL 0x%08x tag %u", i, i < numIn ? "in" : "out",
                i < numIn ? i : i - numIn, ctl, tag);
        }
    }
    if (dsp && verbose)
        LOG("DSP: ADSPCS 0x%08x ADSPIS 0x%08x HIPCIDR 0x%08x HIPCIDA 0x%08x",
            d32(DSP::ADSPCS), d32(DSP::ADSPIS), d32(DSP::HIPCIDR), d32(DSP::HIPCIDA));
}

void TGLDmic::publish() {
    setProperty("TGLDmicVersion", kTGLDmicVersionString);
    setProperty(kTGLDmicInterfaceProperty, (unsigned long long)kTGLDmicInterfaceVersion, 32);
    setProperty("TGLDmicPhase", serviceMode ? 4ULL : captureRequested ? 3ULL : bootRequested ? 2ULL : 1ULL, 32);
    if (serviceMode) {
        setProperty("ServiceClients", startCount, 32);
        setProperty("Streaming", streaming);
        setProperty("StreamGeneration", generation, 64);
        setProperty("PowerHold", pmState == 1);
        // Sleep/wake (task 10.3). Registry only; the HAL sees the invalidated
        // stream through the existing Streaming state bit and GetPosition errors.
        setProperty("SleepCount", sleepState.powerLosses, 32);
        setProperty("WakeGrantCount", sleepState.grantsAfterLoss, 32);
        setProperty("StreamInvalidatedBySleep", sleepState.streamInvalidated);
        setProperty("ClientsAtSleep", sleepState.clientsAtSleep, 32);
        setProperty("DspFirmwareLostBySleep", sleepState.firmwareLost);
        // Failure isolation (task 10.4, Req 12.3). FailureState is the getInfo
        // kTGLDmicStateFailed bit; FailureLatched means until reboot.
        setProperty("FailureState", FailureIsolation::failedBit(failState, failureLatched()));
        setProperty("FailureLatched", failState.latched || failureLatched());
        setProperty("FailurePhase", FailureIsolation::phaseName(failState.phase));
        if (failReason[0]) setProperty("FailureReason", failReason);
        setProperty("StartAttempts", failState.attempts, 32);
        setProperty("StartFailures", failState.failures, 32);
        if (adlService) {
            setProperty("ADLServiceAllowed", true);
            setProperty("CaptureQuarantined", captureQuarantined || loaderQuarantined);
            if (captureResult[0]) setProperty("CaptureResult", captureResult);
        }
        if (msiService) {
            // Same flags as getInfo (InterfaceInfo::capabilityBits): ready once the
            // script is built in and the firmware image matched its pinned hash.
            const uint32_t caps = capabilityBits();
            setProperty("MsiServiceAllowed", true);
            setProperty("MsiCaptureReady", (caps & kTGLDmicCapCaptureReady) != 0);
            setProperty("MsiCapturePending", (caps & kTGLDmicCapPendingIpc3) != 0);
            setProperty("CaptureQuarantined", captureQuarantined || loaderQuarantined);
            if (captureResult[0]) setProperty("CaptureResult", captureResult);
        }
    }
    setProperty("StreamsIn", numIn, 32);
    setProperty("StreamsOut", numOut, 32);
    setProperty("UsedStreamMask", everRunning, 32);
    setProperty("PPOffset", ppOffset, 32);
    setProperty("MLOffset", mlOffset, 32);
    setProperty("Samples", samples, 32);
    setProperty("Ready", ready);
    setProperty("BadReads", badReads, 32);
    setProperty("BootState", bootState, 32);
    if (bootResult[0]) setProperty("BootResult", bootResult);
    if (captureRequested) {
        setProperty("CaptureState", captureState, 32);
        if (captureResult[0]) setProperty("CaptureResult", captureResult);
        setProperty("CaptureBytes", capBytes, 64);
        if (captureState) {
            if (auto d = OSData::withBytes(chPeak, sizeof(chPeak))) { setProperty("CapturePeak", d); d->release(); }
            if (auto d = OSData::withBytes(chMeanAbs, sizeof(chMeanAbs))) { setProperty("CaptureMeanAbs", d); d->release(); }
        }
        if (capSnap && capSnap->getLength()) setProperty("CaptureSnapshot", capSnap);
        if (envLen) if (auto d = OSData::withBytes(env, envLen * 4)) { setProperty("CaptureEnvelope", d); d->release(); }
    }
    setProperty("PlatformFamily", platformName());
    setProperty("PciVendorDeviceId", pciId, 32);
    if (logLock) IOLockLock(logLock);
    OSArray *logCopy = logRing ? OSArray::withArray(logRing) : nullptr;
    const uint32_t suppressed = logSuppressed;
    if (logLock) IOLockUnlock(logLock);
    if (logCopy) { setProperty("Log", logCopy); logCopy->release(); }
    setProperty("LogSuppressed", suppressed, 32);
    // Task 13.2 (Req 8.11, 12.5): what is still held, for the 50-cycle leak check.
    setProperty("UserClients", openClients, 32);
    setProperty("DmaBuffersHeld", dmaBuffersHeld(), 32);
    if (ready && ppOffset && hda && memoryDecoded() && inD0()) setProperty("PPCTL", r32(ppOffset + HDA::PP_PPCTL), 32);
    if (ready && dsp && memoryDecoded() && inD0()) setProperty("ADSPCS", d32(DSP::ADSPCS), 32);
    setProperty("AccessGuardRejects", guardRejects, 32);
    if (guardLast[0]) setProperty("AccessGuardLast", guardLast);
    publishHdaObserver();
    if (!ready) return;
    // Suggested spare descriptors for the DSP path: highest input and highest output not used by AppleHDA.
    int spareIn = -1, spareOut = -1;
    for (int i = (int)numIn - 1; i >= 0; i--) if (!(everRunning & (1u << (uint32_t)i))) { spareIn = i; break; }
    for (int i = (int)numOut - 1; i >= 0; i--) if (!(everRunning & (1u << (numIn + (uint32_t)i)))) { spareOut = i; break; }
    setProperty("SpareInputStream", (unsigned long long)(spareIn < 0 ? 0xFF : spareIn), 32);
    setProperty("SpareOutputStream", (unsigned long long)(spareOut < 0 ? 0xFF : spareOut), 32);
}

// After the observation window: every 10 s, log changes of PCI power state, GCTL and ADSPCS,
// so we can see when (and how) the DSP gets powered down while idle. Never touches BARs in D3.
void TGLDmic::watchdog() {
    wdTicks++;
    uint8_t pmCap = 0;
    uint16_t pm = pci->findPCICapability(kIOPCIPowerManagementCapability, &pmCap) ? (pci->configRead16(pmCap + 4) & 3) : 0;
    uint32_t gctl = 0, cs = 0;
    if (pm == 0 && memoryDecoded()) { gctl = r32(HDA::GCTL); if (dsp) cs = d32(DSP::ADSPCS); }
    // Task 13.2 (Req 12.4): logged on a change only, and at most once per 60 s
    // under one key, because AppleHDA's idle D0/D3 flips can change the state
    // on every 10 s sample. The registry keeps the current values (publish).
    if (pm != wdPm || gctl != wdGctl || cs != wdAdspcs)
        logKeyed("wd", "wd: t=%us D%u GCTL 0x%08x ADSPCS 0x%08x streaming %d clients %u", 180 + wdTicks * 10, pm,
                 gctl, cs, streaming, startCount);
    wdPm = pm; wdGctl = gctl; wdAdspcs = cs;
}

void TGLDmic::timerFired(OSObject *owner, IOTimerEventSource *sender) {
    auto self = OSDynamicCast(TGLDmic, owner);
    if (!self) return;
    if (self->serviceMode && !self->pmJoined && self->pmSearchTicks < 1000) self->joinPowerParent();
    if (self->tryInit() && self->memoryDecoded() && self->inD0())
        self->snapshot(false);
    // Phase 2: one boot attempt ~20 s after the controller became usable (AppleHDA settled)
    if (self->bootRequested && self->ready && self->bootState == 0 && self->samples * (kPollMs / 1000) >= self->bootDelaySec) {
        self->bootDsp();
        self->publish();
    }
    self->samples++;
    self->publish();
    if (self->samples < kPollCount) sender->setTimeoutMS(kPollMs);
    else {
        if (self->samples == kPollCount) self->logLine("observation finished: used stream mask 0x%08x", self->everRunning);
        // The MSI observer keeps sampling (read-only) every 10 s for checks H4/H8.
        if (self->serviceMode || self->msiObserver) { self->watchdog(); self->publish(); sender->setTimeoutMS(10000); }
        else self->publish();
    }
}

IOReturn TGLDmic::gatedShutdown(OSObject *o, void *, void *, void *, void *) {
    auto self = OSDynamicCast(TGLDmic, o);
    if (!self) return kIOReturnBadArgument;
    // Task 10.4: a quarantined DMA keeps its descriptor and its memory (the
    // engine may still address them), but the DSP, the gating bits and the
    // power request are still put back (the base returned before all of it).
    if (self->adlService || self->msiService) {
        if (self->adlService) self->finishAcerService(); else self->finishMsiService();
        self->startCount = 0;
        if (self->captureQuarantined || self->loaderQuarantined) return kIOReturnNotReady;
        self->releaseCaptureBuffers();
        return kIOReturnSuccess;
    }
    const bool quarantined = self->loaderQuarantined || self->captureQuarantined;
    if (!quarantined && (self->streaming || self->setupDone)) self->pipelineStop();
    self->startCount = 0;
    if (self->bootState == 1 && self->keepRunning) self->corePowerDown();
    self->gating(true);
    if (quarantined || self->loaderQuarantined || self->captureQuarantined) return kIOReturnNotReady;
    self->releaseCaptureBuffers();
    return kIOReturnSuccess;
}

void TGLDmic::stop(IOService *provider) {
    // PCI-only observers never created a gate, timer or mapping. An MSI service
    // (task 8.6) and the MSI read-only observer (task 10.2) did, so they take
    // the full shutdown below like the Acer profile.
    if (platformFamily == kPlatformAlderLake && !adlBootOnly && !msiService && !msiObserver) {
        super::stop(provider);
        return;
    }
    // Task 13.2 (Req 12.5): the timer goes first. removeEventSource closes the
    // work-loop gate, so a timerFired already running finishes before the
    // shutdown below, and none runs after it (the base removed the timer last,
    // so a tick between the shutdown and the removal could boot the DSP again,
    // or re-join the power tree after PMstop and leak the pmParent retain).
    if (timer) {
        timer->cancelTimeout();
        timer->disable();
        if (workLoop) workLoop->removeEventSource(timer);
        OSSafeReleaseNULL(timer);
    }
    if (gate) gate->runAction(gatedShutdown); else gatedShutdown(this, nullptr, nullptr, nullptr, nullptr);
    if (pmJoined) { PMstop(); pmJoined = false; }
    pmSearchTicks = 1000;                        // no later joinPowerParent
    OSSafeReleaseNULL(pmParent);
    if (gate) { if (workLoop) workLoop->removeEventSource(gate); OSSafeReleaseNULL(gate); }
    OSSafeReleaseNULL(workLoop);
    OSSafeReleaseNULL(bar4);
    OSSafeReleaseNULL(bar0);
    hda = dsp = nullptr;
    super::stop(provider);
}

void TGLDmic::free() {
    OSSafeReleaseNULL(capSnap);
    OSSafeReleaseNULL(logRing);
    OSSafeReleaseNULL(pci);
    if (logLock) { IOLockFree(logLock); logLock = nullptr; }
    super::free();
}
