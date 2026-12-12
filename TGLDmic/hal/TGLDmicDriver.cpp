// TGLDmic.driver - Core Audio AudioServerPlugIn exposing the Tiger Lake DSP internal DMIC.
//
// Data path: TGLDmic.kext runs the SOF DSP pipeline; the DSP DMAs S32_LE 48 kHz frames into a
// 64 KB ring (2ch / 8-byte frames for the Acer and MSI profiles, 4ch / 16 bytes on the legacy path).
// This plug-in maps that ring read-only through TGLDmicUserClient, polls the DMA write position,
// derives zero time stamps from it (so Core Audio follows the DSP clock) and copies frames to a
// 2ch S32 physical stream (ch0 = left, ch1 = right) with a software input gain. Core Audio converts
// that to the Float32 virtual format its clients use.
//
// Publication (task 9.1): the device exists only while the driver reports a capture-ready profile
// (EnhancedAudio::publishDecision). Its format comes from the getInfo reply, its UID is a fixed
// per-profile string (EnhancedAudio::deviceUID), and it is a plain built-in input device, so the
// macOS microphone permission applies to every client.
//
// Volume and mute (task 9.2): the input volume and mute controls are applied here, in ReadInput,
// as one effective gain (EnhancedAudio::planGain) published to the IO thread through a lock-free
// atomic. The setters run on coreaudiod's property threads and persist the values through the
// host storage, so they survive a coreaudiod restart. EnhancedAudio::kDspGainControl marks the
// hook for the DSP gain component, which waits for the MSI IPC3 script (task 13.3).
//
// Zero time stamps (task 9.2): EnhancedAudio::DmaClock (DmaClock.hpp) turns the kernel's DMA
// position reports into one stamp per ring, so the device clock follows the DSP's DMA.
//
// Interface guard (task 9.3, Requirements 8.10, 12.4): before opening a TGLDmic service the HAL
// reads its "TGLDmicInterface" registry property. A missing property, a version other than
// kTGLDmicInterfaceVersion, no profile, a firmware failure or pending-IPC3 is a terminal refusal
// for that service (EnhancedAudio::ServiceGuard, VersionGuard.hpp): no device, one log line with
// the registry entry ID, and the service is never opened again. A new service (match
// notification) is evaluated afresh. Other repeated log lines are limited to one per 60 s.
//
// Structure follows Apple's NullAudio AudioServerPlugIn sample: one plug-in object, one device,
// one input stream, one input volume control.

#include <CoreAudio/AudioServerPlugIn.h>
#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#include <mach/mach_time.h>
#include <pthread.h>
#include <atomic>
#include <math.h>
#include <string.h>
#include <time.h>
#include <os/log.h>
#include <dispatch/dispatch.h>
#include "../kext/TGLDmic/TGLDmicShared.h"
#include "EnhancedAudio.hpp"
#include "DmaClock.hpp"
#include "VersionGuard.hpp"
#include "../kext/TGLDmic/LogLimit.hpp"

// Build stamp (task 9.4, Requirements 8.10, 13.1): the kTGLDmicInterfaceVersion this binary was
// compiled with, as a plain string, so scripts/build-hal.sh and the installer can read it from the
// built plug-in (strings) and compare it with the kext's value without loading either.
#define TGLDMIC_STAMP_STR2(x) #x
#define TGLDMIC_STAMP_STR(x) TGLDMIC_STAMP_STR2(x)
__attribute__((used)) static const char kTGLDmicHALInterfaceStamp[] =
    "TGLDmicHALInterfaceVersion=" TGLDMIC_STAMP_STR(kTGLDmicInterfaceVersion);

#define kPlugIn_BundleID   "com.labrouss.TGLDmic.driver"
// Upstream name, kept for every profile (task 9.1 review, evidence/dmic-hal.md): "Internal
// Microphone" is the macOS term for a laptop's own mic and "(TGLDmic)" separates it from the
// AppleHDA analog inputs. The UID and model UID are per profile: EnhancedAudio::deviceUID.
#define kDevice_Name       "Internal Microphone (TGLDmic)"
#define kDevice_Manufacturer "TGLDmic"

enum {
    kObjectID_PlugIn = kAudioObjectPlugInObject,
    kObjectID_Device = 2,
    kObjectID_Stream_Input = 3,
    kObjectID_Volume_Input_Master = 4,
    kObjectID_Mute_Input_Master = 5,
    kObjectID_DataSource_Input_Master = 6,
};

// CoreAudio synthesizes the device input data source from the selector control.
// imic is the genuine internal microphone route, not a transport or model spoof.
static constexpr UInt32 kInternalMicSource = 0x696d6963u;
static const AudioObjectPropertyElement kElementMain = 0;   // kAudioObjectPropertyElementMain (macOS 12 SDK name)
static const Float64 kSampleRate = 48000.0;              // ticks/frame base; must equal the published rate
static const UInt32 kChannels = EnhancedAudio::kDeviceChannels;   // exposed to Core Audio (Req 8.2)
static UInt32 gRingFrames = 4096, gSourceChannels = 4, gFrameBytes = 16;
static const UInt32 kSafetyOffset = 256;
static const UInt32 kLatency = 48;                       // ~1 ms DSP period
using EnhancedAudio::kVolumeMinDB;
using EnhancedAudio::kVolumeMaxDB;
using EnhancedAudio::kVolumeDefaultDB;
// Host storage keys (CopyFromStorage / WriteToStorage; the host scopes them to this plug-in).
#define kStorageKey_InputVolumeDB "InputVolumeDB"         // CFNumber, dB
#define kStorageKey_InputMute     "InputMute"             // CFBoolean

static os_log_t gLog = OS_LOG_DEFAULT;                    // replaced in Initialize
#define LOG(...) os_log(gLog, __VA_ARGS__)
#define LOG_ERROR(...) os_log_error(gLog, __VA_ARGS__)

// Log rate limit (task 9.3, Requirement 12.4): a line that can repeat goes through LOG_LIMITED
// with its own key and is written at most once per EnhancedAudio::kLogIntervalNs (60 s). One-time
// lines (Initialize, a terminal refusal: once per service) are not limited. Per-event lines that
// carry their values (a publication, IO started with its seed, the StopIO DMA-rate report) go
// through LOG_TEXT below: limited by their text (task 13.2).
// gLogMutex is a leaf lock; it may be taken under gPublishMutex or gIOMutex. Never used on the
// IO thread.
enum LogKey : unsigned {
    kLogPublishRefused = 0,          // + (unsigned)Publish: non-terminal "no input device published"
    kLogStartNoService = 16, kLogStartOpen, kLogStartInfo, kLogStartRefused, kLogStartMap,
    kLogConnected, kLogKernelStart, kLogNoDmaPosition, kLogIoStopped, kLogKeyCount
};
static_assert((unsigned)EnhancedAudio::Publish::NoInterfaceVersion < kLogStartNoService,
              "every Publish reason has its own kLogPublishRefused key");
static pthread_mutex_t gLogMutex = PTHREAD_MUTEX_INITIALIZER;
static EnhancedAudio::LogLimiter<kLogKeyCount> gLogLimiter;
static bool logAllowed(unsigned key) {
    pthread_mutex_lock(&gLogMutex);
    const bool ok = gLogLimiter.allow(key, clock_gettime_nsec_np(CLOCK_MONOTONIC));
    pthread_mutex_unlock(&gLogMutex);
    return ok;
}
#define LOG_LIMITED(key, ...) do { if (logAllowed(key)) LOG(__VA_ARGS__); } while (0)
// Task 13.2 (Requirement 12.4): the per-event lines (a publication, IO started, IO stopped with
// its DMA-rate report) carry their values, so they are limited by their text (LogLimit.hpp,
// shared with the kext): an identical line at most once per 60 s, a line with new values at
// once. Formatted on the calling thread (property or publication threads, never the IO thread).
static LogLimit::Table<32> gTextLimiter;   // under gLogMutex
static bool textAllowed(const char *text) {
    pthread_mutex_lock(&gLogMutex);
    const bool ok = gTextLimiter.checkText(text, clock_gettime_nsec_np(CLOCK_MONOTONIC)).emit;
    pthread_mutex_unlock(&gLogMutex);
    return ok;
}
#define LOG_TEXT(...) do { char lt_[320]; snprintf(lt_, sizeof(lt_), __VA_ARGS__); \
                           if (textAllowed(lt_)) LOG("%{public}s", lt_); } while (0)

// ------------------------------------------------------------------------------------------------
// Publication state (task 9.1). Written only by applyPublication under gPublishMutex; gFormat and
// gProfile are stored before gPublished is set (release) and read after it (acquire).
// ------------------------------------------------------------------------------------------------
static pthread_mutex_t gPublishMutex = PTHREAD_MUTEX_INITIALIZER;
static std::atomic<bool> gPublished { false };
static EnhancedAudio::DeviceFormat gFormat {};
static uint64_t gProfile = kTGLDmicProfileNone;
// Terminal refusals by registry entry ID (task 9.3), under gPublishMutex.
static EnhancedAudio::ServiceGuard gGuard;
static IONotificationPortRef gNotifyPort = nullptr;
static io_iterator_t gMatchIter = IO_OBJECT_NULL;

static bool published() { return gPublished.load(std::memory_order_acquire); }

// ------------------------------------------------------------------------------------------------
// State
// ------------------------------------------------------------------------------------------------
static pthread_mutex_t gStateMutex = PTHREAD_MUTEX_INITIALIZER;   // plug-in reference count
static AudioServerPlugInHostRef gHost = nullptr;
static UInt32 gRefCount = 0;
static int gChannelMode = 0;                             // 0: ch0/1, 1: ch2/3, 2: 4ch blend

// Input volume and mute (task 9.2, Requirements 8.5, 8.6). gControlMutex serializes the setters
// (property threads only). The getters read the atomics. The IO thread reads only gHalGain, the
// effective gain from EnhancedAudio::planGain (0 when muted): one lock-free atomic load per buffer,
// no lock, allocation, system call or log on its gain/mute path.
static pthread_mutex_t gControlMutex = PTHREAD_MUTEX_INITIALIZER;
static std::atomic<Float32> gVolumeDB { kVolumeDefaultDB };
static std::atomic<bool> gMuted { false };
static std::atomic<double> gHalGain { EnhancedAudio::dbToGain(kVolumeDefaultDB) };
static_assert(std::atomic<double>::is_always_lock_free && std::atomic<Float32>::is_always_lock_free &&
              std::atomic<bool>::is_always_lock_free, "the IO thread's gain read must be lock-free");

// IO state. gIOMutex is taken by StartIO/StopIO and only try-locked on the IO thread
// (GetZeroTimeStamp, ReadInput), so the IO thread never waits. gDeviceRunning mirrors
// gIORunning > 0 for the DeviceIsRunning property, which therefore never contends with IO.
static pthread_mutex_t gIOMutex = PTHREAD_MUTEX_INITIALIZER;
static UInt64 gIORunning = 0;
static std::atomic<bool> gDeviceRunning { false };

