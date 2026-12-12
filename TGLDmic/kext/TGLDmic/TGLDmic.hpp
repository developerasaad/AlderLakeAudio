#pragma once
#include <IOKit/IOService.h>
#include <IOKit/pci/IOPCIDevice.h>
#include <IOKit/IOTimerEventSource.h>
#include <IOKit/IOWorkLoop.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <IOKit/IOCommandGate.h>
#include "DmaBuffer.hpp"
#include "HdaAccess.hpp"
#include "Lifecycle.hpp"
#include "SleepWake.hpp"
#include "FailureIsolation.hpp"
#include "LogLimit.hpp"
#include <IOKit/IOLocks.h>

struct IpcMsg;   // IpcReplay.hpp
namespace InterfaceInfo { struct Inputs; }   // InterfaceInfo.hpp (getInfo field derivation)
// IPC3 message script of one on-demand capture profile (task 8.6). The Acer and
// MSI services share one start/stop/finish implementation parameterized by this
// descriptor. A profile whose script is not yet captured (MSI until task 13.3)
// has null arrays: available() is false and the service refuses before any
// DSP/HDA write.
struct DmicServiceScript {
    const char *tag;                                  // log prefix ("acer", "msi")
    const IpcMsg *setup;    uint32_t setupCount;      // pipeline/DAI/PCM_PARAMS
    const IpcMsg *start;    uint32_t startCount;      // STREAM_TRIG_START
    const IpcMsg *stop;     uint32_t stopCount;       // [0] TRIG_STOP, [1] PCM_FREE
    const IpcMsg *teardown; uint32_t teardownCount;   // COMP/BUFFER/PIPE_FREE
    const char *phaseSetup, *phaseStart, *phaseStop, *phaseFree, *phaseTeardown;
    constexpr bool available() const {
        return setup && setupCount && start && startCount && stop && stopCount >= 2 &&
               teardown && teardownCount;
    }
};

// TGLDmic: Digital Microphone driver for Intel Tiger Lake (cAVS 2.5) and
// Comet Lake / Cannon Lake / Coffee Lake (cAVS 1.8), including ThinkPad X1 Carbon Gen 7.
// Matches the HDA controller next to AppleHDA (own IOMatchCategory, provider is never opened),
// boots Intel SOF production-signed firmware on the audio DSP and streams 48 kHz DMIC audio.
class TGLDmic : public IOService {
    OSDeclareDefaultStructors(TGLDmic)
    friend class TGLDmicUserClient;
public:
    enum PlatformFamily : uint32_t {
        kPlatformUnknown   = 0,
        kPlatformTigerLake  = 1, // Intel Tiger Lake LP/H (cAVS 2.5)
        kPlatformCometLake  = 2, // Intel Comet Lake / Cannon Lake / Coffee Lake (cAVS 1.8)
        kPlatformAlderLake  = 3, // ADL-P candidate; PCI-only observer until firmware/topology validation
    };

    // ---- Phase 4 service API (called by TGLDmicUserClient; all serialized on the work loop) ----
    static constexpr uint32_t kRingBytes = 0x10000, kFrameBytes = 16, kRate = 48000, kChannels = 4;
    IOReturn clientStart();                       // refcounted: first start boots DSP if needed + starts pipeline
    IOReturn clientStop();
    IOReturn readPosition(uint64_t *dpibBytes, uint64_t *hostTime, uint64_t *generation);
    IOMemoryDescriptor *ringMemory();             // retained; nullptr if not allocated
    uint32_t stateBits();                         // bit0 dsp up, bit1 streaming, bit2 service mode
    // getInfo contract fields exposed to the HAL (TGLDmicShared.h). The HAL reads
    // these at startup alongside the interface version (Requirement 8.10).
    // Values come from InterfaceInfo.hpp (host-tested).
    uint32_t profileId() const;                   // kTGLDmicProfile*: active hardware profile
    uint32_t capabilityBits() const;              // kTGLDmicCap*: capture-ready / pending-IPC3 / firmware integrity
    uint32_t captureChannels() const;             // interleaved channels delivered for the active profile
    uint32_t captureFrameBytes() const;           // bytes per interleaved frame for the active profile
    IOService *probe(IOService *provider, SInt32 *score) override;
    IOReturn setPowerState(unsigned long state, IOService *device) override;
    bool start(IOService *provider) override;
    void stop(IOService *provider) override;
    void free() override;

