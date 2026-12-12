// Test actual HAL callbacks without hardware. Does not test coreaudiod synthesis or Siri.
// Task 9.3: a version mismatch or missing interface property withdraws/blocks the device and is
// recorded once per service; a new service is evaluated afresh.
// Task 9.2: input volume/mute (range, scalar/dB mapping, NaN refusal, effective IO gain, host-storage
// persistence across a simulated coreaudiod restart) and the zero-time-stamp period (one ring).
// Task 9.1: the device exists only after applyPublication accepts a capture-ready reply; its
// UID, transport, scope and stream formats come from that reply. Build (CoreAudio SDK):
//   c++ -std=c++17 -Wall -Wextra -Werror -Wno-unused-parameter -Ikext/TGLDmic tests/hal_source_contract.cpp
//       -framework CoreAudio -framework CoreFoundation -framework IOKit -o /tmp/hal_source_contract
#include "../hal/TGLDmicDriver.cpp"
#include "InterfaceInfo.hpp"   // the MSI caps the shipped kext reports (task 8.5)
#include <cassert>
#include <cmath>
#include <cstdio>
#include <initializer_list>
#ifdef NDEBUG
#error "hal_source_contract relies on assert(); build without NDEBUG"
#endif
static void reply(uint64_t profile, uint64_t caps, uint64_t channels, uint64_t state, uint64_t out[kTGLDmicInfoCount]) {
    out[kTGLDmicInfoVersion] = kTGLDmicInterfaceVersion; out[kTGLDmicInfoState] = state;
    out[kTGLDmicInfoRate] = 48000; out[kTGLDmicInfoChannels] = channels; out[kTGLDmicInfoRingBytes] = 65536;
    out[kTGLDmicInfoFrameBytes] = channels * 4; out[kTGLDmicInfoProfile] = profile; out[kTGLDmicInfoCaps] = caps;
}
static UInt32 deviceCount() {
    AudioObjectPropertyAddress a = {kAudioPlugInPropertyDeviceList, kAudioObjectPropertyScopeGlobal, 0};
    UInt32 size = 99, used = 99; AudioObjectID ids[2] = {};
    assert(GetPropertyDataSizeImpl(gDriverRef, kObjectID_PlugIn, 0, &a, 0, nullptr, &size) == 0);
    assert(GetPropertyDataImpl(gDriverRef, kObjectID_PlugIn, 0, &a, 0, nullptr, sizeof(ids), &used, ids) == 0);
    assert(size == used && (used == 0 || ids[0] == kObjectID_Device));
    return used / sizeof(AudioObjectID);
}
static CFStringRef uidOfDevice() {
    AudioObjectPropertyAddress a = {kAudioDevicePropertyDeviceUID, kAudioObjectPropertyScopeGlobal, 0};
    UInt32 used = 0; CFStringRef s = nullptr;
    assert(GetPropertyDataImpl(gDriverRef, kObjectID_Device, 0, &a, 0, nullptr, sizeof(s), &used, &s) == 0);
    return s;
}
// --- Task 9.2: volume/mute controls, persistence, zero-time-stamp period -------------
// A host with in-memory storage stands in for coreaudiod's per-plug-in storage, so a
// "coreaudiod restart" is: reset the control state, then restoreControls() (Initialize).
static CFMutableDictionaryRef gStore = nullptr;
static int gChangedCalls = 0;
static OSStatus hostChanged(AudioServerPlugInHostRef, AudioObjectID, UInt32, const AudioObjectPropertyAddress *) {
    ++gChangedCalls; return 0;
}
static OSStatus hostCopy(AudioServerPlugInHostRef, CFStringRef key, CFPropertyListRef *out) {
    CFPropertyListRef v = CFDictionaryGetValue(gStore, key);
    *out = v ? CFRetain(v) : nullptr;
    return v ? kAudioHardwareNoError : kAudioHardwareUnspecifiedError;
}
static OSStatus hostWrite(AudioServerPlugInHostRef, CFStringRef key, CFPropertyListRef v) { CFDictionarySetValue(gStore, key, v); return 0; }
static OSStatus hostDelete(AudioServerPlugInHostRef, CFStringRef key) { CFDictionaryRemoveValue(gStore, key); return 0; }
static OSStatus hostConfig(AudioServerPlugInHostRef, AudioObjectID, UInt64, void *) { return 0; }
static const AudioServerPlugInHostInterface kTestHost = { hostChanged, hostCopy, hostWrite, hostDelete, hostConfig };

