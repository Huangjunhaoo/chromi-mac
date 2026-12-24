#include <AudioToolbox/AudioToolbox.h>
#include <cstdio>
#include <cstring>

int main(int argc,char** argv){
    if(argc!=2)return 2;
    const bool before=!std::strcmp(argv[1],"before");
    if(!before && std::strcmp(argv[1],"after"))return 2;
    const auto expectedType=kAudioUnitType_MusicEffect;
    const UInt32 expectedVersion=before?67328u:67329u;
    const char* expectedName="Chicken Chukka: Chromi";
    // Query all types so an extra registration cannot pass.
    const AudioComponentDescription any{0,'ChS2','ShSt',0,0};
    int total=0,fx=0,mf=0;
    bool valid=true;
    for(AudioComponent c=nullptr;(c=AudioComponentFindNext(c,&any));){
        AudioComponentDescription desc{};
        CFStringRef name=nullptr;
        UInt32 version=0;
        if(AudioComponentGetDescription(c,&desc)!=noErr ||
           AudioComponentGetVersion(c,&version)!=noErr ||
           AudioComponentCopyName(c,&name)!=noErr || !name)return 3;
        char text[256]{};
        const bool decoded=CFStringGetCString(name,text,sizeof text,kCFStringEncodingUTF8);
        CFRelease(name);
        if(!decoded)return 3;
        ++total;
        if(desc.componentType==kAudioUnitType_Effect)++fx;
        if(desc.componentType==kAudioUnitType_MusicEffect)++mf;
        const UInt32 t=desc.componentType;
        std::printf("%c%c%c%c ChS2 ShSt %s %u\n",int(t>>24),int(t>>16&255),
                    int(t>>8&255),int(t&255),text,version);
        if(t!=expectedType || desc.componentSubType!='ChS2' || desc.componentManufacturer!='ShSt' ||
           std::strcmp(text,expectedName) || version!=expectedVersion)valid=false;
    }
    std::printf("aufx count=%d\naumf count=%d\n",fx,mf);
    return valid && total==1 ? 0:1;
}