    PlatformFamily getPlatformFamily() const { return platformFamily; }
    const char *platformName() const;

private:
    IOPCIDevice *pci {nullptr};
    IOMemoryMap *bar0 {nullptr};
    IOMemoryMap *bar4 {nullptr};
    volatile uint8_t *hda {nullptr};
    volatile uint8_t *dsp {nullptr};
    IOWorkLoop *workLoop {nullptr};
    IOTimerEventSource *timer {nullptr};

    PlatformFamily platformFamily {kPlatformUnknown};
    uint32_t pciId {0};
    bool adlBootOnly {false}; // explicit experimental ROM test, never a capture profile
    // MSI Modern 14 C12MO profile (task 8.3). msiCandidate = hardware PCI/subsystem
    // + NHLT EP0 identity matched (Requirement 7.1); the IPC3 capture script is
    // deferred to task 8.5, so a matched MSI board stays an observer (no DSP/HDA/
    // firmware writes) today. Mutually exclusive with adlBootOnly (Requirement 7.3).
    bool msiCandidate {false};
    bool msiNhltMatch {false};
    bool matchMsiProfile();   // evaluate the MSI gate; record dual identity (Req 7.5)
    const char *msiGateReason {nullptr};   // why the MSI gate did not match (task 10.4, registry only)
    // MSI on-demand capture lifecycle (task 8.6, Requirements 8.1, 8.3, 8.4,
    // 8.12). The MSI service is the Acer service parameterized by profile: both
    // run startService/stopService/finishService with their DmicServiceScript,
    // and both go through Lifecycle::clientStart/clientStop (Lifecycle.hpp).
    // msiService is the opted-in on-demand DSP service (-tgldmicmsisvc);
    // msiDspOwned tracks DSP ownership for the power-down. The MSI IPC3 script is
    // deferred to the live trace (task 13.3): while MsiDmic::ipc3ScriptAvailable
    // is false the service performs NO DSP/HDA write and reports a pending state.
    bool msiService {false};
    // Matched MSI board without -tgldmicmsisvc (task 10.2): maps BAR0 and
    // publishes read-only register state for hardware checks H1-H8. The write
    // guard runs with HdaAccess::Policy::ReadOnly, so it cannot write anything.
    bool msiObserver {false};
    bool msiDspOwned {false};
    bool msiPendingLogged {false};
    bool msiStartPending() const;   // msiService && IPC3 script not yet available
    bool startMsiService();
    bool stopMsiService();
    void finishMsiService();
    void reportMsiPending();  // publish the "pending IPC3 script" state (no DSP write)
    bool loaderQuarantined {false};
    bool adlCapture {false};
    bool adlService {false};
    bool adlDspOwned {false};
    bool startAcerService();
    bool stopAcerService();
    void finishAcerService();
    // Profile-parameterized on-demand service (shared by Acer and MSI).
    bool startService(const DmicServiceScript &s, bool dspOwned);
    bool stopService(const DmicServiceScript &s);
    void finishService(const DmicServiceScript &s, bool &dspOwned);
    struct ServiceOps;              // Lifecycle.hpp / SleepWake.hpp adapter (Capture.cpp)
    static IOReturn gatedPosition(OSObject *, void *, void *, void *, void *);
    bool captureOwned {false};
    bool captureQuarantined {false};
    bool captureAcer();

