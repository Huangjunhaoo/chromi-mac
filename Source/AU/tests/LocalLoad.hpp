#pragma once
#import <Foundation/Foundation.h>
#include <AudioToolbox/AudioToolbox.h>
#include <cstdlib>
#include <cstdio>
#include <cstring>

static bool useInstalledAU() {
    const char* option=std::getenv("CHROMI_INSTALLED");
    return option && std::strcmp(option,"1")==0;
}
// By default load only the supplied bundle. The opt-in system lookup below
// never registers a local component and never falls back to a local copy.
static AudioComponent loadLocal(NSString* path) {
    auto fail=[](const char* message) {
        std::fprintf(stderr,"AU lookup failed: %s\n",message);
        std::exit(1);
    };
    // Never let the test harness write the user's real shared presets.
    auto env=NSProcessInfo.processInfo.environment;
    NSString* home=NSHomeDirectory().stringByResolvingSymlinksInPath;
    NSString* parent=home.stringByDeletingLastPathComponent;
    NSString* root=parent.stringByDeletingLastPathComponent;
    if(![home isEqual:[env[@"HOME"] stringByResolvingSymlinksInPath]] ||
       ![home isEqual:[env[@"CFFIXED_USER_HOME"] stringByResolvingSymlinksInPath]] ||
       ![home.lastPathComponent isEqual:@"home"] ||
       !([root isEqual:@"/tmp"]||[root isEqual:@"/private/tmp"]) ||
       ![parent.lastPathComponent hasPrefix:@"chromi-au-"])
        fail("use an isolated temporary test home");
    NSString* expectedName=@"Chicken Chukka: Chromi";
    constexpr UInt32 expectedVersion=67329;
    const AudioComponentDescription query{kAudioUnitType_MusicEffect,
                                           'ChS2','ShSt',0,0};
    if(useInstalledAU()){
        const AudioComponentDescription any{0,'ChS2','ShSt',0,0};
        auto found=AudioComponentFindNext(nullptr,&query);
        if(!found || AudioComponentFindNext(nullptr,&any)!=found || AudioComponentFindNext(found,&any))
            fail("expected exactly one installed Chromi MIDI-controlled effect (aumf ChS2 ShSt)");
        CFStringRef name=nullptr;
        UInt32 version=0;
        if(!found || AudioComponentFindNext(found,&query) ||
           AudioComponentGetVersion(found,&version)!=noErr || version!=expectedVersion ||
           AudioComponentCopyName(found,&name)!=noErr || !name)
            fail("missing, duplicate or unexpected installed component");
        NSString* title=CFBridgingRelease(name);
        if(![title isEqualToString:expectedName])
            fail("unexpected installed name");
        return found;
    }
    NSURL* url=[NSURL fileURLWithPath:path.stringByStandardizingPath isDirectory:YES];
    CFBundleRef bundle=CFBundleCreate(kCFAllocatorDefault,(__bridge CFURLRef)url);
    if (!bundle || !CFBundleLoadExecutable(bundle)) fail("cannot load bundle at supplied path");
    NSDictionary* info=(__bridge NSDictionary*)CFBundleGetInfoDictionary(bundle);
    NSString* factory=@"ChromiFactory";
    NSString* type=@"aumf";
    if(![info[@"CFBundleIdentifier"] isEqual:@"local.shelter.chromi.au"] ||
       ![info[@"CFBundleShortVersionString"] isEqual:@"1.7.1"] ||
       ![info[@"CFBundleVersion"] isEqual:@"1.7.1"])fail("unexpected bundle ID or version");
    if([info[@"AudioComponents"] count]!=1)fail("expected one AU in Info.plist");
    NSDictionary* row=nil;
    for (NSDictionary* component in info[@"AudioComponents"]) {
        if ([component[@"type"] isEqual:type] && [component[@"subtype"] isEqual:@"ChS2"]
            && [component[@"manufacturer"] isEqual:@"ShSt"]) {
            if(row) fail("duplicate identity");
            row=component;
        }
    }
    if (!row || ![row[@"factoryFunction"] isEqual:factory] || ![row[@"name"] isEqual:expectedName] ||
        [row[@"version"] unsignedIntValue]!=expectedVersion) fail("unexpected identity or factory in Info.plist");
    auto function=reinterpret_cast<AudioComponentFactoryFunction>(
        CFBundleGetFunctionPointerForName(bundle,(__bridge CFStringRef)factory));
    if (!function) fail("missing factory symbol");
    const AudioComponentDescription wanted{kAudioUnitType_MusicEffect,
                                           'ChS2','ShSt',0,0};
    AudioComponent component=AudioComponentRegister(&wanted,(__bridge CFStringRef)row[@"name"],
                                                    [row[@"version"] unsignedIntValue],function);
    AudioComponentDescription actual{};
    const OSStatus status=component?AudioComponentGetDescription(component,&actual):OSStatus(-1);
    if (!component || status!=noErr ||
        actual.componentType!=wanted.componentType ||
        actual.componentSubType!=wanted.componentSubType ||
        actual.componentManufacturer!=wanted.componentManufacturer) {
        std::fprintf(stderr,"register=%p description=%d type=%x sub=%x manufacturer=%x\n",
                     component,int(status),actual.componentType,actual.componentSubType,actual.componentManufacturer);
        fail("unexpected local component");
    }
    // The registration retains a C function pointer into the bundle. Keep
    // the image loaded until the end of this dedicated, short-lived process.
    return component;
}