// kernel connection
static io_connect_t gConn = IO_OBJECT_NULL;
static const int32_t *gRing = nullptr;                    // S32_LE x 4ch interleaved
static mach_vm_size_t gRingSize = 0;

// Time base. gTicksPerFrame is set once in Initialize. gClock (under gIOMutex) turns the DMA
// position reports into zero time stamps: least-squares fit of DMA frames against host time,
// one stamp per ring, re-anchored on every StartIO (EnhancedAudio::DmaClock, DmaClock.hpp).
static Float64 gTicksPerFrame = 0;
static EnhancedAudio::DmaClock gClock;

// ---- property-call tracing (first kTraceMax calls) ----
static std::atomic<int> gTraceCount { 0 };
static const int kTraceMax = 0;    // set to e.g. 400 to log the HAL's first property calls (v0.4.1 debugging)
static void fourcc(UInt32 v, char out[5]) {
    for (int i = 0; i < 4; i++) { char ch = (char)((v >> (24 - 8 * i)) & 0xFF); out[i] = (ch >= 32 && ch < 127) ? ch : '?'; }
    out[4] = 0;
}
static void trace(const char *fn, AudioObjectID obj, const AudioObjectPropertyAddress *a, UInt32 size, long result) {
    if (gTraceCount.fetch_add(1) >= kTraceMax || !a) return;
    char sel[5], scope[5]; fourcc(a->mSelector, sel); fourcc(a->mScope, scope);
    LOG("TGLDmic: %{public}s obj %u '%{public}s' scope '%{public}s' el %u -> size %u result %ld", fn, obj, sel, scope,
        a->mElement, size, result);
}

// ------------------------------------------------------------------------------------------------
// Input volume and mute (task 9.2, Requirements 8.5, 8.6)
// ------------------------------------------------------------------------------------------------
// The one place a control value takes effect. Caller holds gControlMutex (property threads,
// Initialize); never called on the IO thread.
static void applyInputGain() {
    const EnhancedAudio::GainPlan p =
        EnhancedAudio::planGain(gVolumeDB.load(), gMuted.load(), EnhancedAudio::kDspGainControl);
    gHalGain.store(p.halGain, std::memory_order_release);
    // DSP gain hook (Requirement 8.5): unreachable while kDspGainControl is false. After task
    // 13.3 adds the driver's gain capability and set-gain method, send p.dspDb / p.dspMute to the
    // kext here when p.dsp is true (IOConnectCallScalarMethod; this is a property thread, not the
    // IO thread). planGain then sets p.halGain to 1, so the HAL applies no second gain.
}

// Persistence across coreaudiod restarts and reboots: the host's per-plug-in storage. Caller
// holds gControlMutex so stored values follow the order of the sets.
static void storeVolume(Float32 db) {
    if (!gHost) return;
    if (CFNumberRef n = CFNumberCreate(kCFAllocatorDefault, kCFNumberFloat32Type, &db)) {
        gHost->WriteToStorage(gHost, CFSTR(kStorageKey_InputVolumeDB), n);
        CFRelease(n);
    }
}
static void storeMute(bool muted) {
    if (gHost) gHost->WriteToStorage(gHost, CFSTR(kStorageKey_InputMute), muted ? kCFBooleanTrue : kCFBooleanFalse);
}
// Initialize: the last stored volume (non-finite or missing -> default, else clamped to the
// range) and mute (a boolean or a number; anything else -> unmuted).
static void restoreControls() {
    bool havedB = false, muted = false;
    Float32 stored = 0;
    CFPropertyListRef v = nullptr;
    if (gHost && gHost->CopyFromStorage(gHost, CFSTR(kStorageKey_InputVolumeDB), &v) == kAudioHardwareNoError && v) {
        havedB = CFGetTypeID(v) == CFNumberGetTypeID() && CFNumberGetValue((CFNumberRef)v, kCFNumberFloat32Type, &stored);
    }
    if (v) { CFRelease(v); v = nullptr; }
    if (gHost && gHost->CopyFromStorage(gHost, CFSTR(kStorageKey_InputMute), &v) == kAudioHardwareNoError && v) {
        SInt32 n = 0;
        if (CFGetTypeID(v) == CFBooleanGetTypeID()) muted = CFBooleanGetValue((CFBooleanRef)v);
        else if (CFGetTypeID(v) == CFNumberGetTypeID() && CFNumberGetValue((CFNumberRef)v, kCFNumberSInt32Type, &n)) muted = n != 0;
    }
    if (v) CFRelease(v);
    pthread_mutex_lock(&gControlMutex);
    gVolumeDB.store(EnhancedAudio::restoredVolumeDb(havedB, stored));
    gMuted.store(muted);
    applyInputGain();
    pthread_mutex_unlock(&gControlMutex);
}

// Driver interface version from the kext's registry property
// (kTGLDmicInterfaceProperty). Readable before IOServiceOpen and independent of
// the getInfo layout, so a kext of another interface version is identified as
// such. Returns false if the property is absent or not a number.
static bool registryInterfaceVersion(io_service_t svc, uint64_t *out) {
    CFTypeRef v = IORegistryEntryCreateCFProperty(svc, CFSTR(kTGLDmicInterfaceProperty), kCFAllocatorDefault, 0);
    if (!v) return false;
    SInt64 n = 0;
    bool ok = CFGetTypeID(v) == CFNumberGetTypeID() && CFNumberGetValue((CFNumberRef)v, kCFNumberSInt64Type, &n) && n >= 0;
    CFRelease(v);
    if (ok) *out = (uint64_t)n;
    return ok;
}

// IORegistry entry ID of a service: the key of its terminal-refusal record (0 if unreadable).
static uint64_t registryEntryId(io_service_t svc) {
    uint64_t id = 0;
    return IORegistryEntryGetRegistryEntryID(svc, &id) == KERN_SUCCESS ? id : 0;
}

// ------------------------------------------------------------------------------------------------
// Terminal refusals (task 9.3, Requirement 8.10). Caller holds gPublishMutex.
// ------------------------------------------------------------------------------------------------
static uint64_t infoField(const uint64_t *info, uint32_t count, int index) {
    return info && count > (uint32_t)index ? info[index] : 0;
}
// The one log line for a service's terminal refusal: expected and actual interface version and
// the registry entry ID. PendingIpc3 (an MSI kext built without its IPC3 script) is default level.
static void logTerminal(EnhancedAudio::Refusal r, const uint64_t *info, uint32_t count, uint64_t service) {
    using EnhancedAudio::Refusal;
    const uint64_t ver = infoField(info, count, kTGLDmicInfoVersion), profile = infoField(info, count, kTGLDmicInfoProfile),
                   caps = infoField(info, count, kTGLDmicInfoCaps), state = infoField(info, count, kTGLDmicInfoState);
    if (r == Refusal::NoInterfaceVersion)
        LOG_ERROR("TGLDmic: no input device published: driver service 0x%llx has no readable \"" kTGLDmicInterfaceProperty
                  "\" property (kext older than interface v2?), HAL interface v%d; logged once for this service, "
                  "re-evaluated only when a new TGLDmic service appears", service, kTGLDmicInterfaceVersion);
    else if (r == Refusal::VersionMismatch)
        LOG_ERROR("TGLDmic: no input device published: interface version mismatch: driver v%llu, HAL v%d expected "
                  "(service 0x%llx); logged once for this service, re-evaluated only when a new TGLDmic service "
                  "appears (install a matching TGLDmic.kext and TGLDmic.driver, then reboot)",
                  ver, kTGLDmicInterfaceVersion, service);
    else if (r == Refusal::PendingIpc3)
        LOG("TGLDmic: no input device published: %{public}s (service 0x%llx, driver v%llu, HAL v%d, profile %llu, "
            "caps 0x%llx, state 0x%llx); logged once for this service", EnhancedAudio::refusalName(r), service, ver,
            kTGLDmicInterfaceVersion, profile, caps, state);
    else
        LOG_ERROR("TGLDmic: no input device published: %{public}s (service 0x%llx, driver v%llu, HAL v%d, profile %llu, "
                  "caps 0x%llx, state 0x%llx); logged once for this service", EnhancedAudio::refusalName(r), service, ver,
                  kTGLDmicInterfaceVersion, profile, caps, state);
}
// Records the terminal refusal behind `d` for `service` and logs it the first time only.
// Returns false (records nothing) when `d` is not a terminal refusal.
static bool refuseOnceLocked(EnhancedAudio::PublishDecision d, const uint64_t *info, uint32_t count, uint64_t service) {
    const EnhancedAudio::Refusal r = EnhancedAudio::terminalRefusal(d);
    if (r == EnhancedAudio::Refusal::None) return false;
    if (gGuard.refuse(service, r)) logTerminal(r, info, count, service);
    return true;
}
static bool refuseOnce(EnhancedAudio::PublishDecision d, const uint64_t *info, uint32_t count, uint64_t service) {
    pthread_mutex_lock(&gPublishMutex);
    const bool terminal = refuseOnceLocked(d, info, count, service);
    pthread_mutex_unlock(&gPublishMutex);
    return terminal;
}
// Step 1 of every open (probe and StartIO): the guard record and the registry property, read
// before IOServiceOpen. Returns true only when the caller may open the service. A refused or
// already-refused service is never opened, mapped or started.
static bool admitService(io_service_t svc, uint64_t service) {
    uint64_t info[kTGLDmicInfoCount] = {};
    uint64_t version = 0;
    const bool have = registryInterfaceVersion(svc, &version);
    info[kTGLDmicInfoVersion] = version;
    pthread_mutex_lock(&gPublishMutex);
    const EnhancedAudio::ProbePlan plan = EnhancedAudio::planProbe(gGuard, service, have, version);
    if (plan.step == EnhancedAudio::ProbeStep::Refuse)
        refuseOnceLocked(plan.decision, have ? info : nullptr, have ? kTGLDmicInfoCount : 0, service);
    pthread_mutex_unlock(&gPublishMutex);
    return plan.step == EnhancedAudio::ProbeStep::Open;
}