    uint32_t numIn {0}, numOut {0}, numBidi {0};
    uint16_t gcapRaw {0};            // GCAP as read by tryInit; the MSI descriptors derive from it
    uint32_t ppOffset {0}, mlOffset {0}, spbOffset {0}, drsmOffset {0};
    uint32_t everRunning {0};        // bitmask: stream descriptors seen with RUN set
    uint32_t tagsSeen[32] {};        // last non-zero stream tag per descriptor
    uint32_t samples {0};
    bool readDsp {false};
    bool ready {false};              // controller decoded + GCAP sane
    uint32_t badReads {0};
    OSArray *logRing {nullptr};      // last log lines, published as "Log" (IOLog may not reach `log show`)
    // Task 13.2 (Requirement 12.4): every logLine goes through logLimit, keyed
    // by its text (logKeyed: by a fixed key), at most once per 60 s. logLock
    // (allocated first in start, freed in free) serializes the table and the
    // ring between the IOKit start thread, the work loop and the PM thread.
    IOLock *logLock {nullptr};
    LogLimit::Table<128> logLimit {};
    uint32_t logSuppressed {0};      // lines dropped by the limit, published as "LogSuppressed"
    void emitLine(uint64_t key, char *buf, size_t cap);

    bool memoryDecoded();
    bool tryInit();
    bool gcapRangeLogged {false};    // tryInit: implausible GCAP stream count, logged once
    void logLine(const char *fmt, ...) __attribute__((format(printf, 2, 3)));
    void logKeyed(const char *key, const char *fmt, ...) __attribute__((format(printf, 3, 4)));

    bool inD0();
    uint32_t r32(uint32_t off) { return *reinterpret_cast<volatile uint32_t *>(hda + off); }
    uint16_t r16(uint32_t off) { return *reinterpret_cast<volatile uint16_t *>(hda + off); }
    uint8_t  r8(uint32_t off)  { return hda[off]; }
    uint32_t d32(uint32_t off) { return *reinterpret_cast<volatile uint32_t *>(dsp + off); }

    void walkCapabilities(bool verbose);
    void snapshot(bool verbose);
    void publish();
    static void timerFired(OSObject *owner, IOTimerEventSource *sender);

    // ---- Phase 2: DSP boot (only with -tgldmicboot) ----
    bool bootRequested {false};
    bool keepRunning {false};
    uint32_t bootState {0};           // 0 idle, 1 done ok, 2 failed
    uint32_t bootAttempts {0};        // boots since load; the per-change FSR trace runs on the first
    bool lastBootFailed {false};      // and after a failed boot only (task 13.2, Req 12.4)
    char bootResult[96] {};
    FailureIsolation::Gating gatingState {};   // DSP clock/power gating change and its saved bits (K11)
    DmaBuffer clBuf, bdlBuf;

    // Every controller write goes through the HdaAccess guard (task 10.2). A
    // refused write is dropped, counted and logged; an MSI start then refuses.
    void w32(uint32_t off, uint32_t v) { if (bar0WriteOk(off, 4, v)) *reinterpret_cast<volatile uint32_t *>(hda + off) = v; }
    void w16(uint32_t off, uint16_t v) { if (bar0WriteOk(off, 2, v)) *reinterpret_cast<volatile uint16_t *>(hda + off) = v; }
    void w8(uint32_t off, uint8_t v)   { if (bar0WriteOk(off, 1, v)) hda[off] = v; }
    void dw32(uint32_t off, uint32_t v) {
        if (HdaAccess::bar4WriteAllowed(accessPolicy(), off, 4)) *reinterpret_cast<volatile uint32_t *>(dsp + off) = v;
        else guardReject("BAR4", off, v);
    }
    bool cfgWrite32(uint32_t off, uint32_t v);   // PCI config writes, guarded
    bool cfgWrite16(uint32_t off, uint16_t v);
    HdaAccess::Policy accessPolicy() const;
    HdaAccess::Layout hdaLayout() const;
    bool bar0WriteOk(uint32_t off, uint32_t width, uint32_t value);
    void guardReject(const char *space, uint32_t off, uint32_t value);
    uint32_t guardRejects {0};
    char guardLast[64] {};
    // MSI fixed descriptor check (K5/K8): reads every SD CTL and PPCTL, no write.
    HdaAccess::Selection msiSelect(bool loader);
    void publishHdaObserver();       // read-only register state (H2-H5), MSI profile only
    bool pollHda(uint32_t off, uint32_t mask, uint32_t want, uint32_t timeoutUs, uint32_t *last = nullptr);
    bool pollDsp(uint32_t off, uint32_t mask, uint32_t want, uint32_t timeoutUs, uint32_t *last = nullptr);

