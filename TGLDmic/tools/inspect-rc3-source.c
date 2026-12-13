#include <CoreAudio/CoreAudio.h>
#include <CoreFoundation/CoreFoundation.h>
#include <stdio.h>
#include <stdlib.h>
static OSStatus get(AudioObjectID id, AudioObjectPropertySelector sel, AudioObjectPropertyScope scope, UInt32 *size, void *out) {
    AudioObjectPropertyAddress a={sel,scope,0};
    return AudioObjectGetPropertyData(id,&a,0,NULL,size,out);
}
static void showString(AudioObjectID id,AudioObjectPropertySelector s,const char *label) {
    CFStringRef v=NULL; UInt32 n=sizeof(v); char buf[512]={0};
    OSStatus e=get(id,s,kAudioObjectPropertyScopeGlobal,&n,&v);
    if(!e && v) { CFStringGetCString(v,buf,sizeof(buf),kCFStringEncodingUTF8); printf("%s: %s\n",label,buf); CFRelease(v); }
    else printf("%s: unavailable (%d)\n",label,(int)e);
}
int main(void) {
    AudioObjectID def=0; UInt32 n=sizeof(def);
    get(kAudioObjectSystemObject,kAudioHardwarePropertyDefaultInputDevice,kAudioObjectPropertyScopeGlobal,&n,&def);
    AudioObjectPropertyAddress a={kAudioHardwarePropertyDevices,kAudioObjectPropertyScopeGlobal,0};
    n=0; if(AudioObjectGetPropertyDataSize(kAudioObjectSystemObject,&a,0,NULL,&n)) return 1;
    AudioObjectID *ids=malloc(n); if(!ids) return 1;
    if(AudioObjectGetPropertyData(kAudioObjectSystemObject,&a,0,NULL,&n,ids)) { free(ids); return 1; }
    int found=0;
    for(UInt32 i=0;i<n/sizeof(*ids);++i) {
        CFStringRef uid=NULL; UInt32 sz=sizeof(uid);
        if(get(ids[i],kAudioDevicePropertyDeviceUID,kAudioObjectPropertyScopeGlobal,&sz,&uid)||!uid) continue;
        int ours=CFEqual(uid,CFSTR("TGLDmic_InternalMic_UID")); CFRelease(uid);
        if(!ours) continue;
        found=1; printf("Device %u; default input: %s\n",ids[i],ids[i]==def?"YES":"NO");
        showString(ids[i],kAudioObjectPropertyName,"Name"); showString(ids[i],kAudioObjectPropertyModelName,"Model");
        UInt32 source=0; sz=sizeof(source);
        OSStatus e=get(ids[i],kAudioDevicePropertyDataSource,kAudioObjectPropertyScopeInput,&sz,&source);
        printf("Input DataSource: 0x%08x (%c%c%c%c), status %d\n",(unsigned)source,(int)(source>>24)&255,(int)(source>>16)&255,(int)(source>>8)&255,(int)source&255,(int)e);
        if (!e) {
            CFStringRef sourceName=NULL;
            AudioValueTranslation tr={&source,sizeof(source),&sourceName,sizeof(sourceName)};
            sz=sizeof(tr);
            OSStatus nameStatus=get(ids[i],kAudioDevicePropertyDataSourceNameForIDCFString,kAudioObjectPropertyScopeInput,&sz,&tr);
            char name[512]={0};
            if(!nameStatus && sourceName) { CFStringGetCString(sourceName,name,sizeof(name),kCFStringEncodingUTF8); CFRelease(sourceName); }
            printf("DataSource name: %s, status %d\n",name,(int)nameStatus);
        }
        UInt32 sources[16]={0}; sz=sizeof(sources);
        e=get(ids[i],kAudioDevicePropertyDataSources,kAudioObjectPropertyScopeInput,&sz,sources);
        printf("DataSources status %d, count %u\n",(int)e,e?0:(unsigned)(sz/sizeof(UInt32)));
        if(!e) for(UInt32 j=0;j<sz/sizeof(UInt32);++j) printf("  0x%08x\n",(unsigned)sources[j]);
        UInt32 transport=0; sz=sizeof(transport);
        e=get(ids[i],kAudioDevicePropertyTransportType,kAudioObjectPropertyScopeGlobal,&sz,&transport);
        printf("Transport: 0x%08x, status %d\n",(unsigned)transport,(int)e);
    }
    free(ids); if(!found) puts("TGLDmic CoreAudio device not found"); return found?0:2;
}