// Called by StartIO (first client) on a published device. A terminal refusal found here (for
// example a firmware failure after publication) is recorded and logged once; the start is refused
// but the device is not withdrawn from this thread. Other failures are rate-limited.
static bool openKernel() {
    if (gConn != IO_OBJECT_NULL && gRing) return true;
    io_service_t svc = IOServiceGetMatchingService(MACH_PORT_NULL, IOServiceMatching(kTGLDmicServiceClass));
    if (!svc) { LOG_LIMITED(kLogStartNoService, "TGLDmic: start refused: kext service not found"); return false; }
    // Interface version check, step 1 (Requirement 8.10): the registry property, before the open.
    const uint64_t service = registryEntryId(svc);
    if (!admitService(svc, service)) { IOObjectRelease(svc); return false; }
    kern_return_t kr = IOServiceOpen(svc, mach_task_self(), kTGLDmicUserClientType, &gConn);
    IOObjectRelease(svc);
    if (kr != KERN_SUCCESS) {
        LOG_LIMITED(kLogStartOpen, "TGLDmic: start refused: IOServiceOpen failed 0x%x", kr);
        gConn = IO_OBJECT_NULL; return false;
    }
    // Step 2: the getInfo reply, indexed by the kTGLDmicInfo* names from
    // TGLDmicShared.h and checked by EnhancedAudio::checkInfo (version first,
    // then reply size, service bit, rate and ring geometry).
    uint64_t info[kTGLDmicInfoCount] = {}; uint32_t n = kTGLDmicInfoCount;
    kr = IOConnectCallScalarMethod(gConn, kTGLDmicMethodGetInfo, nullptr, 0, info, &n);
    const EnhancedAudio::InfoStatus st =
        kr == KERN_SUCCESS ? EnhancedAudio::checkInfo(info, n) : EnhancedAudio::InfoStatus::BadCount;
    if (kr != KERN_SUCCESS || st != EnhancedAudio::InfoStatus::Ok) {
        // A getInfo version other than the registry's is terminal; anything else may be transient.
        // kIOReturnBadArgument means the kext's getInfo layout differs from this HAL's.
        if (!(kr == KERN_SUCCESS && refuseOnce({EnhancedAudio::Publish::InfoInvalid, st}, info, n, service)))
            LOG_LIMITED(kLogStartInfo, "TGLDmic: start refused: interface check failed (%{public}s) kr=0x%x driver-ver=%llu "
                "HAL-ver=%d profile=%llu caps=0x%llx", EnhancedAudio::infoStatusName(st), kr, info[kTGLDmicInfoVersion],
                kTGLDmicInterfaceVersion, info[kTGLDmicInfoProfile], info[kTGLDmicInfoCaps]);
        IOServiceClose(gConn); gConn = IO_OBJECT_NULL; return false;
    }
    // The driver must still be capture-ready and report the profile and format the device was
    // published with (task 9.1): a firmware-integrity failure since publication, for example,
    // refuses the start instead of running a stream that delivers silence.
    const EnhancedAudio::PublishDecision pd = EnhancedAudio::publishDecision(info, n);
    const EnhancedAudio::DeviceFormat fmt = EnhancedAudio::deviceFormat(info, n);
    if (refuseOnce(pd, info, n, service)) { IOServiceClose(gConn); gConn = IO_OBJECT_NULL; return false; }
    if (pd.result != EnhancedAudio::Publish::Yes || !published() || info[kTGLDmicInfoProfile] != gProfile ||
        !EnhancedAudio::sameFormat(fmt, gFormat)) {
        LOG_LIMITED(kLogStartRefused, "TGLDmic: start refused: %{public}s (profile %llu, caps 0x%llx, published profile %llu)",
            pd.result != EnhancedAudio::Publish::Yes ? EnhancedAudio::publishName(pd.result) : "format changed since publication",
            info[kTGLDmicInfoProfile], info[kTGLDmicInfoCaps], gProfile);
        IOServiceClose(gConn); gConn = IO_OBJECT_NULL; return false;
    }
    mach_vm_address_t addr = 0; mach_vm_size_t size = 0;
    kr = IOConnectMapMemory64(gConn, kTGLDmicRingMemoryType, mach_task_self(), &addr, &size, kIOMapAnywhere);
    if (kr != KERN_SUCCESS || size < info[kTGLDmicInfoRingBytes]) {
        LOG_LIMITED(kLogStartMap, "TGLDmic: start refused: map ring failed 0x%x size %llu", kr, size);
        IOServiceClose(gConn); gConn = IO_OBJECT_NULL; return false;
    }
    gSourceChannels = fmt.sourceChannels; gFrameBytes = fmt.sourceFrameBytes; gRingFrames = fmt.ringFrames;
    gRing = reinterpret_cast<const int32_t *>(addr); gRingSize = size;
    LOG_LIMITED(kLogConnected, "TGLDmic: connected, interface v%llu, profile %llu, caps 0x%llx, state 0x%llx, ring %llu bytes",
        info[kTGLDmicInfoVersion], info[kTGLDmicInfoProfile], info[kTGLDmicInfoCaps],
        info[kTGLDmicInfoState], size);
    return true;
}

__attribute__((unused)) static void closeKernel() {
    if (gConn != IO_OBJECT_NULL) {
        if (gRing) IOConnectUnmapMemory64(gConn, kTGLDmicRingMemoryType, mach_task_self(), (mach_vm_address_t)gRing);
        IOServiceClose(gConn);
    }
    gConn = IO_OBJECT_NULL; gRing = nullptr; gRingSize = 0;
}

// ------------------------------------------------------------------------------------------------
// Device publication (task 9.1, Requirements 8.2, 8.8, 8.9)
// ------------------------------------------------------------------------------------------------
// The plug-in object always exists; the device and its stream and controls exist only while
// published() is true. The decision is EnhancedAudio::publishDecision over the driver's getInfo
// reply: no device for a pending-IPC3, not-capture-ready, firmware-failed or profile-less driver.
static bool objectExists(AudioObjectID obj) {
    return obj == kObjectID_PlugIn ||
           (published() && obj >= kObjectID_Device && obj <= kObjectID_DataSource_Input_Master);
}

// CoreAudio strings for EnhancedAudio::deviceUID / deviceModelUID (CFSTR needs literals).
static CFStringRef cfDeviceUID(uint64_t profile) {
    return profile == kTGLDmicProfileMsi ? CFSTR(kTGLDmicDeviceUIDMsi) : CFSTR(kTGLDmicDeviceUIDUpstream);
}
static CFStringRef cfDeviceModelUID(uint64_t profile) {
    return profile == kTGLDmicProfileMsi ? CFSTR(kTGLDmicDeviceModelUIDMsi) : CFSTR(kTGLDmicDeviceModelUIDUpstream);
}

static void notifyDeviceListChanged() {
    if (!gHost) return;
    const AudioObjectPropertyAddress changed[2] = {
        { kAudioPlugInPropertyDeviceList, kAudioObjectPropertyScopeGlobal, kElementMain },
        { kAudioObjectPropertyOwnedObjects, kAudioObjectPropertyScopeGlobal, kElementMain } };
    gHost->PropertiesChanged(gHost, kObjectID_PlugIn, 2, changed);
}

// Applies one decision for driver service `service` (its registry entry ID). `info` holds the
// getInfo reply of `count` scalars when there is one. A device that is already published keeps
// the format and UID it was published with. Logging (task 9.3):
// - a publication: once per transition to published;
// - a terminal refusal (VersionGuard.hpp): once per service, through gGuard;
// - any other refusal: at most once per 60 s per reason (LOG_LIMITED).
static EnhancedAudio::Publish applyDecision(EnhancedAudio::PublishDecision d, const uint64_t *info, uint32_t count,
                                            uint64_t service) {
    using EnhancedAudio::Publish;
    const bool now = d.result == Publish::Yes;
    pthread_mutex_lock(&gPublishMutex);
    const bool was = published();
    if (now && !was) {
        gFormat = EnhancedAudio::deviceFormat(info, count);
        gProfile = info[kTGLDmicInfoProfile];
        gPublished.store(true, std::memory_order_release);
        LOG_TEXT("TGLDmic: publishing input device \"%s\" UID %s: profile %llu, %u ch, %u Hz, "
            "S%u_LE %u-byte frames (ring %u ch, %u-byte frames), service 0x%llx", kDevice_Name,
            EnhancedAudio::deviceUID(gProfile), gProfile, gFormat.channels, gFormat.rate,
            gFormat.bitsPerChannel, gFormat.bytesPerFrame, gFormat.sourceChannels, gFormat.sourceFrameBytes, service);
    } else if (!now) {
        if (was) gPublished.store(false, std::memory_order_release);
        if (!refuseOnceLocked(d, info, count, service) && logAllowed(kLogPublishRefused + (unsigned)d.result)) {
            if (info && count > (uint32_t)kTGLDmicInfoCaps)
                LOG("TGLDmic: no input device published: %{public}s (%{public}s; driver v%llu, HAL v%d, "
                    "profile %llu, caps 0x%llx, state 0x%llx, service 0x%llx)", EnhancedAudio::publishName(d.result),
                    EnhancedAudio::infoStatusName(d.info), info[kTGLDmicInfoVersion], kTGLDmicInterfaceVersion,
                    info[kTGLDmicInfoProfile], info[kTGLDmicInfoCaps], info[kTGLDmicInfoState], service);
            else
                LOG("TGLDmic: no input device published: %{public}s (service 0x%llx)",
                    EnhancedAudio::publishName(d.result), service);
        }
    }
    pthread_mutex_unlock(&gPublishMutex);
    if (now != was) notifyDeviceListChanged();
    return d.result;
}
// `probe` is the IOKit probe result; when it is Publish::Yes, publishDecision decides over `info`.
static EnhancedAudio::Publish applyPublication(EnhancedAudio::Publish probe, const uint64_t *info, uint32_t count,
                                               uint64_t service = 0) {
    EnhancedAudio::PublishDecision d { probe, EnhancedAudio::InfoStatus::Ok };
    if (probe == EnhancedAudio::Publish::Yes) d = EnhancedAudio::publishDecision(info, count);
    return applyDecision(d, info, count, service);
}

// Evaluates one TGLDmic service (Initialize and match notifications only; no retry loop).
// 1. A service with a terminal refusal is skipped: no open, no log.
// 2. The registry property: missing or another version refuses without IOServiceOpen.
// 3. getInfo through a short-lived user client: no start, no ring mapping, no DSP access
//    (sGetInfo only reads state); publishDecision decides.
static void probeService(io_service_t svc) {
    using EnhancedAudio::Publish;
    const uint64_t service = registryEntryId(svc);
    uint64_t info[kTGLDmicInfoCount] = {};
    uint32_t n = kTGLDmicInfoCount;
    uint64_t version = 0;
    const bool have = registryInterfaceVersion(svc, &version);
    pthread_mutex_lock(&gPublishMutex);
    const EnhancedAudio::ProbePlan plan = EnhancedAudio::planProbe(gGuard, service, have, version);
    pthread_mutex_unlock(&gPublishMutex);
    if (plan.step == EnhancedAudio::ProbeStep::Skip) return;
    if (plan.step == EnhancedAudio::ProbeStep::Refuse) {
        info[kTGLDmicInfoVersion] = version;
        applyDecision(plan.decision, have ? info : nullptr, have ? n : 0, service);
        return;
    }
    io_connect_t c = IO_OBJECT_NULL;
    if (IOServiceOpen(svc, mach_task_self(), kTGLDmicUserClientType, &c) != KERN_SUCCESS) {
        applyPublication(Publish::OpenFailed, nullptr, 0, service);
        return;
    }
    kern_return_t kr = IOConnectCallScalarMethod(c, kTGLDmicMethodGetInfo, nullptr, 0, info, &n);
    IOServiceClose(c);
    if (kr != KERN_SUCCESS) applyPublication(Publish::InfoCallFailed, nullptr, 0, service);
    else applyPublication(Publish::Yes, info, n, service);
}

