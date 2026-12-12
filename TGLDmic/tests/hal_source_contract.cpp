// Test actual HAL callbacks without hardware. Does not test coreaudiod synthesis or Siri.
// Task 9.1: the device exists only after applyPublication accepts a capture-ready reply; its
// UID, transport, scope and stream formats come from that reply. Build (CoreAudio SDK):
//   c++ -std=c++17 -Wall -Wextra -Werror -Wno-unused-parameter -Ikext/TGLDmic tests/hal_source_contract.cpp
//       -framework CoreAudio -framework CoreFoundation -framework IOKit -o /tmp/hal_source_contract
#include "../hal/TGLDmicDriver.cpp"
#include <cassert>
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
    reply(kTGLDmicProfileMsi, kTGLDmicCapPendingIpc3, 2, kTGLDmicStateService | kTGLDmicStatePending, info);
    assert(applyPublication(Publish::Yes, info, kTGLDmicInfoCount) == Publish::PendingIpc3 && deviceCount() == 0);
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
    // --- MSI capture-ready (after task 13.3): one input device ---------------------
    reply(kTGLDmicProfileMsi, kTGLDmicCapCaptureReady | kTGLDmicCapFirmwareOk, 2, kTGLDmicStateService, info);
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
    std::printf("hal_source_contract: OK\n");
    return 0;
}