    uint32_t sdOffset(uint32_t globalIndex) { return 0x80 + 0x20 * globalIndex; }
    bool streamStopReset(uint32_t sd);
    // Task 10.4 (Requirements 9.8, 9.9, 12.3): the descriptor claim/release
    // sequences, the gating change and the failure teardown order are the pure
    // templates of FailureIsolation.hpp, run through this backend (the guarded
    // accessors above), so every write still passes the HdaAccess guard.
    struct HdaRegs {
        TGLDmic *t;
        uint32_t r32(uint32_t o) { return t->r32(o); }
        void w32(uint32_t o, uint32_t v) { t->w32(o, v); }
        void w16(uint32_t o, uint16_t v) { t->w16(o, v); }
        void w8(uint32_t o, uint8_t v) { t->w8(o, v); }
        bool poll(uint32_t o, uint32_t m, uint32_t w, uint32_t us) { return t->pollHda(o, m, w, us); }
        uint32_t cfgRead32(uint32_t o) { return t->pci->configRead32(o); }
        void cfgWrite32(uint32_t o, uint32_t v) { t->cfgWrite32(o, v); }
    };
    HdaRegs regs() { return HdaRegs{this}; }
    FailureIsolation::Caps hdaCaps() const { return FailureIsolation::Caps{ppOffset, spbOffset}; }
    FailureIsolation::Claim ldrClaim {}, capClaim {};   // what the loader / capture claim changed
    struct BootOps;                  // FailureIsolation::unwind adapter for the bootDsp tail (DspBoot.cpp)
    struct ServiceUnwind;            // FailureIsolation::unwind adapter for finishService (Capture.cpp)
    bool controllerReachable();      // D0 and memory decoding: BAR accesses reach the controller
    // Terminal failure state (Req 12.3): kTGLDmicStateFailed in getInfo, Failure* in the registry.
    FailureIsolation::Status failState {};
    char failReason[96] {};
    bool failureLatched() const;     // quarantine, or an MSI guard rejection: failed until reboot
    void noteStart(const Lifecycle::StartOutcome &o);
    void setNoSnoop(bool on);
    uint16_t savedDevc {0};
    bool devcChanged {false};
    uint32_t capRetries {0};
    bool regSnapTaken {false};
    void snapshotRegs();
    bool prepareLoaderStream(uint32_t globalIndex, uint32_t tag, size_t fwBytes);
    bool releaseLoaderStream(uint32_t globalIndex);
    void gating(bool enable);
    uint32_t targetCoreMask() const;
    bool corePowerUp();
    bool coreRun();
    void corePowerDown();
    // Firmware integrity gate (task 8.4, Req 7.6/7.7/7.8): verify the firmware
    // image SHA-256 equals the hash pinned for the selected profile before any
    // DSP/HDA write. On mismatch it sets the failure state and returns false so
    // the caller refuses to boot the DSP. `pinnedSha256` is a 64-char hex string.
    bool verifyFirmwareIntegrity(const unsigned char *fw, size_t size,
                                 size_t pinnedSize, const char *pinnedSha256,
                                 const char *profile);
    // Result of the last verifyFirmwareIntegrity() call (InterfaceInfo::FwIntegrity:
    // kFwUnchecked / kFwVerified / kFwRejected), surfaced to the HAL via
    // capabilityBits() as kTGLDmicCapFirmwareOk / kTGLDmicCapFirmwareFail (Req 7.6/7.7).
    uint32_t fwIntegrityState {0};
    InterfaceInfo::Inputs interfaceInputs() const;   // member state -> InterfaceInfo (Capture.cpp)
    bool bootDsp();

    // ---- Phase 3: DMIC capture test (only with -tgldmiccap, implies boot) ----
    bool captureRequested {false};
    uint32_t capInIndex {6};
    uint32_t capStreamTag {7};
    uint32_t bootDelaySec {20};      // boot arg tgldmicdelay=<s>, 10..170
    uint32_t captureState {0};        // 0 idle, 1 ok, 2 failed
    char captureResult[96] {};
    DmaBuffer ringBuf, ptBuf, capBdl;
    OSData *capSnap {nullptr};         // 1 s of raw S32_LE 4ch 48 kHz audio, published as "CaptureSnapshot"
    uint32_t chPeak[4] {}, chMeanAbs[4] {};
    uint64_t capBytes {0};
    static constexpr uint32_t kEnvMax = 100;
    uint32_t env[kEnvMax] {};        // per-100 ms mean |x| of ch0
    uint32_t envLen {0};