// Probes every newly matched TGLDmic service. Returns the number of services seen.
static unsigned drainMatches(io_iterator_t it) {
    unsigned seen = 0;
    for (io_service_t svc; (svc = IOIteratorNext(it)) != IO_OBJECT_NULL; ++seen) {
        probeService(svc);
        IOObjectRelease(svc);
    }
    return seen;
}
static void serviceMatched(void *, io_iterator_t it) { drainMatches(it); }
static void initialDrain(void *seen) { *static_cast<unsigned *>(seen) = drainMatches(gMatchIter); }

// Called once from Initialize. A first-match notification covers a driver service that registers
// after coreaudiod loads the plug-in; the initial drain (on the notification queue, so the two
// never race on the iterator) probes a service that is already registered.
static void startPublication() {
    unsigned seen = 0;
    dispatch_queue_t q = dispatch_queue_create(kPlugIn_BundleID ".publish", DISPATCH_QUEUE_SERIAL);
    gNotifyPort = q ? IONotificationPortCreate(MACH_PORT_NULL) : nullptr;
    if (gNotifyPort) IONotificationPortSetDispatchQueue(gNotifyPort, q);
    if (gNotifyPort && IOServiceAddMatchingNotification(gNotifyPort, kIOFirstMatchNotification,
            IOServiceMatching(kTGLDmicServiceClass), serviceMatched, nullptr, &gMatchIter) == KERN_SUCCESS) {
        dispatch_sync_f(q, &seen, initialDrain);
        // The port, its queue and gMatchIter stay for the life of coreaudiod: the plug-in interface has
        // no unload entry point (Release reaching 0 is followed by no Initialize), and process exit
        // releases them.
    } else {
        // Task 13.2 (Req 12.5): a failed registration keeps nothing it created.
        if (gMatchIter != IO_OBJECT_NULL) { IOObjectRelease(gMatchIter); gMatchIter = IO_OBJECT_NULL; }
        if (gNotifyPort) { IONotificationPortDestroy(gNotifyPort); gNotifyPort = nullptr; }
        if (q) dispatch_release(q);
        LOG("TGLDmic: service notification unavailable; probing once");
        if (io_service_t svc = IOServiceGetMatchingService(MACH_PORT_NULL, IOServiceMatching(kTGLDmicServiceClass))) {
            seen = 1; probeService(svc); IOObjectRelease(svc);
        }
    }
    if (!seen) applyPublication(EnhancedAudio::Publish::NoService, nullptr, 0);
}

// Feeds one kernel position report (TGLDmic::gatedPosition: DPIB byte offset, the host time read
// right after it, the stream generation) to gClock. Caller holds gIOMutex. False when the call
// fails or the clock has no anchor; a report the clock rejects (behind the previous one) leaves
// the existing anchor in use. This Mach call is the only DMA position source the interface has
// (no shared position page), so GetZeroTimeStamp and ReadInput make it on the IO thread.
static bool updatePosition() {
    uint64_t out[3] = {}; uint32_t n = 3;
    if (IOConnectCallScalarMethod(gConn, kTGLDmicMethodGetPosition, nullptr, 0, out, &n) != KERN_SUCCESS || n != 3)
        return false;
    gClock.update(out[0], out[1], out[2]);
    return gClock.anchored();
}

// ------------------------------------------------------------------------------------------------
// Forward declarations of the interface
// ------------------------------------------------------------------------------------------------
static HRESULT QueryInterface(void *, REFIID, LPVOID *);
static ULONG AddRef(void *);
static ULONG Release(void *);
static OSStatus Initialize(AudioServerPlugInDriverRef, AudioServerPlugInHostRef);
static OSStatus CreateDevice(AudioServerPlugInDriverRef, CFDictionaryRef, const AudioServerPlugInClientInfo *, AudioObjectID *);
static OSStatus DestroyDevice(AudioServerPlugInDriverRef, AudioObjectID);
static OSStatus AddDeviceClient(AudioServerPlugInDriverRef, AudioObjectID, const AudioServerPlugInClientInfo *);
static OSStatus RemoveDeviceClient(AudioServerPlugInDriverRef, AudioObjectID, const AudioServerPlugInClientInfo *);
static OSStatus PerformDeviceConfigurationChange(AudioServerPlugInDriverRef, AudioObjectID, UInt64, void *);
static OSStatus AbortDeviceConfigurationChange(AudioServerPlugInDriverRef, AudioObjectID, UInt64, void *);
static Boolean HasProperty(AudioServerPlugInDriverRef, AudioObjectID, pid_t, const AudioObjectPropertyAddress *);
static OSStatus IsPropertySettable(AudioServerPlugInDriverRef, AudioObjectID, pid_t, const AudioObjectPropertyAddress *, Boolean *);
static OSStatus GetPropertyDataSize(AudioServerPlugInDriverRef, AudioObjectID, pid_t, const AudioObjectPropertyAddress *, UInt32, const void *, UInt32 *);
static OSStatus GetPropertyData(AudioServerPlugInDriverRef, AudioObjectID, pid_t, const AudioObjectPropertyAddress *, UInt32, const void *, UInt32, UInt32 *, void *);
static OSStatus SetPropertyData(AudioServerPlugInDriverRef, AudioObjectID, pid_t, const AudioObjectPropertyAddress *, UInt32, const void *, UInt32, const void *);
static OSStatus StartIO(AudioServerPlugInDriverRef, AudioObjectID, UInt32);
static OSStatus StopIO(AudioServerPlugInDriverRef, AudioObjectID, UInt32);
static OSStatus GetZeroTimeStamp(AudioServerPlugInDriverRef, AudioObjectID, UInt32, Float64 *, UInt64 *, UInt64 *);
static OSStatus WillDoIOOperation(AudioServerPlugInDriverRef, AudioObjectID, UInt32, UInt32, Boolean *, Boolean *);
static OSStatus BeginIOOperation(AudioServerPlugInDriverRef, AudioObjectID, UInt32, UInt32, UInt32, const AudioServerPlugInIOCycleInfo *);
static OSStatus DoIOOperation(AudioServerPlugInDriverRef, AudioObjectID, AudioObjectID, UInt32, UInt32, UInt32, const AudioServerPlugInIOCycleInfo *, void *, void *);
static OSStatus EndIOOperation(AudioServerPlugInDriverRef, AudioObjectID, UInt32, UInt32, UInt32, const AudioServerPlugInIOCycleInfo *);

static AudioServerPlugInDriverInterface gInterface = {
    nullptr, QueryInterface, AddRef, Release, Initialize, CreateDevice, DestroyDevice, AddDeviceClient,
    RemoveDeviceClient, PerformDeviceConfigurationChange, AbortDeviceConfigurationChange, HasProperty,
    IsPropertySettable, GetPropertyDataSize, GetPropertyData, SetPropertyData, StartIO, StopIO, GetZeroTimeStamp,
    WillDoIOOperation, BeginIOOperation, DoIOOperation, EndIOOperation
};
static AudioServerPlugInDriverInterface *gInterfacePtr = &gInterface;
static AudioServerPlugInDriverRef gDriverRef = &gInterfacePtr;

// ------------------------------------------------------------------------------------------------
// Factory and IUnknown
// ------------------------------------------------------------------------------------------------
extern "C" void *TGLDmic_Create(CFAllocatorRef, CFUUIDRef requestedTypeUUID) {
    if (CFEqual(requestedTypeUUID, kAudioServerPlugInTypeUUID)) return gDriverRef;
    return nullptr;
}

static HRESULT QueryInterface(void *inDriver, REFIID inUUID, LPVOID *outInterface) {
    if (inDriver != gDriverRef || !outInterface) return kAudioHardwareBadObjectError;
    CFUUIDRef req = CFUUIDCreateFromUUIDBytes(nullptr, inUUID);
    HRESULT r = E_NOINTERFACE;
    if (CFEqual(req, IUnknownUUID) || CFEqual(req, kAudioServerPlugInDriverInterfaceUUID)) {
        pthread_mutex_lock(&gStateMutex); ++gRefCount; pthread_mutex_unlock(&gStateMutex);
        *outInterface = gDriverRef; r = S_OK;
    }
    CFRelease(req);
    return r;
}

static ULONG AddRef(void *inDriver) {
    if (inDriver != gDriverRef) return 0;
    pthread_mutex_lock(&gStateMutex); ULONG r = ++gRefCount; pthread_mutex_unlock(&gStateMutex);
    return r;
}

static ULONG Release(void *inDriver) {
    if (inDriver != gDriverRef) return 0;
    pthread_mutex_lock(&gStateMutex); ULONG r = gRefCount ? --gRefCount : 0; pthread_mutex_unlock(&gStateMutex);
    return r;
}

static OSStatus Initialize(AudioServerPlugInDriverRef inDriver, AudioServerPlugInHostRef inHost) {
    if (inDriver != gDriverRef) return kAudioHardwareBadObjectError;
    gHost = inHost;
    gLog = os_log_create(kPlugIn_BundleID, "driver");
    mach_timebase_info_data_t tb; mach_timebase_info(&tb);
    gTicksPerFrame = (1e9 * (Float64)tb.denom / (Float64)tb.numer) / kSampleRate;
    restoreControls();
    LOG("TGLDmic: plug-in initialized, ticks/frame %f, input volume %.1f dB%{public}s", gTicksPerFrame,
        (double)gVolumeDB.load(), gMuted.load() ? " (muted)" : "");
    startPublication();
    return kAudioHardwareNoError;
}

static OSStatus CreateDevice(AudioServerPlugInDriverRef, CFDictionaryRef, const AudioServerPlugInClientInfo *, AudioObjectID *) { return kAudioHardwareUnsupportedOperationError; }
static OSStatus DestroyDevice(AudioServerPlugInDriverRef, AudioObjectID) { return kAudioHardwareUnsupportedOperationError; }
static OSStatus AddDeviceClient(AudioServerPlugInDriverRef inDriver, AudioObjectID inDevice, const AudioServerPlugInClientInfo *) {
    return (inDriver == gDriverRef && inDevice == kObjectID_Device && published()) ? kAudioHardwareNoError : kAudioHardwareBadObjectError;
}
static OSStatus RemoveDeviceClient(AudioServerPlugInDriverRef inDriver, AudioObjectID inDevice, const AudioServerPlugInClientInfo *) {
    return (inDriver == gDriverRef && inDevice == kObjectID_Device) ? kAudioHardwareNoError : kAudioHardwareBadObjectError;
}
static OSStatus PerformDeviceConfigurationChange(AudioServerPlugInDriverRef, AudioObjectID, UInt64, void *) { return kAudioHardwareNoError; }
static OSStatus AbortDeviceConfigurationChange(AudioServerPlugInDriverRef, AudioObjectID, UInt64, void *) { return kAudioHardwareNoError; }