static OSStatus getF(AudioObjectPropertySelector sel, Float32 *v) {
    AudioObjectPropertyAddress p = {sel, kAudioObjectPropertyScopeGlobal, 0}; UInt32 used = 0;
    return GetPropertyDataImpl(gDriverRef, kObjectID_Volume_Input_Master, 0, &p, 0, nullptr, sizeof(*v), &used, v);
}
static Float32 volDb() { Float32 v = -1; assert(getF(kAudioLevelControlPropertyDecibelValue, &v) == 0); return v; }
static Float32 volScalar() { Float32 v = -1; assert(getF(kAudioLevelControlPropertyScalarValue, &v) == 0); return v; }
static OSStatus setVol(AudioObjectPropertySelector sel, Float32 v) {
    AudioObjectPropertyAddress p = {sel, kAudioObjectPropertyScopeGlobal, 0};
    return SetPropertyData(gDriverRef, kObjectID_Volume_Input_Master, 0, &p, 0, nullptr, sizeof(v), &v);
}
static UInt32 muteValue() {
    AudioObjectPropertyAddress p = {kAudioBooleanControlPropertyValue, kAudioObjectPropertyScopeGlobal, 0};
    UInt32 v = 99, used = 0;
    assert(GetPropertyDataImpl(gDriverRef, kObjectID_Mute_Input_Master, 0, &p, 0, nullptr, sizeof(v), &used, &v) == 0);
    return v;
}
static OSStatus setMute(UInt32 v) {
    AudioObjectPropertyAddress p = {kAudioBooleanControlPropertyValue, kAudioObjectPropertyScopeGlobal, 0};
    return SetPropertyData(gDriverRef, kObjectID_Mute_Input_Master, 0, &p, 0, nullptr, sizeof(v), &v);
}
static Float32 storedDb() {
    CFNumberRef n = (CFNumberRef)CFDictionaryGetValue(gStore, CFSTR(kStorageKey_InputVolumeDB));
    Float32 v = -1; assert(n && CFNumberGetValue(n, kCFNumberFloat32Type, &v)); return v;
}
static void coreaudiodRestart() {   // upstream start-up values, then Initialize's restore
    gVolumeDB.store(kVolumeDefaultDB); gMuted.store(false); gHalGain.store(EnhancedAudio::dbToGain(kVolumeDefaultDB));
    restoreControls();
}
static void checkTask92() {
    assert(published());   // MSI device published by main()
    gStore = CFDictionaryCreateMutable(nullptr, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    gHost = &kTestHost;
    UInt32 used = 0, v = 0;
    // Zero-time-stamp period = one ring (65536 B / 8 B = 8192 frames); not running; no stamp without IO.
    AudioObjectPropertyAddress p = {kAudioDevicePropertyZeroTimeStampPeriod, kAudioObjectPropertyScopeGlobal, 0};
    assert(GetPropertyDataImpl(gDriverRef, kObjectID_Device, 0, &p, 0, nullptr, sizeof(v), &used, &v) == 0);
    assert(v == 8192 && v == gFormat.ringFrames && v == EnhancedAudio::zeroTimeStampPeriod(65536 / 8));
    p.mSelector = kAudioDevicePropertyDeviceIsRunning;
    assert(GetPropertyDataImpl(gDriverRef, kObjectID_Device, 0, &p, 0, nullptr, sizeof(v), &used, &v) == 0 && v == 0);
    Float64 st = 0; UInt64 ht = 0, seed = 0;
    assert(GetZeroTimeStamp(gDriverRef, kObjectID_Device, 0, &st, &ht, &seed) == kAudioHardwareNotRunningError);
    // Empty storage (first run): upstream default +12 dB, unmuted.
    coreaudiodRestart();
    assert(volDb() == 12.f && std::fabs(volScalar() - 1.f / 3.f) < 1e-6f && muteValue() == 0);
    assert(gHalGain.load() == EnhancedAudio::dbToGain(12.f));
    {
        AudioValueRange r = {}; AudioObjectPropertyAddress q = {kAudioLevelControlPropertyDecibelRange, kAudioObjectPropertyScopeGlobal, 0};
        assert(GetPropertyDataImpl(gDriverRef, kObjectID_Volume_Input_Master, 0, &q, 0, nullptr, sizeof(r), &used, &r) == 0);
        assert(r.mMinimum == 0.0 && r.mMaximum == 36.0);
    }
    // dB and scalar sets: applied to the IO gain, stored, announced once per change.
    const int c0 = gChangedCalls;
    assert(setVol(kAudioLevelControlPropertyDecibelValue, 20.f) == 0 && volDb() == 20.f && storedDb() == 20.f);
    assert(gHalGain.load() == EnhancedAudio::dbToGain(20.f) && gChangedCalls == c0 + 1);
    assert(setVol(kAudioLevelControlPropertyDecibelValue, 20.f) == 0 && gChangedCalls == c0 + 1);   // unchanged: no notification
    assert(setVol(kAudioLevelControlPropertyScalarValue, 0.5f) == 0 && volDb() == 18.f && volScalar() == 0.5f && storedDb() == 18.f);
    assert(setVol(kAudioLevelControlPropertyDecibelValue, 99.f) == 0 && volDb() == 36.f);            // clamped
    assert(setVol(kAudioLevelControlPropertyScalarValue, -1.f) == 0 && volDb() == 0.f && gHalGain.load() == 1.0);
    // NaN and infinities are refused and change nothing (a NaN gain would reach the IO path).
    assert(setVol(kAudioLevelControlPropertyScalarValue, NAN) == kAudioHardwareIllegalOperationError);
    assert(setVol(kAudioLevelControlPropertyDecibelValue, INFINITY) == kAudioHardwareIllegalOperationError);
    assert(setVol(kAudioLevelControlPropertyDecibelValue, -INFINITY) == kAudioHardwareIllegalOperationError);
    assert(volDb() == 0.f && gHalGain.load() == 1.0 && storedDb() == 0.f);
    {
        AudioObjectPropertyAddress q = {kAudioLevelControlPropertyDecibelValue, kAudioObjectPropertyScopeGlobal, 0};
        UInt16 small = 0;
        assert(SetPropertyData(gDriverRef, kObjectID_Volume_Input_Master, 0, &q, 0, nullptr, sizeof(small), &small) ==
               kAudioHardwareBadPropertySizeError);
        Float32 c = 0.25f;
        q.mSelector = kAudioLevelControlPropertyConvertScalarToDecibels;
        assert(GetPropertyDataImpl(gDriverRef, kObjectID_Volume_Input_Master, 0, &q, 0, nullptr, sizeof(c), &used, &c) == 0 && c == 9.f);
        c = 27.f; q.mSelector = kAudioLevelControlPropertyConvertDecibelsToScalar;
        assert(GetPropertyDataImpl(gDriverRef, kObjectID_Volume_Input_Master, 0, &q, 0, nullptr, sizeof(c), &used, &c) == 0 && c == 0.75f);
        c = NAN;
        assert(GetPropertyDataImpl(gDriverRef, kObjectID_Volume_Input_Master, 0, &q, 0, nullptr, sizeof(c), &used, &c) ==
               kAudioHardwareIllegalOperationError);
    }
    // Mute: effective IO gain 0, stored, announced; unmute restores the volume's gain.
    assert(setVol(kAudioLevelControlPropertyDecibelValue, 24.f) == 0);
    const int c1 = gChangedCalls;
    assert(setMute(1) == 0 && muteValue() == 1 && gHalGain.load() == 0.0 && gChangedCalls == c1 + 1);
    assert(CFDictionaryGetValue(gStore, CFSTR(kStorageKey_InputMute)) == kCFBooleanTrue);
    assert(setMute(7) == 0 && gChangedCalls == c1 + 1);                    // any non-zero = muted, unchanged
    assert(setMute(0) == 0 && muteValue() == 0 && gHalGain.load() == EnhancedAudio::dbToGain(24.f));
    // ReadInput while muted writes silence and returns without touching the ring or the kernel.
    {
        SInt32 buf[64]; memset(buf, 0x5a, sizeof(buf));
        AudioServerPlugInIOCycleInfo cyc = {}; cyc.mInputTime.mSampleTime = 0;
        assert(setMute(1) == 0);
        assert(DoIOOperation(gDriverRef, kObjectID_Device, kObjectID_Stream_Input, 0, kAudioServerPlugInIOOperationReadInput,
                             32, &cyc, buf, nullptr) == 0);
        for (SInt32 s : buf) assert(s == 0);
    }
    // coreaudiod restart: the stored +24 dB and mute come back.
    coreaudiodRestart();
    assert(volDb() == 24.f && muteValue() == 1 && gHalGain.load() == 0.0);
    assert(setMute(0) == 0);
    coreaudiodRestart();
    assert(volDb() == 24.f && muteValue() == 0 && gHalGain.load() == EnhancedAudio::dbToGain(24.f));
    // Bad stored values: not a number or NaN -> default; out of range -> clamped; mute as a number.
    CFDictionarySetValue(gStore, CFSTR(kStorageKey_InputVolumeDB), CFSTR("loud"));
    coreaudiodRestart(); assert(volDb() == 12.f);
    Float32 bad = NAN;
    CFNumberRef n = CFNumberCreate(nullptr, kCFNumberFloat32Type, &bad);
    CFDictionarySetValue(gStore, CFSTR(kStorageKey_InputVolumeDB), n); CFRelease(n);
    coreaudiodRestart(); assert(volDb() == 12.f && gHalGain.load() == EnhancedAudio::dbToGain(12.f));
    bad = 99.f; n = CFNumberCreate(nullptr, kCFNumberFloat32Type, &bad);
    CFDictionarySetValue(gStore, CFSTR(kStorageKey_InputVolumeDB), n); CFRelease(n);
    SInt32 one = 1; CFNumberRef m = CFNumberCreate(nullptr, kCFNumberSInt32Type, &one);
    CFDictionarySetValue(gStore, CFSTR(kStorageKey_InputMute), m); CFRelease(m);
    coreaudiodRestart(); assert(volDb() == 36.f && muteValue() == 1);
    CFDictionarySetValue(gStore, CFSTR(kStorageKey_InputMute), CFSTR("yes"));
    coreaudiodRestart(); assert(muteValue() == 0);
    gHost = nullptr;
    CFRelease(gStore); gStore = nullptr;
}

// --- Task 9.3: interface-version guard -------------------------------------------------
// applyDecision / applyPublication with a service ID: a terminal refusal withdraws the device,
// is recorded once in gGuard, and the next probe of that service is a Skip (no open). A new
// service ID is evaluated afresh. Logging itself goes to os_log and is not captured here; the
// once-per-service and 60 s rules are tests/host_version_guard.cpp.
static void checkTask93() {
    using EnhancedAudio::Publish;
    using EnhancedAudio::Refusal;
    assert(published() && deviceCount() == 1);
    uint64_t info[kTGLDmicInfoCount];
    reply(kTGLDmicProfileMsi, kTGLDmicCapCaptureReady | kTGLDmicCapFirmwareOk, 2, kTGLDmicStateService, info);
    info[kTGLDmicInfoVersion] = kTGLDmicInterfaceVersion + 1;        // a newer kext
    const uint64_t oldSvc = 0x930001, newSvc = 0x930002, bareSvc = 0x930003;
    assert(applyPublication(Publish::Yes, info, kTGLDmicInfoCount, oldSvc) == Publish::InfoInvalid);
    assert(!published() && deviceCount() == 0 && gGuard.refused(oldSvc) == Refusal::VersionMismatch);
    assert(applyPublication(Publish::Yes, info, kTGLDmicInfoCount, oldSvc) == Publish::InfoInvalid && deviceCount() == 0);
    assert(!gGuard.refuse(oldSvc, Refusal::VersionMismatch));          // already logged: no second line
    assert(EnhancedAudio::planProbe(gGuard, oldSvc, true, kTGLDmicInterfaceVersion).step == EnhancedAudio::ProbeStep::Skip);
    // Missing registry property (probeService's Refuse step): no device, recorded once.
    assert(applyDecision({Publish::NoInterfaceVersion, EnhancedAudio::InfoStatus::Ok}, nullptr, 0, bareSvc) ==
           Publish::NoInterfaceVersion && deviceCount() == 0 && gGuard.refused(bareSvc) == Refusal::NoInterfaceVersion);
    // Task 10.4: this HAL is interface v3; a v2 kext (the task 9.4 pair) is refused by registry and by getInfo.
    static_assert(kTGLDmicInterfaceVersion == 3, "HAL compiled for interface version 3");
    const uint64_t v2Svc = 0x930004;
    assert(!EnhancedAudio::checkRegistry(true, 2).open);
    info[kTGLDmicInfoVersion] = 2;
    assert(EnhancedAudio::checkInfo(info, kTGLDmicInfoCount) == EnhancedAudio::InfoStatus::VersionMismatch);
    assert(applyPublication(Publish::Yes, info, kTGLDmicInfoCount, v2Svc) == Publish::InfoInvalid &&
           deviceCount() == 0 && gGuard.refused(v2Svc) == Refusal::VersionMismatch);
    // A new service with the matching version: evaluated and published again with the same UID.
    assert(EnhancedAudio::planProbe(gGuard, newSvc, true, kTGLDmicInterfaceVersion).step == EnhancedAudio::ProbeStep::Open);
    info[kTGLDmicInfoVersion] = kTGLDmicInterfaceVersion;
    assert(applyPublication(Publish::Yes, info, kTGLDmicInfoCount, newSvc) == Publish::Yes && deviceCount() == 1);
    assert(CFEqual(uidOfDevice(), CFSTR("TGLDmic_InternalMic_P3_UID")) && gGuard.refused(newSvc) == Refusal::None);
}

int main() {
    using EnhancedAudio::Publish;
    uint64_t info[kTGLDmicInfoCount];
    // --- no device until a capture-ready driver is seen ----------------------------
    assert(!published() && deviceCount() == 0);
    AudioObjectPropertyAddress a={kAudioObjectPropertyControlList,kAudioObjectPropertyScopeGlobal,0};
    UInt32 size=0,used=0;
    assert(GetPropertyDataSizeImpl(gDriverRef,kObjectID_Device,0,&a,0,nullptr,&size)==kAudioHardwareBadObjectError);
    assert(!HasPropertyImpl(gDriverRef,kObjectID_Stream_Input,0,&a));
    assert(StartIO(gDriverRef,kObjectID_Device,0)==kAudioHardwareBadObjectError);
    assert(applyPublication(Publish::NoService, nullptr, 0) == Publish::NoService && deviceCount() == 0);
    // A profile without an IPC3 script reports pending: no device.
    reply(kTGLDmicProfileMsi, kTGLDmicCapPendingIpc3, 2, kTGLDmicStateService | kTGLDmicStatePending, info);
    assert(applyPublication(Publish::Yes, info, kTGLDmicInfoCount) == Publish::PendingIpc3 && deviceCount() == 0);
    // The shipped MSI service before its firmware check: not capture-ready, no device.
    static_assert(MsiDmic::ipc3ScriptAvailable, "shipped MSI profile carries the IPC3 script (task 8.5)");
    using InterfaceInfo::Family;
    const InterfaceInfo::Inputs msiUnchecked {Family::AlderLake, true, MsiDmic::ipc3ScriptAvailable, false, false, InterfaceInfo::kFwUnchecked};
    const InterfaceInfo::Inputs msiShipped   {Family::AlderLake, true, MsiDmic::ipc3ScriptAvailable, false, false, InterfaceInfo::kFwVerified};
    reply(kTGLDmicProfileMsi, InterfaceInfo::capabilityBits(msiUnchecked), 2, kTGLDmicStateService, info);
    assert(applyPublication(Publish::Yes, info, kTGLDmicInfoCount) == Publish::NotCaptureReady && deviceCount() == 0);
    reply(kTGLDmicProfileMsi, kTGLDmicCapCaptureReady | kTGLDmicCapFirmwareFail, 2, kTGLDmicStateService, info);
    assert(applyPublication(Publish::Yes, info, kTGLDmicInfoCount) == Publish::FirmwareFailed && deviceCount() == 0);
    reply(kTGLDmicProfileMsi, 0, 2, kTGLDmicStateService, info);
    assert(applyPublication(Publish::Yes, info, kTGLDmicInfoCount) == Publish::NotCaptureReady && deviceCount() == 0);
    // --- CF UID strings match the pure derivation for every profile ----------------
    for (uint64_t p : {uint64_t(kTGLDmicProfileLegacy), uint64_t(kTGLDmicProfileAcer), uint64_t(kTGLDmicProfileMsi)}) {
        CFStringRef want = CFStringCreateWithCString(nullptr, EnhancedAudio::deviceUID(p), kCFStringEncodingUTF8);
        CFStringRef wantModel = CFStringCreateWithCString(nullptr, EnhancedAudio::deviceModelUID(p), kCFStringEncodingUTF8);
        assert(CFEqual(cfDeviceUID(p), want) && CFEqual(cfDeviceModelUID(p), wantModel));
        CFRelease(want); CFRelease(wantModel);
    }
    // --- Acer: published with the upstream UID, then withdrawn ---------------------
    reply(kTGLDmicProfileAcer, kTGLDmicCapCaptureReady, 2, kTGLDmicStateService, info);
    assert(applyPublication(Publish::Yes, info, kTGLDmicInfoCount) == Publish::Yes && deviceCount() == 1);
    assert(CFEqual(uidOfDevice(), CFSTR("TGLDmic_InternalMic_UID")));
    assert(applyPublication(Publish::OpenFailed, nullptr, 0) == Publish::OpenFailed && deviceCount() == 0);
    // --- MSI capture-ready (shipped kext: script built in, firmware matched): one input device ---
    assert(InterfaceInfo::capabilityBits(msiShipped) == (kTGLDmicCapCaptureReady | kTGLDmicCapFirmwareOk));
    reply(kTGLDmicProfileMsi, InterfaceInfo::capabilityBits(msiShipped), 2, kTGLDmicStateService, info);
    assert(applyPublication(Publish::Yes, info, kTGLDmicInfoCount) == Publish::Yes && deviceCount() == 1);
    assert(CFEqual(uidOfDevice(), CFSTR("TGLDmic_InternalMic_P3_UID")));
    // Same reply again (a later service match, a coreaudiod restart): same device, same UID.
    assert(applyPublication(Publish::Yes, info, kTGLDmicInfoCount) == Publish::Yes && deviceCount() == 1);
    assert(CFEqual(uidOfDevice(), CFSTR("TGLDmic_InternalMic_P3_UID")));
    {
        AudioObjectPropertyAddress t = {kAudioPlugInPropertyTranslateUIDToDevice, kAudioObjectPropertyScopeGlobal, 0};
        CFStringRef q = CFSTR("TGLDmic_InternalMic_P3_UID"); AudioObjectID id = 0;
        assert(GetPropertyDataImpl(gDriverRef,kObjectID_PlugIn,0,&t,sizeof(q),&q,sizeof(id),&used,&id)==0 && id==kObjectID_Device);
        q = CFSTR("TGLDmic_InternalMic_UID");
        assert(GetPropertyDataImpl(gDriverRef,kObjectID_PlugIn,0,&t,sizeof(q),&q,sizeof(id),&used,&id)==0 && id==kAudioObjectUnknown);
    }
    // Standard built-in input device: transport built-in, default input only, input scope only.
    {
        AudioObjectPropertyAddress p = {kAudioDevicePropertyTransportType, kAudioObjectPropertyScopeGlobal, 0};
        UInt32 v = 0;
        assert(GetPropertyDataImpl(gDriverRef,kObjectID_Device,0,&p,0,nullptr,sizeof(v),&used,&v)==0 && v==kAudioDeviceTransportTypeBuiltIn);
        p.mSelector = kAudioObjectPropertyClass;
        assert(GetPropertyDataImpl(gDriverRef,kObjectID_Device,0,&p,0,nullptr,sizeof(v),&used,&v)==0 && v==kAudioDeviceClassID);
        p.mSelector = kAudioDevicePropertyDeviceCanBeDefaultDevice; p.mScope = kAudioObjectPropertyScopeInput;
        assert(GetPropertyDataImpl(gDriverRef,kObjectID_Device,0,&p,0,nullptr,sizeof(v),&used,&v)==0 && v==1);
        p.mScope = kAudioObjectPropertyScopeOutput;
        assert(GetPropertyDataImpl(gDriverRef,kObjectID_Device,0,&p,0,nullptr,sizeof(v),&used,&v)==0 && v==0);
        p.mSelector = kAudioDevicePropertyStreams;
        assert(GetPropertyDataSizeImpl(gDriverRef,kObjectID_Device,0,&p,0,nullptr,&size)==0 && size==0);
        p.mScope = kAudioObjectPropertyScopeInput;
        assert(GetPropertyDataSizeImpl(gDriverRef,kObjectID_Device,0,&p,0,nullptr,&size)==0 && size==sizeof(AudioObjectID));
        p = {kAudioStreamPropertyDirection, kAudioObjectPropertyScopeGlobal, 0};
        assert(GetPropertyDataImpl(gDriverRef,kObjectID_Stream_Input,0,&p,0,nullptr,sizeof(v),&used,&v)==0 && v==1);
        p.mSelector = kAudioStreamPropertyTerminalType;
        assert(GetPropertyDataImpl(gDriverRef,kObjectID_Stream_Input,0,&p,0,nullptr,sizeof(v),&used,&v)==0 && v==kAudioStreamTerminalTypeMicrophone);
        CFStringRef name = nullptr;
        p.mSelector = kAudioObjectPropertyName;
        assert(GetPropertyDataImpl(gDriverRef,kObjectID_Device,0,&p,0,nullptr,sizeof(name),&used,&name)==0 &&
               CFEqual(name, CFSTR("Internal Microphone (TGLDmic)")));
    }
    // Formats: physical = S32_LE 2ch 48 kHz 8-byte frames (the ring's), virtual = Float32 2ch 48 kHz.
    {
        AudioObjectPropertyAddress p = {kAudioStreamPropertyPhysicalFormat, kAudioObjectPropertyScopeGlobal, 0};
        AudioStreamBasicDescription phys = {}, virt = {};
        assert(GetPropertyDataImpl(gDriverRef,kObjectID_Stream_Input,0,&p,0,nullptr,sizeof(phys),&used,&phys)==0);
        assert(phys.mSampleRate == 48000.0 && phys.mFormatID == kAudioFormatLinearPCM && phys.mChannelsPerFrame == 2 &&
               phys.mBitsPerChannel == 32 && phys.mBytesPerFrame == 8 && phys.mBytesPerPacket == 8 && phys.mFramesPerPacket == 1 &&
               phys.mFormatFlags == (kAudioFormatFlagIsSignedInteger | kAudioFormatFlagIsPacked));
        p.mSelector = kAudioStreamPropertyVirtualFormat;
        assert(GetPropertyDataImpl(gDriverRef,kObjectID_Stream_Input,0,&p,0,nullptr,sizeof(virt),&used,&virt)==0);
        assert(virt.mSampleRate == 48000.0 && virt.mChannelsPerFrame == 2 && virt.mBitsPerChannel == 32 &&
               virt.mBytesPerFrame == 8 && (virt.mFormatFlags & kAudioFormatFlagIsFloat));
        AudioStreamRangedDescription r = {};
        p.mSelector = kAudioStreamPropertyAvailablePhysicalFormats;
        assert(GetPropertyDataImpl(gDriverRef,kObjectID_Stream_Input,0,&p,0,nullptr,sizeof(r),&used,&r)==0 &&
               r.mFormat.mFormatFlags == phys.mFormatFlags && r.mSampleRateRange.mMinimum == 48000.0);
        p.mSelector = kAudioStreamPropertyAvailableVirtualFormats;
        assert(GetPropertyDataImpl(gDriverRef,kObjectID_Stream_Input,0,&p,0,nullptr,sizeof(r),&used,&r)==0 &&
               r.mFormat.mFormatFlags == virt.mFormatFlags);
        p.mSelector = kAudioStreamPropertyPhysicalFormat;
        assert(SetPropertyData(gDriverRef,kObjectID_Stream_Input,0,&p,0,nullptr,sizeof(phys),&phys)==0);
        assert(SetPropertyData(gDriverRef,kObjectID_Stream_Input,0,&p,0,nullptr,sizeof(virt),&virt)==kAudioDeviceUnsupportedFormatError);
        p.mSelector = kAudioStreamPropertyVirtualFormat;
        assert(SetPropertyData(gDriverRef,kObjectID_Stream_Input,0,&p,0,nullptr,sizeof(virt),&virt)==0);
        assert(SetPropertyData(gDriverRef,kObjectID_Stream_Input,0,&p,0,nullptr,sizeof(phys),&phys)==kAudioDeviceUnsupportedFormatError);
        Float64 rate = 0;
        p = {kAudioDevicePropertyNominalSampleRate, kAudioObjectPropertyScopeGlobal, 0};
        assert(GetPropertyDataImpl(gDriverRef,kObjectID_Device,0,&p,0,nullptr,sizeof(rate),&used,&rate)==0 && rate==48000.0);
    }
    // --- upstream control-list / data-source contract (unchanged) ------------------
    AudioObjectID ids[3]={};
    assert(GetPropertyDataSizeImpl(gDriverRef,kObjectID_Device,0,&a,0,nullptr,&size)==0 && size==sizeof(ids));
    assert(GetPropertyDataImpl(gDriverRef,kObjectID_Device,0,&a,0,nullptr,sizeof(ids),&used,ids)==0 && used==sizeof(ids));
    assert(ids[2]==kObjectID_DataSource_Input_Master);
    a.mScope=kAudioObjectPropertyScopeOutput;
    assert(GetPropertyDataSizeImpl(gDriverRef,kObjectID_Device,0,&a,0,nullptr,&size)==0 && size==0);
    a.mScope=kAudioObjectPropertyScopeGlobal;
    UInt32 val=0;
    a.mSelector=kAudioObjectPropertyClass;
    assert(GetPropertyDataImpl(gDriverRef,ids[2],0,&a,0,nullptr,sizeof(val),&used,&val)==0 && val==kAudioDataSourceControlClassID);
    a.mSelector=kAudioControlPropertyScope;
    assert(GetPropertyDataImpl(gDriverRef,ids[2],0,&a,0,nullptr,sizeof(val),&used,&val)==0 && val==kAudioObjectPropertyScopeInput);
    a.mSelector=kAudioSelectorControlPropertyCurrentItem;
    assert(GetPropertyDataImpl(gDriverRef,ids[2],0,&a,0,nullptr,sizeof(val),&used,&val)==0 && val==0x696d6963u);
    assert(SetPropertyData(gDriverRef,ids[2],0,&a,0,nullptr,sizeof(val),&val)==0);
    UInt32 bad=0;
    assert(SetPropertyData(gDriverRef,ids[2],0,&a,0,nullptr,sizeof(bad),&bad)!=0);
    a.mSelector=kAudioSelectorControlPropertyAvailableItems;
    assert(GetPropertyDataImpl(gDriverRef,ids[2],0,&a,0,nullptr,sizeof(val),&used,&val)==0 && val==kInternalMicSource);
    a.mSelector=kAudioSelectorControlPropertyItemName;
    CFStringRef name=nullptr;
    assert(GetPropertyDataSizeImpl(gDriverRef,ids[2],0,&a,sizeof(val),&val,&size)==0 && size==sizeof(name));
    assert(GetPropertyDataImpl(gDriverRef,ids[2],0,&a,sizeof(val),&val,sizeof(name),&used,&name)==0 && CFEqual(name,CFSTR("Internal Microphone")));
    assert(GetPropertyDataImpl(gDriverRef,ids[2],0,&a,sizeof(bad),&bad,sizeof(name),&used,&name)!=0);
    a.mSelector=kAudioObjectPropertyModelName;
    assert(GetPropertyDataImpl(gDriverRef,kObjectID_Device,0,&a,0,nullptr,sizeof(name),&used,&name)==0 && name!=nullptr);
    checkTask92();
    checkTask93();
    std::printf("hal_source_contract: OK\n");
    return 0;
}