    bool ipcSend(const uint32_t *msg, uint32_t words, uint32_t *reply = nullptr, uint32_t replyWords = 0);
    void ackDspNotification();
    bool replay(const IpcMsg *list, uint32_t count, const char *phase);
    bool prepareCaptureStream(uint32_t idx, uint32_t tag);
    bool ensureCaptureBuffers();
    void releaseCaptureBuffers();
    void releaseSessionBuffers();     // page table + BDL; the ring stays (the HAL maps it)
    bool pipelineStart();
    void pipelineStop();
    bool dspAlive(bool logReason = false);
    void watchdog();
    uint32_t wdPm {0xFFFF}, wdGctl {0}, wdAdspcs {0}, wdTicks {0};
    bool captureTest();

    // ---- Phase 4 service state ----
    bool serviceMode {false};
    bool streaming {false};
    bool setupDone {false}, triggered {false};
    uint32_t startCount {0};
    uint64_t generation {0};
    // Open user clients (task 13.2, Req 8.11, 12.5). When the last one closes
    // with no client started and no DMA quarantined, the capture ring and the
    // session buffers are released (Lifecycle::releaseBuffersOnClose), so no
    // DMA buffer outlives the final stop and close.
    uint32_t openClients {0};
    void clientOpened();              // TGLDmicUserClient::start (once per client; friend)
    void clientClosed();              // TGLDmicUserClient close/stop (once per client; friend)
    static IOReturn gatedClientOpened(OSObject *o, void *, void *, void *, void *);
    static IOReturn gatedClientClosed(OSObject *o, void *, void *, void *, void *);
    uint32_t dmaBuffersHeld() const;  // DmaBuffers with memory, published as "DmaBuffersHeld"
    IOCommandGate *gate {nullptr};
    static IOReturn gatedStart(OSObject *o, void *, void *, void *, void *);
    static IOReturn gatedStop(OSObject *o, void *, void *, void *, void *);
    static IOReturn gatedEnsureBuffers(OSObject *o, void *, void *, void *, void *);
    static IOReturn gatedShutdown(OSObject *o, void *, void *, void *, void *);
    // System sleep (task 10.3, Req 9.6/9.7): run from setPowerState(0) when the
    // power held by TGLDmic is taken away. Rules in SleepWake.hpp.
    static IOReturn gatedSleep(OSObject *o, void *, void *, void *, void *);
    Lifecycle::GateIn lifecycleGate() const;   // start-gate inputs (also select the SleepWake::Mode)
    bool captureActive() const { return streaming || setupDone || triggered || captureOwned; }
    // Power management: TGLDmic is a PM child of the HDA driver object (AppleHDAController), which
    // is the PM child of the HDA PCI device. While a client records we hold "on" (state 1), so the
    // HDA driver's idle D3 cannot reset the DSP mid-stream, and IOKit lowers our power (and runs
    // the sleep handler) before the HDA driver changes the controller's power state.
    bool pmJoined {false};
    IOService *pmParent {nullptr};    // the HDA driver (AppleHDAController / HDA-Universal / VoodooHDA), else the PCI device
    uint32_t pmSearchTicks {0};
    bool resetLogged {false};
    void joinPowerParent();
    volatile unsigned long pmState {0};   // last state set by IOKit (setPowerState, PM thread)
    volatile bool pmWanted {false};       // our own request: true between holdPower and releasePower
    volatile bool powerLossPending {false};   // setPowerState(0) is waiting for the gate (system sleep)
    bool startInFlight {false};       // gatedStart running: setup/start IPC replay stops on a power loss
    SleepWake::State sleepState {};
    bool holdPower();                 // request state 1, wait for the grant + D0 + memory decoding
    void releasePower();
    void capFail(const char *what, uint32_t value);
    void fail(const char *what, uint32_t value);
};