// ------------------------------------------------------------------------------------------------
// Properties
// ------------------------------------------------------------------------------------------------
// Formats of the published device, from gFormat (the getInfo reply, EnhancedAudio::deviceFormat).
// Physical = what ReadInput delivers: the DSP pipeline's sample format, signed little-endian
// integer (S32_LE, no big-endian flag), gFormat.channels channels. Virtual = Core Audio's
// canonical Float32 at the same rate and channel count; Core Audio converts between them.
static Float64 deviceRate() { return (Float64)gFormat.rate; }
static AudioStreamBasicDescription physicalFormat() {
    AudioStreamBasicDescription f = {};
    f.mSampleRate = deviceRate();
    f.mFormatID = kAudioFormatLinearPCM;
    f.mFormatFlags = kAudioFormatFlagIsSignedInteger | kAudioFormatFlagIsPacked;
    f.mBytesPerPacket = gFormat.bytesPerFrame;
    f.mFramesPerPacket = 1;
    f.mBytesPerFrame = gFormat.bytesPerFrame;
    f.mChannelsPerFrame = gFormat.channels;
    f.mBitsPerChannel = gFormat.bitsPerChannel;
    return f;
}
static AudioStreamBasicDescription virtualFormat() {
    AudioStreamBasicDescription f = {};
    f.mSampleRate = deviceRate();
    f.mFormatID = kAudioFormatLinearPCM;
    f.mFormatFlags = kAudioFormatFlagIsFloat | kAudioFormatFlagsNativeEndian | kAudioFormatFlagIsPacked;
    f.mBytesPerPacket = 4 * gFormat.channels;
    f.mFramesPerPacket = 1;
    f.mBytesPerFrame = 4 * gFormat.channels;
    f.mChannelsPerFrame = gFormat.channels;
    f.mBitsPerChannel = 32;
    return f;
}
static AudioStreamBasicDescription streamFormat(AudioObjectPropertySelector sel) {
    return sel == kAudioStreamPropertyPhysicalFormat || sel == kAudioStreamPropertyAvailablePhysicalFormats
         ? physicalFormat() : virtualFormat();
}
// A set request matches when it names the same rate, channels, sample type (float / signed
// integer, endianness) and bit depth; other flag bits are not compared.
static bool sameStreamFormat(const AudioStreamBasicDescription &a, const AudioStreamBasicDescription &b) {
    const UInt32 kind = kAudioFormatFlagIsFloat | kAudioFormatFlagIsSignedInteger | kAudioFormatFlagIsBigEndian;
    return a.mSampleRate == b.mSampleRate && a.mFormatID == b.mFormatID && a.mChannelsPerFrame == b.mChannelsPerFrame &&
           a.mBitsPerChannel == b.mBitsPerChannel && (a.mFormatFlags & kind) == (b.mFormatFlags & kind);
}

static Boolean HasPropertyImpl(AudioServerPlugInDriverRef inDriver, AudioObjectID obj, pid_t, const AudioObjectPropertyAddress *a) {
    if (inDriver != gDriverRef || !a || !objectExists(obj)) return false;
    switch (obj) {
    case kObjectID_PlugIn:
        switch (a->mSelector) {
        case kAudioObjectPropertyBaseClass: case kAudioObjectPropertyClass: case kAudioObjectPropertyOwner:
        case kAudioObjectPropertyManufacturer: case kAudioObjectPropertyOwnedObjects:
        case kAudioPlugInPropertyDeviceList: case kAudioPlugInPropertyTranslateUIDToDevice:
        case kAudioPlugInPropertyResourceBundle:
            return true;
        }
        return false;
    case kObjectID_Device:
        switch (a->mSelector) {
        case kAudioObjectPropertyBaseClass: case kAudioObjectPropertyClass: case kAudioObjectPropertyOwner:
        case kAudioObjectPropertyName: case kAudioObjectPropertyManufacturer: case kAudioObjectPropertyOwnedObjects:
        case kAudioDevicePropertyDeviceUID: case kAudioDevicePropertyModelUID: case kAudioDevicePropertyTransportType:
        case kAudioObjectPropertyModelName:
        case kAudioDevicePropertyRelatedDevices: case kAudioDevicePropertyClockDomain: case kAudioDevicePropertyDeviceIsAlive:
        case kAudioDevicePropertyDeviceIsRunning: case kAudioObjectPropertyControlList:
        case kAudioDevicePropertyNominalSampleRate: case kAudioDevicePropertyAvailableNominalSampleRates:
        case kAudioDevicePropertyIsHidden: case kAudioDevicePropertyZeroTimeStampPeriod: case kAudioDevicePropertyStreams:
        // Answered in every scope, as in Apple's NullAudio: the HAL queries e.g. the output-scope
        // safety offset even on an input-only device, and drops the device if that call fails.
        case kAudioDevicePropertyDeviceCanBeDefaultDevice: case kAudioDevicePropertyDeviceCanBeDefaultSystemDevice:
        case kAudioDevicePropertyLatency: case kAudioDevicePropertySafetyOffset:
        case kAudioDevicePropertyPreferredChannelsForStereo: case kAudioDevicePropertyPreferredChannelLayout:
            return true;
        }
        return false;
    case kObjectID_Stream_Input:
        switch (a->mSelector) {
        case kAudioObjectPropertyBaseClass: case kAudioObjectPropertyClass: case kAudioObjectPropertyOwner:
        case kAudioObjectPropertyOwnedObjects: case kAudioStreamPropertyIsActive: case kAudioStreamPropertyDirection:
        case kAudioStreamPropertyTerminalType: case kAudioStreamPropertyStartingChannel: case kAudioStreamPropertyLatency:
        case kAudioStreamPropertyVirtualFormat: case kAudioStreamPropertyPhysicalFormat:
        case kAudioStreamPropertyAvailableVirtualFormats: case kAudioStreamPropertyAvailablePhysicalFormats:
            return true;
        }
        return false;
    case kObjectID_DataSource_Input_Master:
        switch (a->mSelector) {
        case kAudioObjectPropertyBaseClass: case kAudioObjectPropertyClass: case kAudioObjectPropertyOwner:
        case kAudioObjectPropertyOwnedObjects: case kAudioObjectPropertyName:
        case kAudioControlPropertyScope: case kAudioControlPropertyElement:
        case kAudioSelectorControlPropertyCurrentItem: case kAudioSelectorControlPropertyAvailableItems:
        case kAudioSelectorControlPropertyItemName: return true;
        }
        return false;
    case kObjectID_Mute_Input_Master:
        switch(a->mSelector) {
        case kAudioObjectPropertyBaseClass: case kAudioObjectPropertyClass: case kAudioObjectPropertyOwner:
        case kAudioObjectPropertyOwnedObjects: case kAudioControlPropertyScope: case kAudioControlPropertyElement:
        case kAudioBooleanControlPropertyValue: return true;
        } return false;
    case kObjectID_Volume_Input_Master:
        switch (a->mSelector) {
        case kAudioObjectPropertyBaseClass: case kAudioObjectPropertyClass: case kAudioObjectPropertyOwner:
        case kAudioObjectPropertyOwnedObjects: case kAudioControlPropertyScope: case kAudioControlPropertyElement:
        case kAudioLevelControlPropertyScalarValue: case kAudioLevelControlPropertyDecibelValue:
        case kAudioLevelControlPropertyDecibelRange: case kAudioLevelControlPropertyConvertScalarToDecibels:
        case kAudioLevelControlPropertyConvertDecibelsToScalar:
            return true;
        }
        return false;
    }
    return false;
}

static OSStatus IsPropertySettableImpl(AudioServerPlugInDriverRef inDriver, AudioObjectID obj, pid_t pid,
                                   const AudioObjectPropertyAddress *a, Boolean *out) {
    if (inDriver != gDriverRef || !a || !out) return kAudioHardwareIllegalOperationError;
    if (!objectExists(obj)) return kAudioHardwareBadObjectError;
    if (!HasPropertyImpl(inDriver, obj, pid, a)) return kAudioHardwareUnknownPropertyError;
    *out = false;
    // Fixed single source, but accept idempotent selection by CoreAudio.
    if (obj == kObjectID_DataSource_Input_Master && a->mSelector == kAudioSelectorControlPropertyCurrentItem) *out = true;
    if (obj == kObjectID_Mute_Input_Master && a->mSelector == kAudioBooleanControlPropertyValue) *out = true;
    if (obj == kObjectID_Volume_Input_Master &&
        (a->mSelector == kAudioLevelControlPropertyScalarValue || a->mSelector == kAudioLevelControlPropertyDecibelValue))
        *out = true;
    if (obj == kObjectID_Stream_Input &&
        (a->mSelector == kAudioStreamPropertyVirtualFormat || a->mSelector == kAudioStreamPropertyPhysicalFormat))
        *out = true;   // accepted only if it equals the single supported format
    if (obj == kObjectID_Device && a->mSelector == kAudioDevicePropertyNominalSampleRate) *out = true;
    return kAudioHardwareNoError;
}

static OSStatus GetPropertyDataSizeImpl(AudioServerPlugInDriverRef inDriver, AudioObjectID obj, pid_t pid,
                                    const AudioObjectPropertyAddress *a, UInt32, const void *, UInt32 *out) {
    if (inDriver != gDriverRef || !a || !out) return kAudioHardwareIllegalOperationError;
    if (!objectExists(obj)) return kAudioHardwareBadObjectError;
    if (!HasPropertyImpl(inDriver, obj, pid, a)) return kAudioHardwareUnknownPropertyError;
    switch (a->mSelector) {
    case kAudioObjectPropertyBaseClass: case kAudioObjectPropertyClass: case kAudioControlPropertyScope:
        *out = sizeof(AudioClassID); return 0;
    case kAudioObjectPropertyOwner: case kAudioPlugInPropertyTranslateUIDToDevice:
        *out = sizeof(AudioObjectID); return 0;
    case kAudioObjectPropertyName: case kAudioObjectPropertyManufacturer: case kAudioDevicePropertyDeviceUID:
    case kAudioDevicePropertyModelUID: case kAudioPlugInPropertyResourceBundle:
    case kAudioObjectPropertyModelName: case kAudioSelectorControlPropertyItemName:
        *out = sizeof(CFStringRef); return 0;
    case kAudioObjectPropertyOwnedObjects:
        *out = (obj == kObjectID_PlugIn ? (published() ? 1 : 0)
                : (obj == kObjectID_Device && a->mScope != kAudioObjectPropertyScopeOutput) ? 4 : 0)
               * sizeof(AudioObjectID); return 0;
    case kAudioPlugInPropertyDeviceList:
        *out = (published() ? 1 : 0) * sizeof(AudioObjectID); return 0;
    case kAudioDevicePropertyRelatedDevices:
        *out = sizeof(AudioObjectID); return 0;
    case kAudioDevicePropertyStreams:
        *out = (a->mScope == kAudioObjectPropertyScopeOutput ? 0 : 1) * sizeof(AudioObjectID); return 0;
    case kAudioObjectPropertyControlList:
        *out = a->mScope == kAudioObjectPropertyScopeOutput ? 0 : 3*sizeof(AudioObjectID); return 0;
    case kAudioDevicePropertyNominalSampleRate:
        *out = sizeof(Float64); return 0;
    case kAudioDevicePropertyAvailableNominalSampleRates:
        *out = sizeof(AudioValueRange); return 0;
    case kAudioDevicePropertyPreferredChannelsForStereo:
        *out = 2 * sizeof(UInt32); return 0;
    case kAudioDevicePropertyPreferredChannelLayout:
        *out = offsetof(AudioChannelLayout, mChannelDescriptions) + kChannels * sizeof(AudioChannelDescription); return 0;
    case kAudioStreamPropertyVirtualFormat: case kAudioStreamPropertyPhysicalFormat:
        *out = sizeof(AudioStreamBasicDescription); return 0;
    case kAudioStreamPropertyAvailableVirtualFormats: case kAudioStreamPropertyAvailablePhysicalFormats:
        *out = sizeof(AudioStreamRangedDescription); return 0;
    case kAudioLevelControlPropertyScalarValue: case kAudioLevelControlPropertyDecibelValue:
    case kAudioLevelControlPropertyConvertScalarToDecibels: case kAudioLevelControlPropertyConvertDecibelsToScalar:
        *out = sizeof(Float32); return 0;
    case kAudioLevelControlPropertyDecibelRange:
        *out = sizeof(AudioValueRange); return 0;
    default:
        *out = sizeof(UInt32); return 0;    // all remaining properties are UInt32
    }
}

#define NEED(sz) do { if (inDataSize < (sz)) return kAudioHardwareBadPropertySizeError; *outDataSize = (sz); } while (0)

static OSStatus GetPropertyDataImpl(AudioServerPlugInDriverRef inDriver, AudioObjectID obj, pid_t pid,
                                const AudioObjectPropertyAddress *a, UInt32 qSize, const void *qData,
                                UInt32 inDataSize, UInt32 *outDataSize, void *outData) {
    if (inDriver != gDriverRef || !a || !outDataSize || !outData) return kAudioHardwareIllegalOperationError;
    if (!objectExists(obj)) return kAudioHardwareBadObjectError;
    if (!HasPropertyImpl(inDriver, obj, pid, a)) return kAudioHardwareUnknownPropertyError;
    auto u32 = static_cast<UInt32 *>(outData);
    auto ids = static_cast<AudioObjectID *>(outData);
    auto str = static_cast<CFStringRef *>(outData);

    if (obj == kObjectID_PlugIn) {
        switch (a->mSelector) {
        case kAudioObjectPropertyBaseClass: NEED(sizeof(AudioClassID)); *u32 = kAudioObjectClassID; return 0;
        case kAudioObjectPropertyClass: NEED(sizeof(AudioClassID)); *u32 = kAudioPlugInClassID; return 0;
        case kAudioObjectPropertyOwner: NEED(sizeof(AudioObjectID)); *ids = kAudioObjectUnknown; return 0;
        case kAudioObjectPropertyManufacturer: NEED(sizeof(CFStringRef)); *str = CFSTR(kDevice_Manufacturer); return 0;
        case kAudioObjectPropertyOwnedObjects: case kAudioPlugInPropertyDeviceList:
            *outDataSize = published() && inDataSize >= sizeof(AudioObjectID) ? sizeof(AudioObjectID) : 0;
            if (*outDataSize) ids[0] = kObjectID_Device;
            return 0;
        case kAudioPlugInPropertyTranslateUIDToDevice: {
            NEED(sizeof(AudioObjectID));
            CFStringRef uid = (qSize == sizeof(CFStringRef) && qData) ? *static_cast<const CFStringRef *>(qData) : nullptr;
            *ids = (published() && uid && CFStringCompare(uid, cfDeviceUID(gProfile), 0) == kCFCompareEqualTo)
                 ? kObjectID_Device : kAudioObjectUnknown;
            return 0;
        }
        case kAudioPlugInPropertyResourceBundle: NEED(sizeof(CFStringRef)); *str = CFSTR(""); return 0;
        }
    } else if (obj == kObjectID_Device) {
        switch (a->mSelector) {
        case kAudioObjectPropertyBaseClass: NEED(sizeof(AudioClassID)); *u32 = kAudioObjectClassID; return 0;
        case kAudioObjectPropertyClass: NEED(sizeof(AudioClassID)); *u32 = kAudioDeviceClassID; return 0;
        case kAudioObjectPropertyOwner: NEED(sizeof(AudioObjectID)); *ids = kObjectID_PlugIn; return 0;
        case kAudioObjectPropertyName: NEED(sizeof(CFStringRef)); *str = CFSTR(kDevice_Name); return 0;
        case kAudioObjectPropertyModelName: NEED(sizeof(CFStringRef)); *str = CFSTR("Intel SST Digital Microphone Array"); return 0;
        case kAudioObjectPropertyManufacturer: NEED(sizeof(CFStringRef)); *str = CFSTR(kDevice_Manufacturer); return 0;
        case kAudioDevicePropertyDeviceUID: NEED(sizeof(CFStringRef)); *str = cfDeviceUID(gProfile); return 0;
        case kAudioDevicePropertyModelUID: NEED(sizeof(CFStringRef)); *str = cfDeviceModelUID(gProfile); return 0;
        case kAudioObjectPropertyOwnedObjects: {
            UInt32 n = 0;
            if (a->mScope != kAudioObjectPropertyScopeOutput) {
                if (inDataSize >= (n + 1) * sizeof(AudioObjectID)) ids[n++] = kObjectID_Stream_Input;
                if (inDataSize >= (n + 1) * sizeof(AudioObjectID)) ids[n++] = kObjectID_Volume_Input_Master;
                if (inDataSize >= (n + 1) * sizeof(AudioObjectID)) ids[n++] = kObjectID_Mute_Input_Master;
                if (inDataSize >= (n + 1) * sizeof(AudioObjectID)) ids[n++] = kObjectID_DataSource_Input_Master;
            }
            *outDataSize = n * sizeof(AudioObjectID); return 0;
        }
        case kAudioDevicePropertyStreams:
            *outDataSize = (a->mScope != kAudioObjectPropertyScopeOutput && inDataSize >= sizeof(AudioObjectID)) ? sizeof(AudioObjectID) : 0;
            if (*outDataSize) ids[0] = kObjectID_Stream_Input;
            return 0;
        case kAudioObjectPropertyControlList:
            *outDataSize = 0;
            if (a->mScope != kAudioObjectPropertyScopeOutput) {
                UInt32 n=0;
                const AudioObjectID controls[]={kObjectID_Volume_Input_Master,kObjectID_Mute_Input_Master,kObjectID_DataSource_Input_Master};
                while(n<3 && inDataSize >= (n+1)*sizeof(AudioObjectID)) { ids[n]=controls[n]; ++n; }
                *outDataSize=n*sizeof(AudioObjectID);
            } return 0;
        case kAudioDevicePropertyTransportType: NEED(sizeof(UInt32)); *u32 = kAudioDeviceTransportTypeBuiltIn; return 0;
        case kAudioDevicePropertyRelatedDevices:
            *outDataSize = inDataSize >= sizeof(AudioObjectID) ? sizeof(AudioObjectID) : 0;
            if (*outDataSize) ids[0] = kObjectID_Device;
            return 0;
        case kAudioDevicePropertyClockDomain: NEED(sizeof(UInt32)); *u32 = 0; return 0;
        case kAudioDevicePropertyDeviceIsAlive: NEED(sizeof(UInt32)); *u32 = 1; return 0;
        case kAudioDevicePropertyDeviceIsRunning:
            NEED(sizeof(UInt32)); *u32 = gDeviceRunning.load() ? 1 : 0; return 0;
        case kAudioDevicePropertyDeviceCanBeDefaultDevice: NEED(sizeof(UInt32)); *u32 = a->mScope != kAudioObjectPropertyScopeOutput; return 0;
        case kAudioDevicePropertyDeviceCanBeDefaultSystemDevice: NEED(sizeof(UInt32)); *u32 = 0; return 0;
        case kAudioDevicePropertyLatency: NEED(sizeof(UInt32)); *u32 = a->mScope == kAudioObjectPropertyScopeOutput ? 0 : kLatency; return 0;
        case kAudioDevicePropertySafetyOffset: NEED(sizeof(UInt32)); *u32 = a->mScope == kAudioObjectPropertyScopeOutput ? 0 : kSafetyOffset; return 0;
        case kAudioDevicePropertyNominalSampleRate: NEED(sizeof(Float64)); *static_cast<Float64 *>(outData) = deviceRate(); return 0;
        case kAudioDevicePropertyAvailableNominalSampleRates: {
            *outDataSize = inDataSize >= sizeof(AudioValueRange) ? sizeof(AudioValueRange) : 0;
            if (*outDataSize) { auto r = static_cast<AudioValueRange *>(outData); r->mMinimum = r->mMaximum = deviceRate(); }
            return 0;
        }
        case kAudioDevicePropertyIsHidden: NEED(sizeof(UInt32)); *u32 = 0; return 0;
        case kAudioDevicePropertyZeroTimeStampPeriod:   // one ring: 8192 frames (MSI, Acer), 4096 (legacy)
            NEED(sizeof(UInt32)); *u32 = EnhancedAudio::zeroTimeStampPeriod(gFormat.ringFrames); return 0;
        case kAudioDevicePropertyPreferredChannelsForStereo: NEED(2 * sizeof(UInt32)); u32[0] = 1; u32[1] = 2; return 0;
        case kAudioDevicePropertyPreferredChannelLayout: {
            UInt32 sz = offsetof(AudioChannelLayout, mChannelDescriptions) + kChannels * sizeof(AudioChannelDescription);
            NEED(sz);
            auto l = static_cast<AudioChannelLayout *>(outData);
            l->mChannelLayoutTag = kAudioChannelLayoutTag_UseChannelDescriptions;
            l->mChannelBitmap = 0;
            l->mNumberChannelDescriptions = kChannels;
            for (UInt32 i = 0; i < kChannels; i++) {
                l->mChannelDescriptions[i].mChannelLabel = kAudioChannelLabel_Left + i;
                l->mChannelDescriptions[i].mChannelFlags = 0;
                l->mChannelDescriptions[i].mCoordinates[0] = l->mChannelDescriptions[i].mCoordinates[1] =
                    l->mChannelDescriptions[i].mCoordinates[2] = 0;
            }
            return 0;
        }
        }
    } else if (obj == kObjectID_Stream_Input) {
        switch (a->mSelector) {
        case kAudioObjectPropertyBaseClass: NEED(sizeof(AudioClassID)); *u32 = kAudioObjectClassID; return 0;
        case kAudioObjectPropertyClass: NEED(sizeof(AudioClassID)); *u32 = kAudioStreamClassID; return 0;
        case kAudioObjectPropertyOwner: NEED(sizeof(AudioObjectID)); *ids = kObjectID_Device; return 0;
        case kAudioObjectPropertyOwnedObjects: *outDataSize = 0; return 0;
        case kAudioStreamPropertyIsActive: NEED(sizeof(UInt32)); *u32 = 1; return 0;
        case kAudioStreamPropertyDirection: NEED(sizeof(UInt32)); *u32 = 1; return 0;           // 1 = input
        case kAudioStreamPropertyTerminalType: NEED(sizeof(UInt32)); *u32 = kAudioStreamTerminalTypeMicrophone; return 0;
        case kAudioStreamPropertyStartingChannel: NEED(sizeof(UInt32)); *u32 = 1; return 0;
        case kAudioStreamPropertyLatency: NEED(sizeof(UInt32)); *u32 = 0; return 0;
        case kAudioStreamPropertyVirtualFormat: case kAudioStreamPropertyPhysicalFormat:
            NEED(sizeof(AudioStreamBasicDescription)); *static_cast<AudioStreamBasicDescription *>(outData) = streamFormat(a->mSelector); return 0;
        case kAudioStreamPropertyAvailableVirtualFormats: case kAudioStreamPropertyAvailablePhysicalFormats: {
            *outDataSize = inDataSize >= sizeof(AudioStreamRangedDescription) ? sizeof(AudioStreamRangedDescription) : 0;
            if (*outDataSize) {
                auto r = static_cast<AudioStreamRangedDescription *>(outData);
                r->mFormat = streamFormat(a->mSelector);
                r->mSampleRateRange.mMinimum = r->mSampleRateRange.mMaximum = deviceRate();
            }
            return 0;
        }
        }
    } else if (obj == kObjectID_DataSource_Input_Master) {
        switch(a->mSelector) {
        case kAudioObjectPropertyBaseClass: NEED(sizeof(AudioClassID)); *u32=kAudioSelectorControlClassID; return 0;
        case kAudioObjectPropertyClass: NEED(sizeof(AudioClassID)); *u32=kAudioDataSourceControlClassID; return 0;
        case kAudioObjectPropertyOwner: NEED(sizeof(AudioObjectID)); *ids=kObjectID_Device; return 0;
        case kAudioObjectPropertyOwnedObjects: *outDataSize=0; return 0;
        case kAudioObjectPropertyName: NEED(sizeof(CFStringRef)); *str=CFSTR("Input Source"); return 0;
        case kAudioControlPropertyScope: NEED(sizeof(AudioObjectPropertyScope)); *u32=kAudioObjectPropertyScopeInput; return 0;
        case kAudioControlPropertyElement: NEED(sizeof(AudioObjectPropertyElement)); *u32=kElementMain; return 0;
        case kAudioSelectorControlPropertyCurrentItem: case kAudioSelectorControlPropertyAvailableItems:
            NEED(sizeof(UInt32)); *u32=kInternalMicSource; return 0;
        case kAudioSelectorControlPropertyItemName: {
            if(qSize!=sizeof(UInt32) || !qData) return kAudioHardwareBadPropertySizeError;
            UInt32 item=0; memcpy(&item,qData,sizeof(item));
            if(item!=kInternalMicSource) return kAudioHardwareIllegalOperationError;
            NEED(sizeof(CFStringRef)); *str=CFSTR("Internal Microphone"); return 0;
        }
        }
    } else if (obj == kObjectID_Mute_Input_Master) {
        switch(a->mSelector) {
        case kAudioObjectPropertyBaseClass: NEED(sizeof(AudioClassID)); *u32=kAudioBooleanControlClassID; return 0;
        case kAudioObjectPropertyClass: NEED(sizeof(AudioClassID)); *u32=kAudioMuteControlClassID; return 0;
        case kAudioObjectPropertyOwner: NEED(sizeof(AudioObjectID)); *ids=kObjectID_Device; return 0;
        case kAudioObjectPropertyOwnedObjects: *outDataSize=0; return 0;
        case kAudioControlPropertyScope: NEED(sizeof(AudioObjectPropertyScope)); *u32=kAudioObjectPropertyScopeInput; return 0;
        case kAudioControlPropertyElement: NEED(sizeof(AudioObjectPropertyElement)); *u32=kElementMain; return 0;
        case kAudioBooleanControlPropertyValue: NEED(sizeof(UInt32)); *u32=gMuted.load(); return 0;
        }
    } else if (obj == kObjectID_Volume_Input_Master) {
        switch (a->mSelector) {
        case kAudioObjectPropertyBaseClass: NEED(sizeof(AudioClassID)); *u32 = kAudioLevelControlClassID; return 0;
        case kAudioObjectPropertyClass: NEED(sizeof(AudioClassID)); *u32 = kAudioVolumeControlClassID; return 0;
        case kAudioObjectPropertyOwner: NEED(sizeof(AudioObjectID)); *ids = kObjectID_Device; return 0;
        case kAudioObjectPropertyOwnedObjects: *outDataSize = 0; return 0;
        case kAudioControlPropertyScope: NEED(sizeof(AudioObjectPropertyScope)); *u32 = kAudioObjectPropertyScopeInput; return 0;
        case kAudioControlPropertyElement: NEED(sizeof(AudioObjectPropertyElement)); *u32 = kElementMain; return 0;
        case kAudioLevelControlPropertyScalarValue:
            NEED(sizeof(Float32)); *static_cast<Float32 *>(outData) = EnhancedAudio::dbToScalar(gVolumeDB.load()); return 0;
        case kAudioLevelControlPropertyDecibelValue: NEED(sizeof(Float32)); *static_cast<Float32 *>(outData) = gVolumeDB.load(); return 0;
        case kAudioLevelControlPropertyDecibelRange: {
            NEED(sizeof(AudioValueRange));
            auto r = static_cast<AudioValueRange *>(outData); r->mMinimum = kVolumeMinDB; r->mMaximum = kVolumeMaxDB; return 0;
        }
        // In/out conversions: the value in outData is converted in place; NaN and infinities are refused.
        case kAudioLevelControlPropertyConvertScalarToDecibels: {
            if (inDataSize < sizeof(Float32)) return kAudioHardwareBadPropertySizeError;
            auto v = static_cast<Float32 *>(outData);
            if (!EnhancedAudio::finiteValue(*v)) return kAudioHardwareIllegalOperationError;
            *v = EnhancedAudio::scalarToDb(*v); *outDataSize = sizeof(Float32); return 0;
        }
        case kAudioLevelControlPropertyConvertDecibelsToScalar: {
            if (inDataSize < sizeof(Float32)) return kAudioHardwareBadPropertySizeError;
            auto v = static_cast<Float32 *>(outData);
            if (!EnhancedAudio::finiteValue(*v)) return kAudioHardwareIllegalOperationError;
            *v = EnhancedAudio::dbToScalar(*v); *outDataSize = sizeof(Float32); return 0;
        }
        }
    }
    return kAudioHardwareUnknownPropertyError;
}


// ---- traced entry points ----
static Boolean HasProperty(AudioServerPlugInDriverRef d, AudioObjectID obj, pid_t pid, const AudioObjectPropertyAddress *a) {
    Boolean r = HasPropertyImpl(d, obj, pid, a);
    trace("Has", obj, a, 0, r);
    return r;
}
static OSStatus IsPropertySettable(AudioServerPlugInDriverRef d, AudioObjectID obj, pid_t pid, const AudioObjectPropertyAddress *a, Boolean *out) {
    OSStatus r = IsPropertySettableImpl(d, obj, pid, a, out);
    trace("Settable", obj, a, 0, r);
    return r;
}
static OSStatus GetPropertyDataSize(AudioServerPlugInDriverRef d, AudioObjectID obj, pid_t pid, const AudioObjectPropertyAddress *a,
                                    UInt32 qs, const void *qd, UInt32 *out) {
    OSStatus r = GetPropertyDataSizeImpl(d, obj, pid, a, qs, qd, out);
    trace("Size", obj, a, out ? *out : 0, r);
    return r;
}
static OSStatus GetPropertyData(AudioServerPlugInDriverRef d, AudioObjectID obj, pid_t pid, const AudioObjectPropertyAddress *a,
                                UInt32 qs, const void *qd, UInt32 inSize, UInt32 *outSize, void *out) {
    OSStatus r = GetPropertyDataImpl(d, obj, pid, a, qs, qd, inSize, outSize, out);
    trace("Get", obj, a, outSize ? *outSize : 0, r);
    return r;
}

static OSStatus SetPropertyData(AudioServerPlugInDriverRef inDriver, AudioObjectID obj, pid_t pid,
                                const AudioObjectPropertyAddress *a, UInt32, const void *, UInt32 inDataSize, const void *inData) {
    if (inDriver != gDriverRef || !a || !inData) return kAudioHardwareIllegalOperationError;
    if (!objectExists(obj)) return kAudioHardwareBadObjectError;
    if (!HasPropertyImpl(inDriver, obj, pid, a)) return kAudioHardwareUnknownPropertyError;
    if (obj == kObjectID_DataSource_Input_Master && a->mSelector == kAudioSelectorControlPropertyCurrentItem) {
        if (inDataSize != sizeof(UInt32)) return kAudioHardwareBadPropertySizeError;
        UInt32 item=0; memcpy(&item,inData,sizeof(item));
        return item == kInternalMicSource ? kAudioHardwareNoError : kAudioHardwareIllegalOperationError;
    }
    // Volume and mute: validated, applied (applyInputGain) and stored under gControlMutex;
    // the change notification is sent after the lock is released.
    if (obj == kObjectID_Mute_Input_Master && a->mSelector == kAudioBooleanControlPropertyValue) {
        if (inDataSize != sizeof(UInt32)) return kAudioHardwareBadPropertySizeError;
        UInt32 raw = 0; memcpy(&raw, inData, sizeof(raw));
        const bool value = raw != 0;
        pthread_mutex_lock(&gControlMutex);
        const bool changed = gMuted.load() != value;
        if (changed) { gMuted.store(value); applyInputGain(); storeMute(value); }
        pthread_mutex_unlock(&gControlMutex);
        if (changed && gHost) {
            AudioObjectPropertyAddress addr={kAudioBooleanControlPropertyValue,kAudioObjectPropertyScopeGlobal,kElementMain};
            gHost->PropertiesChanged(gHost,kObjectID_Mute_Input_Master,1,&addr);
        }
        return kAudioHardwareNoError;
    }
    if (obj == kObjectID_Volume_Input_Master &&
        (a->mSelector == kAudioLevelControlPropertyScalarValue || a->mSelector == kAudioLevelControlPropertyDecibelValue)) {
        if (inDataSize != sizeof(Float32)) return kAudioHardwareBadPropertySizeError;
        Float32 v = 0; memcpy(&v, inData, sizeof(v));
        if (!EnhancedAudio::finiteValue(v)) return kAudioHardwareIllegalOperationError;   // NaN gain would reach the IO path
        const Float32 db = a->mSelector == kAudioLevelControlPropertyScalarValue ? EnhancedAudio::scalarToDb(v)
                                                                                : EnhancedAudio::clampDb(v);
        pthread_mutex_lock(&gControlMutex);
        const bool changed = db != gVolumeDB.load();
        if (changed) { gVolumeDB.store(db); applyInputGain(); storeVolume(db); }
        pthread_mutex_unlock(&gControlMutex);
        if (changed && gHost) {
            AudioObjectPropertyAddress addr[2] = {
                { kAudioLevelControlPropertyScalarValue, kAudioObjectPropertyScopeGlobal, kElementMain },
                { kAudioLevelControlPropertyDecibelValue, kAudioObjectPropertyScopeGlobal, kElementMain } };
            gHost->PropertiesChanged(gHost, kObjectID_Volume_Input_Master, 2, addr);
        }
        return kAudioHardwareNoError;
    }
    if (obj == kObjectID_Stream_Input &&
        (a->mSelector == kAudioStreamPropertyVirtualFormat || a->mSelector == kAudioStreamPropertyPhysicalFormat)) {
        if (inDataSize != sizeof(AudioStreamBasicDescription)) return kAudioHardwareBadPropertySizeError;
        auto f = static_cast<const AudioStreamBasicDescription *>(inData);
        if (!sameStreamFormat(*f, streamFormat(a->mSelector))) return kAudioDeviceUnsupportedFormatError;
        return kAudioHardwareNoError;
    }
    if (obj == kObjectID_Device && a->mSelector == kAudioDevicePropertyNominalSampleRate) {
        if (inDataSize != sizeof(Float64)) return kAudioHardwareBadPropertySizeError;
        return *static_cast<const Float64 *>(inData) == deviceRate() ? kAudioHardwareNoError : kAudioHardwareIllegalOperationError;
    }
    return kAudioHardwareUnsupportedOperationError;
}

// ------------------------------------------------------------------------------------------------
// IO
// ------------------------------------------------------------------------------------------------
static OSStatus StartIO(AudioServerPlugInDriverRef inDriver, AudioObjectID inDevice, UInt32) {
    if (inDriver != gDriverRef || inDevice != kObjectID_Device || !published()) return kAudioHardwareBadObjectError;
    OSStatus r = kAudioHardwareNoError;
    pthread_mutex_lock(&gIOMutex);
    if (gIORunning == 0) {
        CFPropertyListRef pref = CFPreferencesCopyAppValue(CFSTR("ChannelMode"), CFSTR("com.labrouss.TGLDmic"));
        if (pref) {
            if (CFGetTypeID(pref) == CFNumberGetTypeID()) {
                int val = 0;
                if (CFNumberGetValue((CFNumberRef)pref, kCFNumberIntType, &val)) gChannelMode = val;
            }
            CFRelease(pref);
        }
        if (!openKernel()) r = kAudioHardwareNotRunningError;
        else {
            kern_return_t kr = IOConnectCallScalarMethod(gConn, kTGLDmicMethodStart, nullptr, 0, nullptr, nullptr);
            if (kr != KERN_SUCCESS) {
                LOG_LIMITED(kLogKernelStart, "TGLDmic: kernel start failed 0x%x", kr);
                r = kAudioHardwareNotRunningError;
            }
            else {
                // New IO session: new anchor and seed from the first report, empty fit, fresh rate
                // statistics. Nothing from an earlier start/stop cycle is reused.
                gClock.configure(gRingFrames, gFrameBytes, gTicksPerFrame);
                if (!updatePosition()) {
                    IOConnectCallScalarMethod(gConn, kTGLDmicMethodStop, nullptr, 0, nullptr, nullptr);
                    LOG_LIMITED(kLogNoDmaPosition, "TGLDmic: no DMA position"); r = kAudioHardwareNotRunningError;
                }
            }
        }
    }
    if (r == kAudioHardwareNoError) gIORunning++;
    else if (!gIORunning) closeKernel();
    gDeviceRunning.store(gIORunning > 0);
    const UInt64 clients = gIORunning;
    const UInt64 seed = gClock.seed();
    pthread_mutex_unlock(&gIOMutex);
    if (r == kAudioHardwareNoError)
        LOG_TEXT("TGLDmic: IO started (%llu clients, channelMode %d, time stamp seed %llu, period %u frames)", clients,
                 gChannelMode, seed, EnhancedAudio::zeroTimeStampPeriod(gRingFrames));
    return r;
}

static OSStatus StopIO(AudioServerPlugInDriverRef inDriver, AudioObjectID inDevice, UInt32) {
    if (inDriver != gDriverRef || inDevice != kObjectID_Device) return kAudioHardwareBadObjectError;
    pthread_mutex_lock(&gIOMutex);
    bool stopped = false, measured = false, flagged = false;
    int32_t ppm = 0, maxPpm = 0;
    if (gIORunning > 0 && --gIORunning == 0 && gConn != IO_OBJECT_NULL) {
        IOConnectCallScalarMethod(gConn, kTGLDmicMethodStop, nullptr, 0, nullptr, nullptr);
        closeKernel();
        stopped = true;
        measured = gClock.rateMeasured(); flagged = gClock.rateOutOfTolerance();
        ppm = gClock.rateDeviationPpm(); maxPpm = gClock.maxRateDeviationPpm();
    }
    gDeviceRunning.store(gIORunning > 0);
    pthread_mutex_unlock(&gIOMutex);
    // The DMA rate check of the session that just ended, logged here, never on the IO thread.
    if (stopped && flagged)
        LOG_TEXT("TGLDmic: IO stopped; DMA clock outside tolerance: %d ppm from nominal (max |%d| ppm, tolerance "
                 "+/-%d ppm); time stamps followed the DMA", ppm, maxPpm, EnhancedAudio::kRateTolerancePpm);
    else if (stopped && measured)
        LOG_TEXT("TGLDmic: IO stopped; DMA clock %d ppm from nominal (max |%d| ppm)", ppm, maxPpm);
    else if (stopped)
        LOG_LIMITED(kLogIoStopped, "TGLDmic: IO stopped");
    return kAudioHardwareNoError;
}

// Called on the IO thread. Never waits: the IO mutex is only try-locked (StartIO/StopIO hold it
// briefly). The stamp comes from the DMA position (gClock), refreshed by this call.
static OSStatus GetZeroTimeStamp(AudioServerPlugInDriverRef inDriver, AudioObjectID inDevice, UInt32,
                                 Float64 *outSampleTime, UInt64 *outHostTime, UInt64 *outSeed) {
    if (inDriver != gDriverRef || inDevice != kObjectID_Device) return kAudioHardwareBadObjectError;
    if (!outSampleTime || !outHostTime || !outSeed) return kAudioHardwareIllegalOperationError;
    if (pthread_mutex_trylock(&gIOMutex) != 0) return kAudioHardwareNotRunningError;
    const bool ok = gIORunning && gConn != IO_OBJECT_NULL && updatePosition() &&
                    gClock.zeroTimeStamp(outSampleTime, outHostTime, outSeed);
    pthread_mutex_unlock(&gIOMutex);
    return ok ? kAudioHardwareNoError : kAudioHardwareNotRunningError;
}

static OSStatus WillDoIOOperation(AudioServerPlugInDriverRef inDriver, AudioObjectID inDevice, UInt32, UInt32 op,
                                  Boolean *outWillDo, Boolean *outInPlace) {
    if (inDriver != gDriverRef || inDevice != kObjectID_Device) return kAudioHardwareBadObjectError;
    if (outWillDo) *outWillDo = (op == kAudioServerPlugInIOOperationReadInput);
    if (outInPlace) *outInPlace = true;
    return kAudioHardwareNoError;
}

static OSStatus BeginIOOperation(AudioServerPlugInDriverRef inDriver, AudioObjectID inDevice, UInt32, UInt32, UInt32,
                                 const AudioServerPlugInIOCycleInfo *) {
    return (inDriver == gDriverRef && inDevice == kObjectID_Device) ? kAudioHardwareNoError : kAudioHardwareBadObjectError;
}

static OSStatus DoIOOperation(AudioServerPlugInDriverRef inDriver, AudioObjectID inDevice, AudioObjectID inStream,
                              UInt32, UInt32 op, UInt32 frames, const AudioServerPlugInIOCycleInfo *cycle,
                              void *mainBuffer, void *) {
    if (inDriver != gDriverRef || inDevice != kObjectID_Device) return kAudioHardwareBadObjectError;
    if (op != kAudioServerPlugInIOOperationReadInput || inStream != kObjectID_Stream_Input || !mainBuffer) return kAudioHardwareNoError;
    auto out = static_cast<SInt32 *>(mainBuffer);           // physical format: S32, kChannels interleaved
    memset(out,0,(size_t)frames*kChannels*sizeof(SInt32));
    // Volume and mute: one lock-free atomic load of the effective gain; 0 (muted) leaves the
    // zeroed buffer without touching the ring or the kernel.
    const double g = gHalGain.load(std::memory_order_acquire);
    if (!cycle || !(g > 0) || pthread_mutex_trylock(&gIOMutex)!=0) return kAudioHardwareNoError;
    const int32_t *ring = gRing;
    if (!ring || !gIORunning || !updatePosition()) { pthread_mutex_unlock(&gIOMutex); return kAudioHardwareNoError; }
    Float64 st = cycle->mInputTime.mSampleTime;
    if (!(st>=0 && st < 9007199254740992.0)) { pthread_mutex_unlock(&gIOMutex); return kAudioHardwareNoError; }
    UInt64 t = (UInt64)st;
    if (!EnhancedAudio::readableWindow(t,frames,gClock.totalFrames(),gRingFrames,kSafetyOffset) ||
        gRingSize < (uint64_t)gRingFrames * gFrameBytes) {
        pthread_mutex_unlock(&gIOMutex);
        return kAudioHardwareNoError;
    }
    for (UInt32 i = 0; i < frames; i++) {
        const int32_t *f = ring + ((t + i) % gRingFrames) * gSourceChannels;
        EnhancedAudio::stereoS32(f, gSourceChannels, gChannelMode, g, out + kChannels * i);
    }
    pthread_mutex_unlock(&gIOMutex);
    return kAudioHardwareNoError;
}

static OSStatus EndIOOperation(AudioServerPlugInDriverRef inDriver, AudioObjectID inDevice, UInt32, UInt32, UInt32,
                               const AudioServerPlugInIOCycleInfo *) {
    return (inDriver == gDriverRef && inDevice == kObjectID_Device) ? kAudioHardwareNoError : kAudioHardwareBadObjectError;
}
