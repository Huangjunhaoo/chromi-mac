// Standalone Audio Unit host test. All samples are analytical inputs used in
// memory. Run with an isolated test library. All 128 shared slots are written.
#include "LocalLoad.hpp"
#include "../Protocol.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <limits>
#include <set>
#include <vector>

namespace {
using namespace study;
using UInt=UInt32;
constexpr UInt maximum=2048;
constexpr auto global=kAudioUnitScope_Global;
constexpr auto input=kAudioUnitScope_Input;
constexpr auto output=kAudioUnitScope_Output;
const char* identity="boot";
const char* phase="registration";
int testRate=0, nin=0, nout=0;
struct Counts {
    unsigned formats=0,blocks=0,resets=0,parameters=0,bypasses=0,states=0;
    unsigned rejected=0, automation=0, midiPC=0, stored=0, modes=0, routes=0, follows=0, imports=0;
    unsigned legacyRestores=0, wrongIdentityRejected=0;
    unsigned guardedEdits=0, staleEditsRejected=0;
    uint64_t samples=0,drySamples=0,offsetSamples=0;
    float peakError=0.f, dryError=0.f;
} stats;

[[noreturn]] void stop(const char* reason,int line,OSStatus status=0){
    std::fprintf(stderr,"Host FAIL: %s %s %d Hz %d->%d line %d: %s (OSStatus %d)\n",
                 identity,phase,testRate,nin,nout,line,reason,int(status));
    std::exit(1);
}
#define CHECK(x) do {if(!(x))stop(#x,__LINE__);}while(false)
#define OK(x) do {OSStatus status_=(x);if(status_!=noErr)stop(#x,__LINE__,status_);}while(false)

struct Buffers {UInt number;AudioBuffer channel[2];};
static_assert(offsetof(Buffers,channel)==offsetof(AudioBufferList,mBuffers));
using Channel=std::array<float,maximum+2>;
struct Samples {
    Channel src[2], dst[2];
    unsigned channels=0;
    int64_t start=0;
    UInt count=0,pulled=0;
    static constexpr float fence=-711.625f;
    void fill(int64_t frame,UInt n,bool silence){
        start=frame;count=n;pulled=0;
        for(int c=0;c<2;c++){
            dst[c][0]=dst[c][n+1]=fence;
            src[c][0]=src[c][n+1]=fence;
            for(UInt i=0;i<n;i++) {
                const auto k=UInt(start+i);
                // Bipolar steps and sparse impulses, distinct on both sides.
                const float x=float(int(((k*(c?53u:23u))%257u))-128)/1024.f;
                src[c][i+1]=silence?0.f:((k%(c?311u:509u))==0?(c?-.359375f:.625f):x);
                dst[c][i+1]=std::numeric_limits<float>::quiet_NaN();
            }
        }
    }
    static OSStatus pull(void* object,AudioUnitRenderActionFlags*,const AudioTimeStamp* timestamp,
                         UInt bus,UInt n,AudioBufferList* data){
        auto& self=*static_cast<Samples*>(object);
        if(!timestamp || !data || bus || data->mNumberBuffers!=self.channels ||
           n>self.count-self.pulled)return kAudio_ParamError;
        for(unsigned i=0;i<self.channels;i++){
            AudioBuffer& b=data->mBuffers[i];
            if(b.mNumberChannels!=1 || (b.mData && b.mDataByteSize<sizeof(float)*n))
                return kAudio_ParamError;
            if(!b.mData)b.mData=self.dst[i].data()+1+self.pulled;
            b.mDataByteSize=sizeof(float)*n;
            std::memcpy(b.mData,self.src[i].data()+1+self.pulled,b.mDataByteSize);
        }
        self.pulled+=n;return noErr;
    }
    chroma::Frame in(UInt frame)const{
        return {src[0][frame+1],src[channels-1][frame+1]};
    }
};

struct Unit {
    AudioUnit au=nullptr;
    Samples samples{};
    double rate=0;
    UInt ins=0,outs=0;
    int64_t position=0;
    bool active=false;
    Unit(const Unit&)=delete;
    Unit& operator=(const Unit&)=delete;
    Unit(AudioComponent component,int sr=48000,int ic=2,int oc=2)
        :rate(sr),ins(ic),outs(oc){
        testRate=sr;nin=ic;nout=oc;
        OK(AudioComponentInstanceNew(component,&au));
        CHECK(au && AudioComponentInstanceGetComponent(au)==component);
        CHECK(AudioComponentInstanceCanDo(au,kMusicDeviceMIDIEventSelect));
        samples.channels=ins;
        set(kAudioUnitProperty_MaximumFramesPerSlice,maximum);
        configure();
    }
    ~Unit(){
        if(active)OK(AudioUnitUninitialize(au));
        OK(AudioComponentInstanceDispose(au));
    }
    template<class T> T get(UInt property,UInt scope=global,UInt element=0)const{
        UInt size=sizeof(T);
        T value{};
        OK(AudioUnitGetProperty(au,property,scope,element,&value,&size));
        CHECK(size==sizeof(T));
        return value;
    }
    template<class T> void set(UInt property,const T& value,UInt scope=global){
        OK(AudioUnitSetProperty(au,property,scope,0,&value,sizeof(value)));
    }
    void configure(){
        for(UInt scope:{UInt(input),UInt(output)}){
            AudioStreamBasicDescription f{};
            f.mSampleRate=rate;f.mFormatID=kAudioFormatLinearPCM;
            f.mFormatFlags=kAudioFormatFlagsNativeFloatPacked|kAudioFormatFlagIsNonInterleaved;
            f.mChannelsPerFrame=scope==input?ins:outs;
            f.mBytesPerPacket=f.mBytesPerFrame=sizeof(float);
            f.mFramesPerPacket=1;f.mBitsPerChannel=32;
            set(kAudioUnitProperty_StreamFormat,f,scope);
        }
        AURenderCallbackStruct hook{Samples::pull,&samples};
        set(kAudioUnitProperty_SetRenderCallback,hook,input);
    }
    void init(){
        OK(AudioUnitInitialize(au));active=true;
        for(UInt scope:{UInt(input),UInt(output)}){
            auto f=get<AudioStreamBasicDescription>(kAudioUnitProperty_StreamFormat,scope);
            CHECK(f.mChannelsPerFrame==(scope==input?ins:outs) && f.mSampleRate==rate);
        }
    }
    void reset(){OK(AudioUnitReset(au,global,0));++stats.resets;}
    void parameter(UInt id,float value){OK(AudioUnitSetParameter(au,id,global,0,value,0));}
    float parameter(UInt id)const{
        Float32 result=0;OK(AudioUnitGetParameter(au,id,global,0,&result));return result;
    }
    Snapshot read()const{return get<Snapshot>(kPanel);}
    void command(int key,int value,const char* label=""){
        Command c{};c.event={key,value};CHECK(std::strlen(label)<sizeof(c.name));
        std::strcpy(c.name,label);set(kCommand,c);
    }
    NSData* bank()const{return CFBridgingRelease(get<CFDataRef>(kBankData));}
    NSDictionary* state()const{
        id dict=CFBridgingRelease(get<CFPropertyListRef>(kAudioUnitProperty_ClassInfo));
        CHECK([dict isKindOfClass:NSDictionary.class]);
        return dict;
    }
    OSStatus load(NSDictionary* dict){
        CFPropertyListRef value=(__bridge CFPropertyListRef)dict;
        return AudioUnitSetProperty(au,kAudioUnitProperty_ClassInfo,global,0,&value,sizeof(value));
    }
    void render(UInt n,bool silence=false){
        CHECK(active && n && n<=maximum);
        samples.fill(position,n,silence);
        AudioTimeStamp ts{};ts.mFlags=kAudioTimeStampSampleTimeValid;ts.mSampleTime=position;
        AudioUnitRenderActionFlags flags=0;
        Buffers b{};b.number=outs;
        for(UInt i=0;i<outs;i++)b.channel[i]={1,UInt(sizeof(float)*n),samples.dst[i].data()+1};
        OK(AudioUnitRender(au,&flags,&ts,0,n,reinterpret_cast<AudioBufferList*>(&b)));
        CHECK(samples.pulled==n && b.number==outs);
        for(UInt c=0;c<outs;c++){
            CHECK(b.channel[c].mNumberChannels==1 && b.channel[c].mDataByteSize==sizeof(float)*n);
            CHECK(b.channel[c].mData==samples.dst[c].data()+1);
            CHECK(samples.dst[c][0]==Samples::fence && samples.dst[c][n+1]==Samples::fence);
            for(UInt i=1;i<=n;i++)CHECK(std::isfinite(samples.dst[c][i]));
        }
        position+=n;++stats.blocks;
    }
    void compare(UInt frame,chroma::Frame reference,bool bypass=false)const{
        for(UInt c=0;c<outs;c++){
            const auto y=samples.dst[c][frame+1];
            const float wanted=outs==1?.5f*(reference.l+reference.r):c?reference.r:reference.l;
            const float err=std::abs(wanted-y);
            if(bypass){++stats.drySamples;stats.dryError=std::max(stats.dryError,err);}
            else {++stats.samples;stats.peakError=std::max(stats.peakError,err);}
            if(!std::isfinite(err) || err>(bypass?0.f:1.e-6f)){
                std::fprintf(stderr,"frame=%lld channel=%u actual=%.9g expected=%.9g error=%.9g\n",
                             static_cast<long long>(samples.start+frame),c,y,wanted,err);
                stop("numerical mismatch",__LINE__);
            }
        }
    }
    void match(chroma::Session& ref,UInt count,bool silence=false){
        render(count,silence);
        for(UInt i=0;i<count;i++)compare(i,ref.tick(samples.in(i)));
    }
};

static void parameterList(Unit& u){
    UInt bytes=0;Boolean writable=true;
    OK(AudioUnitGetPropertyInfo(u.au,kAudioUnitProperty_ParameterList,global,0,&bytes,&writable));
    CHECK(!writable && bytes && bytes%sizeof(AudioUnitParameterID)==0);
    std::vector<AudioUnitParameterID> ids(bytes/sizeof(AudioUnitParameterID));
    OK(AudioUnitGetProperty(u.au,kAudioUnitProperty_ParameterList,global,0,ids.data(),&bytes));
    std::set<UInt> present;
    for(auto id:ids){
        CHECK(present.insert(id).second);
        auto info=u.get<AudioUnitParameterInfo>(kAudioUnitProperty_ParameterInfo,global,id);
        CHECK((info.flags&kAudioUnitParameterFlag_IsReadable) &&
              (info.flags&kAudioUnitParameterFlag_IsWritable));
        const auto value=u.parameter(id);
        CHECK(std::isfinite(value)&&value>=info.minValue&&value<=info.maxValue);
        CHECK(info.minValue<info.maxValue && info.defaultValue>=info.minValue &&
              info.defaultValue<=info.maxValue && (info.name[0] || info.cfNameString));
        if(info.flags&kAudioUnitParameterFlag_CFNameRelease)CFRelease(info.cfNameString);
        if(id==kProgram)CHECK(info.minValue==0 && info.maxValue==127);
        ++stats.parameters;
    }
    for(int n=16;n<20;++n)CHECK(present.count(n));
    for(int n=64;n<80;++n)CHECK(present.count(n));
    for(int n:{83,84,91,103,104,105,106,kOrder,kTempo,kMask,kTrails,kProgram,kFollow,kChannel})
        CHECK(present.count(n));
    CHECK(!present.count(live::Expression));
}

static void formats(AudioComponent component){
    for(int sr:{44100,48000,96000})for(auto layout:{11,12,22}){
        phase="format setup";
        Unit u(component,sr,layout/10,layout%10);
        u.init();
        auto snapshot=u.read();
        CHECK(snapshot.midi && snapshot.rate==sr && !snapshot.follow);
        CHECK(u.get<Float64>(kAudioUnitProperty_Latency)==0);
        const double tail=u.get<Float64>(kAudioUnitProperty_TailTime);
        CHECK(tail>=0 && !std::isnan(tail));
        if(layout==22 && sr==48000)parameterList(u);
        chroma::Session ref;
        CHECK(ref.prepare(float(sr),live::firstPatch()));
        phase="reference render";
        double energy=0, wetDifference=0;
        for(int k=0;k<5;k++)for(UInt n:{32u,64u,127u,128u,256u,512u,1024u,2048u}){
            u.match(ref,n);
            for(UInt i=0;i<n;i++){
                const float y=u.samples.dst[0][1+i];
                energy+=std::abs(y);
                wetDifference+=std::abs(y-u.samples.src[0][1+i]);
            }
        }
        CHECK(energy>0.1 && wetDifference>0.1);
        phase="parameter automation";
        for(int value:{0,31,127,64}){
            u.parameter(70,float(value));CHECK(ref.setCC(70,value));
            u.match(ref,1024);
            CHECK(u.parameter(70)==value && u.read().view.p.cc[70]==value);
            ++stats.automation;
        }
        phase="reset";
        u.reset();ref.clearBuffers();
        u.match(ref,511,true);u.match(ref,512);
        phase="host bypass";
        u.set(kAudioUnitProperty_BypassEffect,UInt(1));
        CHECK(u.get<UInt>(kAudioUnitProperty_BypassEffect)==1);
        for(UInt n:{32u,133u,2048u}){
            u.render(n);
            for(UInt i=0;i<n;i++)u.compare(i,u.samples.in(i),true);
        }
        u.set(kAudioUnitProperty_BypassEffect,UInt(0));
        CHECK(u.get<UInt>(kAudioUnitProperty_BypassEffect)==0);
        u.reset();ref.clearBuffers();u.match(ref,2048);
        ++stats.formats;++stats.bypasses;
    }
}

static void effectsAndRoutes(AudioComponent c){
    phase="all effect modes";
    Unit u(c);u.init();
    chroma::Session ref;CHECK(ref.prepare(48000,live::firstPatch()));
    for(int module=0;module<4;module++){
        for(int i=0;i<4;i++){
            u.parameter(103+i,i==module);CHECK(ref.setCC(103+i,i==module?127:0));
        }
        for(int mode=0;mode<5;mode++){
            u.parameter(16+module,mode);CHECK(ref.setCC(16+module,22*mode));
            for(int i=0;i<4;++i)u.match(ref,2048);
            auto panel=u.read();
            CHECK(panel.view.p.effect(module)==mode && panel.view.p.enabled(module));
            ++stats.modes;
        }
    }
    phase="all module permutations";
    for(int m=0;m<4;m++){
        u.parameter(16+m,m);CHECK(ref.setCC(16+m,m*22));
        u.parameter(103+m,1);CHECK(ref.setCC(103+m,127));
    }
    for(int i=0;i<24;i++){
        u.parameter(kOrder,i);CHECK(ref.setOrder(live::orderFor(i)));
        u.match(ref,512);u.match(ref,1024);
        CHECK(u.read().view.p.order==ref.patch().order);++stats.routes;
    }
}

static NSDictionary* serialized(NSDictionary* saved){
    NSError* error=nil;
    NSData* bytes=[NSPropertyListSerialization dataWithPropertyList:saved
                        format:NSPropertyListBinaryFormat_v1_0 options:0 error:&error];
    CHECK(bytes && !error);
    id result=[NSPropertyListSerialization propertyListWithData:bytes options:NSPropertyListImmutable
                                                       format:nullptr error:&error];
    CHECK(!error && [result isKindOfClass:NSDictionary.class]);
    CHECK([result[@"ChromiState"] isKindOfClass:NSData.class]);
    return result;
}
static void stateRoundtrip(AudioComponent c){
    phase="make project";
    Unit a(c);a.init();
    const char* names[]={u8"空谷",u8"秋日 👩🏽‍🎤",u8"PC127 临时"};
    const int programs[]={0,80,127};
    for(int n=0;n<3;n++){
        a.command(69,24+n*23);a.command(kOrder,n*7);
        a.command(live::Store,programs[n],names[n]);
        const auto s=a.read();
        CHECK(s.view.exists(programs[n]) && !std::strcmp(s.names[programs[n]],names[n]));
        ++stats.stored;
    }
    a.command(kRename,127,u8"雨夜 🎸");
    a.command(69,117);a.command(kOrder,23);a.command(kTempo,93);
    a.command(83,127);a.command(kMask,5);a.command(kChannel,5);
    a.command(kTrails,0);a.command(91,0);
    a.render(256);
    const auto original=a.read();
    CHECK(original.view.focus==127 && original.view.p.cc[69]==117 &&
          original.view.p.order==live::orderFor(23) && original.view.route==1 &&
          original.view.p.dualMask==5 && original.view.mapping==-1 && original.view.channel==5 &&
          !original.view.p.master() && !original.view.p.trails);
    auto state=serialized(a.state());
    NSData* bank=a.bank();
    CHECK(bank.length>16);
    const auto* start=static_cast<const uint8_t*>(bank.bytes);
    chroma::Session imported;
    chroma::Bank::Names labels;
    CHECK(imported.prepare(48000) && chroma::Bank::decodeNamed(imported,labels,{start,start+bank.length}));
    CHECK(labels[127]==u8"雨夜 🎸" && imported.recall(127) && imported.patch().cc[69]==70);
    phase="new instance";
    Unit b(c,96000);
    const auto fresh=b.read();
    CHECK(fresh.view.focus==-1 && fresh.view.channel==0 && fresh.view.p.cc==live::firstPatch().cc);
    for(int i:programs)
        CHECK(fresh.view.exists(i) && !std::strcmp(fresh.names[i],original.names[i]));
    CHECK([bank isEqualToData:b.bank()]);
    auto verifyA=[&](const char* name){
        const auto s=a.read();
        CHECK(!std::strcmp(s.names[127],name));
        CHECK(s.view.focus==original.view.focus && s.view.channel==original.view.channel);
        CHECK(s.view.p.cc==original.view.p.cc && s.view.p.order==original.view.p.order);
        CHECK(s.view.p.bpm==original.view.p.bpm && s.view.p.trails==original.view.p.trails);
        CHECK(s.view.p.dualMask==original.view.p.dualMask && s.view.p.dualBits==original.view.p.dualBits);
        CHECK(s.view.route==original.view.route && s.view.mapping==original.view.mapping);
        CHECK(a.parameter(69)==117 && a.parameter(kOrder)==23 && a.parameter(kProgram)==127);
    };
    auto verify=[&](const char* name,NSData* expectedBank){
        auto restored=b.read();
        CHECK(restored.view.focus==127 && restored.rate==96000 && restored.midi);
        CHECK(restored.view.p.cc[69]==117 && restored.view.p.order==live::orderFor(23));
        CHECK(restored.view.p.bpm==93 && restored.view.p.dualMask==5 && !restored.view.p.master());
        CHECK(!restored.view.p.trails && restored.view.channel==5 && restored.view.mapping==-1);
        CHECK(restored.view.route==1 && !std::strcmp(restored.names[127],name));
        CHECK(b.parameter(69)==117 && b.parameter(kOrder)==23 && b.parameter(kProgram)==127);
        CHECK([expectedBank isEqualToData:b.bank()]);
        verifyA(name);
    };
    phase="load before initialize";
    OK(b.load(state));b.init();b.render(257);verify(original.names[127],bank);++stats.states;
    phase="host program selection";
    for(int i=0;i<3;i++){
        b.parameter(kProgram,programs[i]);b.render(128);
        auto now=b.read();
        CHECK(now.view.focus==programs[i] && now.view.p.order==live::orderFor(7*i));
        CHECK(now.view.p.cc[69]==24+i*23 && b.parameter(69)==24+i*23);
        CHECK(b.parameter(kProgram)==programs[i]);++stats.automation;
        verifyA(original.names[127]);
    }
    phase="shared rename with independent live edits";
    constexpr const char* sharedName=u8"共享名称";
    b.command(kRename,127,sharedName);
    verifyA(sharedName);
    NSData* renamed=b.bank();
    CHECK(![bank isEqualToData:renamed] && [renamed isEqualToData:a.bank()]);
    phase="project bank fallback";
    // A project can supply an otherwise empty slot, but its stale sound and
    // name at 127 cannot shadow the global one, even in the importing instance.
    constexpr int localPC=64;
    CHECK(!imported.exists(localPC));
    CHECK(imported.setCC(69,13) && imported.store(127) && imported.store(localPC));
    labels[localPC]="Local";
    const auto fallback=chroma::Bank::encodeNamed(imported,labels);
    CHECK(!fallback.empty());
    NSData* local=[NSData dataWithBytes:fallback.data() length:fallback.size()];
    b.command(66,41);
    CFDataRef transferred=(__bridge CFDataRef)local;
    b.set(kBankData,transferred);
    const auto merged=b.read();
    CHECK(merged.view.p.cc[66]==41 && !std::strcmp(merged.names[80],names[1]));
    CHECK(merged.view.exists(localPC) && !std::strcmp(merged.names[localPC],"Local"));
    CHECK(!std::strcmp(merged.names[127],sharedName));
    CHECK(!a.read().view.exists(localPC) && [renamed isEqualToData:a.bank()]);
    NSData* visible=b.bank();
    const auto* data=static_cast<const uint8_t*>(visible.bytes);
    CHECK(visible.length>16 && chroma::Bank::decodeNamed(imported,labels,{data,data+visible.length}));
    CHECK(labels[localPC]=="Local" && imported.recall(localPC) && imported.patch().cc[69]==13);
    CHECK(labels[127]==sharedName && imported.recall(127) && imported.patch().cc[69]==70);
    b.command(live::Recall,localPC);CHECK(b.read().view.p.cc[69]==13);
    b.command(live::Recall,127);CHECK(b.read().view.p.cc[69]==70);
    ++stats.imports;
    phase="load stale project while initialized";
    OK(b.load(state));b.render(32);verify(sharedName,renamed);++stats.states;
    b.command(kRename,127,original.names[127]);
    verify(original.names[127],bank);
    phase="legacy aufx project with identical ChromiState format";
    CHECK([state[@"type"] unsignedIntValue]==kAudioUnitType_MusicEffect);
    CHECK([state[@"subtype"] unsignedIntValue]=='ChS2' && [state[@"manufacturer"] unsignedIntValue]=='ShSt');
    NSMutableDictionary* legacy=[state mutableCopy];
    legacy[@"type"]=@(kAudioUnitType_Effect);
    b.command(69,9);
    CHECK(b.read().view.p.cc[69]==9);
    for(NSString* key in @[@"manufacturer",@"subtype",@"type"]){
        NSMutableDictionary* foreign=[legacy mutableCopy];
        foreign[key]=@(static_cast<UInt32>('Othr'));
        CHECK(b.load(foreign)!=noErr && b.read().view.p.cc[69]==9);
        ++stats.wrongIdentityRejected;
    }
    OK(b.load(serialized(legacy)));b.render(32);verify(original.names[127],bank);
    auto resaved=serialized(b.state());
    CHECK([resaved[@"type"] unsignedIntValue]==kAudioUnitType_MusicEffect);
    CHECK([resaved[@"subtype"] unsignedIntValue]=='ChS2' && [resaved[@"manufacturer"] unsignedIntValue]=='ShSt');
    ++stats.legacyRestores;
    phase="bad archive recovery";
    NSData* packed=state[@"ChromiState"];
    CHECK(packed.length>24);
    NSMutableData* bad=[packed mutableCopy];
    auto* bytes=static_cast<uint8_t*>(bad.mutableBytes);
    bytes[bad.length-1]^=1;
    for(id damaged in @[bad, [packed subdataWithRange:NSMakeRange(0,12)], @"invalid"]){
        NSMutableDictionary* copy=[state mutableCopy];
        copy[@"ChromiState"]=damaged;
        CHECK(b.load(copy)!=noErr);b.render(64);verify(original.names[127],bank);++stats.rejected;
    }
}

static void guardedPresetEdits(AudioComponent c){
    phase="modal preset edit conflicts";
    Unit u(c);u.init();
    auto pending=[&](int cc,int target,const char* name){
        Command cmd{};cmd.event={cc,target};cmd.guard(u.read());
        CHECK(std::strlen(name)<sizeof cmd.name);
        std::strcpy(cmd.name,name);return cmd;
    };
    auto apply=[&](const Command& cmd,bool expected){
        auto rc=AudioUnitSetProperty(u.au,kCommand,global,0,&cmd,sizeof cmd);
        CHECK((rc==noErr)==expected);
        if(expected)++stats.guardedEdits;else ++stats.staleEditsRejected;
    };
    u.command(69,23);
    apply(pending(live::Store,0,"Original"),true);
    u.command(69,85);
    auto copy=pending(live::Store,127,"Copy");
    u.render(32,true); // Normal rendering must not invalidate a dialog.
    apply(copy,true);
    CHECK(u.read().view.focus==127 && !std::strcmp(u.read().names[0],"Original"));
    apply(pending(kRename,127,"Renamed"),true);
    CHECK(!std::strcmp(u.read().names[127],"Renamed"));

    // Empty selections change focus without a recall. The pending parameter
    // must be applied by command() even without an intervening host read.
    NSData* original=u.bank();
    auto toEmpty=pending(live::Store,12,"Conflict");
    CHECK(!u.read().view.exists(45));
    u.parameter(kProgram,45);
    apply(toEmpty,false);
    CHECK(u.read().view.focus==45 && [u.bank() isEqualToData:original]);
    u.command(live::Recall,0);CHECK(u.read().view.p.cc[69]==23);
    auto duringPC=pending(kRename,0,"Conflict");
    OK(MusicDeviceMIDIEvent(u.au,0xc0,127,0,0));u.render(32,true);
    CHECK(u.read().view.p.cc[69]==85);
    OK(MusicDeviceMIDIEvent(u.au,0xc0,0,0,0));u.render(32,true);
    apply(duringPC,false); // Same focus again, but a new revision.
    CHECK(u.read().view.focus==0 && [u.bank() isEqualToData:original]);

    auto staleCopy=pending(live::Store,127,"Conflict");
    u.command(kRename,127,"Other editor");
    NSData* renamed=u.bank();
    apply(staleCopy,false);
    CHECK([u.bank() isEqualToData:renamed] && !std::strcmp(u.read().names[127],"Other editor"));
    phase="same-name overwrite from another instance";
    Unit other(c);other.init();
    auto staleName=pending(kRename,0,"Conflict");
    other.command(69,51);
    other.command(live::Store,0,"Original");
    apply(staleName,false);
    NSData* updated=other.bank();
    CHECK(![renamed isEqualToData:updated] && [u.bank() isEqualToData:updated]);
    CHECK(!std::strcmp(u.read().names[0],"Original") && u.read().view.p.cc[69]==23);
    u.command(live::Recall,0);CHECK(u.read().view.p.cc[69]==51);

    phase="bank replacement invalidates pending dialogs";
    auto staleBank=pending(live::Store,127,"Conflict");
    CFDataRef replacement=(__bridge CFDataRef)original;
    u.set(kBankData,replacement);
    apply(staleBank,false);
    CHECK([u.bank() isEqualToData:updated] && u.read().view.p.cc[69]==51);
    // Epoch alone must guard a replacement with otherwise matching counters.
    auto wrongEpoch=pending(live::Store,127,"Conflict");
    wrongEpoch.expectedEpoch=staleBank.expectedEpoch;
    apply(wrongEpoch,false);
    CHECK([u.bank() isEqualToData:updated]);
}

static void hostTempo(AudioComponent c){
    phase="host beat callback";
    double bpm=113;
    Unit u(c);u.init();
    HostCallbackInfo callbacks{};
    callbacks.hostUserData=&bpm;
    callbacks.beatAndTempoProc=[](void* context,double* beat,double* tempo)->OSStatus{
        if(beat)*beat=0;
        if(tempo)*tempo=*static_cast<double*>(context);
        return noErr;
    };
    u.set(kAudioUnitProperty_HostCallbacks,callbacks);
    u.parameter(kTempo,79);u.render(128);CHECK(u.read().view.p.bpm==79);
    u.parameter(kFollow,1);
    for(double next:{113.,181.5}){
        bpm=next;u.render(128);CHECK(u.read().follow&&u.read().view.p.bpm==bpm);
        ++stats.follows;
    }
    u.parameter(kFollow,0);u.parameter(kTempo,88);u.render(128);
    CHECK(!u.read().follow && u.read().view.p.bpm==88);
}
static void midiEvents(AudioComponent c){
    phase="MIDI offsets";
    Unit u(c);u.init();
    chroma::Session ref;
    CHECK(ref.prepare(48000,live::firstPatch()));
    const int programs[]={0,80,127};
    const int mix[]={0,80,127};
    // Keep FX level below unity. Cascade's initial delayed samples may be
    // silent, so this independently makes a misplaced Mix transition audible
    // to the numerical comparison even before a first delayed sample arrives.
    u.command(78,0);CHECK(ref.setCC(78,0));
    for(int i=0;i<3;i++){
        u.command(70,mix[i]);u.command(live::Store,programs[i],"PC");
        CHECK(ref.setCC(70,mix[i])&&ref.store(programs[i]));
    }
    u.reset();ref.clearBuffers();
    for(int i=0;i<3;i++){
        constexpr UInt offset=89;
        OK(MusicDeviceMIDIEvent(u.au,0xc0u+UInt(i),programs[i],0,offset));
        u.render(1024);
        double effect=0;
        for(UInt t=0;t<1024;t++){
            if(t==offset)CHECK(ref.recall(programs[i]));
            const auto x=u.samples.in(t);
            const auto y=ref.tick(x);
            u.compare(t,y);
            if(i==0&&t<offset)effect+=std::abs(y.l-x.l);
            ++stats.offsetSamples;
        }
        if(!i)CHECK(effect>0.01);
        auto s=u.read();
        CHECK(s.view.focus==programs[i] && s.view.p.cc[70]==mix[i]);
        ++stats.midiPC;
    }
    phase="MIDI offsets within one block";
    const UInt times[]={7,211,709};
    for(int i=0;i<3;i++)OK(MusicDeviceMIDIEvent(u.au,0xcf,programs[i],0,times[i]));
    u.render(1024);
    for(UInt t=0;t<1024;t++){
        for(int i=0;i<3;i++)if(t==times[i])CHECK(ref.recall(programs[i]));
        u.compare(t,ref.tick(u.samples.in(t)));++stats.offsetSamples;
    }
    stats.midiPC+=3;
    phase="MIDI filters and empty PC";
    CHECK(!u.read().view.exists(79));
    u.command(kChannel,16);
    OK(MusicDeviceMIDIEvent(u.au,0xc0,0,0,0));
    OK(MusicDeviceMIDIEvent(u.au,0xcf,79,0,64));
    u.match(ref,512);CHECK(u.read().view.focus==127);
    OK(MusicDeviceMIDIEvent(u.au,0xcf,80,0,0));
    CHECK(ref.recall(80));u.match(ref,512);CHECK(u.read().view.focus==80);
    ++stats.midiPC;
    phase="MIDI raw CC";
    OK(MusicDeviceMIDIEvent(u.au,0xbf,69,35,0));
    CHECK(ref.setCC(69,35));u.match(ref,512);CHECK(u.read().view.p.cc[69]==35);
}
static NSDictionary* midiChannelControl(AudioComponent c){
    phase="retired expression binding";
    Unit u(c);u.init();
    Float32 obsolete=0;
    CHECK(AudioUnitGetParameter(u.au,live::Expression,global,0,&obsolete)!=noErr);
    CHECK(AudioUnitSetParameter(u.au,live::Expression,global,0,7,0)!=noErr);
    Command bind{};bind.event={live::Expression,70};
    CHECK(AudioUnitSetProperty(u.au,kCommand,global,0,&bind,sizeof(bind))!=noErr);
    phase="MIDI channel selection and direct knob CC";
    auto send=[&](UInt channel,UInt cc,UInt value){
        OK(MusicDeviceMIDIEvent(u.au,0xb0+(channel-1),cc,value,0));
        u.render(64,true);
        const auto s=u.read();
        CHECK(s.view.mapping==-1 && u.parameter(70)==s.view.p.cc[70]);
        return int(s.view.p.cc[70]);
    };
    CHECK(u.parameter(kChannel)==0 && send(1,70,23)==23);
    const auto before=u.read().view.p;
    const int afterCC11=send(1,11,45);
    const auto after=u.read().view.p;
    for(int id=64;id<=71;++id)CHECK(before.cc[id]==after.cc[id]);
    u.parameter(kChannel,16);
    const int filtered=send(1,70,99);
    const int direct=send(16,70,58);
    CHECK(filtered==23 && direct==58 && send(16,11,82)==direct);
    u.parameter(kChannel,0);
    CHECK(send(3,70,37)==37);
    return @{@"legacyBindingRejected":@YES, @"afterCC11Mix":@(afterCC11),
             @"wrongChannelMix":@(filtered), @"directCC70Mix":@(direct)};
}
// Extra probes stay out of the original planar comparison totals.
struct Extra {
    UInt programs=0,pcBlocks=0,stereoFormats=0,stereoBlocks=0,stereoSamples=0;
    float stereoError=0;
} extra;
static void fullBank(AudioComponent c){
    phase="128 MIDI program changes across instances";
    Unit u(c);u.init();
    Unit writer(c);writer.init();
    auto old=u.read().view.recallRevision;
    for(int i=0;i<128;i++){
        char name[36];
        std::snprintf(name,sizeof(name),"PC %d 测试",i);
        writer.command(69,127-i);writer.command(kOrder,i%24);
        writer.command(live::Store,i,name);
    }
    for(int k=0;k<128;k++){
        const int pc=(k*59)%128; // Odd stride visits all seven-bit values exactly once.
        char name[36];
        std::snprintf(name,sizeof(name),"PC %d 测试",pc);
        OK(MusicDeviceMIDIEvent(u.au,0xc0u+(k%16),pc,0,0));
        u.render(128);
        auto s=u.read();
        CHECK(s.view.focus==pc && s.view.exists(pc) && s.view.recallRevision!=old);
        CHECK(s.view.p.cc[69]==127-pc && s.view.p.order==live::orderFor(pc%24));
        CHECK(u.parameter(kProgram)==pc && u.parameter(69)==127-pc && !std::strcmp(s.names[pc],name));
        old=s.view.recallRevision;
        ++extra.programs;
    }
    CHECK(writer.read().view.focus==127 && writer.parameter(69)==0);
}

struct Stereo {
    std::array<float,maximum*2+2> src{},dst{};
    UInt expected=0;
    bool pulled=false;
    static OSStatus inputCallback(void* data,AudioUnitRenderActionFlags*,const AudioTimeStamp*,
                                  UInt bus,UInt n,AudioBufferList* list){
        auto& p=*static_cast<Stereo*>(data);
        if(bus||!list||list->mNumberBuffers!=1||n!=p.expected||p.pulled)return kAudio_ParamError;
        auto& b=list->mBuffers[0];
        if(b.mNumberChannels!=2 || (b.mData&&b.mDataByteSize<n*8))return kAudio_ParamError;
        if(!b.mData)b.mData=p.dst.data()+1;
        b.mDataByteSize=n*8;
        std::memcpy(b.mData,p.src.data()+1,b.mDataByteSize);
        p.pulled=true;
        return noErr;
    }
};
static void interleaved(AudioComponent c){
    phase="interleaved stereo";
    for(int rate:{44100,48000,96000}){
        Stereo s;
        Unit u(c,rate);
        for(auto scope:{UInt(input),UInt(output)}){
            auto format=u.get<AudioStreamBasicDescription>(kAudioUnitProperty_StreamFormat,scope);
            format.mFormatFlags=kAudioFormatFlagsNativeFloatPacked;
            format.mBytesPerPacket=format.mBytesPerFrame=8;
            u.set(kAudioUnitProperty_StreamFormat,format,scope);
        }
        AURenderCallbackStruct hook{Stereo::inputCallback,&s};
        u.set(kAudioUnitProperty_SetRenderCallback,hook,input);
        u.init();
        chroma::Session ref;CHECK(ref.prepare(rate,live::firstPatch()));
        for(int j=0;j<5;j++)for(UInt n:{32u,127u,256u,512u,1024u,2048u}){
            u.samples.fill(u.position,n,false);
            s.expected=n;s.pulled=false;
            s.dst.fill(std::numeric_limits<float>::quiet_NaN());
            s.dst[0]=s.dst[2*n+1]=Samples::fence;
            for(UInt i=0;i<n;i++){
                s.src[1+i*2]=u.samples.src[0][i+1];
                s.src[2+i*2]=u.samples.src[1][i+1];
            }
            AudioBufferList list{1,{{2,n*8,s.dst.data()+1}}};
            AudioTimeStamp ts{};ts.mSampleTime=u.position;ts.mFlags=kAudioTimeStampSampleTimeValid;
            AudioUnitRenderActionFlags flags=0;
            OK(AudioUnitRender(u.au,&flags,&ts,0,n,&list));
            CHECK(s.pulled && list.mNumberBuffers==1 && list.mBuffers[0].mNumberChannels==2);
            CHECK(list.mBuffers[0].mDataByteSize==8*n && list.mBuffers[0].mData==s.dst.data()+1);
            CHECK(s.dst[0]==Samples::fence && s.dst[2*n+1]==Samples::fence);
            for(UInt i=0;i<n;i++){
                auto expected=ref.tick(u.samples.in(i));
                for(int ch=0;ch<2;ch++){
                    float err=std::abs(s.dst[1+2*i+ch]-(ch?expected.r:expected.l));
                    CHECK(std::isfinite(err) && err<=1.e-6f);
                    extra.stereoError=std::max(extra.stereoError,err);
                    ++extra.stereoSamples;
                }
            }
            u.position+=n;++extra.stereoBlocks;
        }
        ++extra.stereoFormats;
    }
}
} // namespace
int main(int argc,char** argv){
    @autoreleasepool {
        CHECK(argc==2);
        NSString* path=[NSString stringWithUTF8String:argv[1]];
        CHECK(path.isAbsolutePath);
        identity="aumf";phase="registration";
        auto c=loadLocal(path);
        formats(c);
        effectsAndRoutes(c);
        stateRoundtrip(c);
        guardedPresetEdits(c);
        hostTempo(c);
        midiEvents(c);
        NSDictionary* channels=midiChannelControl(c);
        const auto before=stats.blocks;
        fullBank(c);extra.pcBlocks=stats.blocks-before;stats.blocks=before;
        interleaved(c);
        CHECK(extra.programs==128 && extra.pcBlocks==128 && extra.stereoFormats==3);
        CHECK(extra.stereoBlocks==90 && extra.stereoSamples==119970);
        CHECK(stats.modes==20 && stats.routes==24);
        CHECK(stats.formats==9 && stats.bypasses==9 && stats.states==2);
        CHECK(stats.rejected==3 && stats.midiPC==7 && stats.offsetSamples==4096);
        CHECK(stats.legacyRestores==1 && stats.wrongIdentityRejected==3);
        CHECK(stats.guardedEdits==3 && stats.staleEditsRejected==6);
        CHECK(stats.parameters==34 && stats.automation==39 && stats.resets==19);
        CHECK(stats.stored==3 && stats.imports==1 && stats.follows==2);
        NSDictionary* report=@{
            @"status":@"PASS", @"loading":useInstalledAU()?@"AudioComponentFindNext":@"CFBundle + local AudioComponentRegister",
            @"identities":@[@"aumf ChS2 ShSt"],
            @"rates":@[@44100,@48000,@96000], @"layout":@[@"1->1",@"1->2",@"2->2"],
            @"blockSizes":@[@32,@64,@127,@128,@256,@512,@1024,@2048],
            @"formats":@(stats.formats), @"blocks":@(stats.blocks),
            @"modeComparisons":@(stats.modes), @"routeComparisons":@(stats.routes),
            @"standaloneSamples":@(stats.samples), @"maxError":@(stats.peakError),
            @"bypassTests":@(stats.bypasses), @"bypassSamples":@(stats.drySamples),
            @"bypassMaxError":@(stats.dryError), @"resets":@(stats.resets),
            @"parametersTotal":@(stats.parameters), @"automation":@(stats.automation),
            @"midiPCChanges":@(stats.midiPC), @"midiOffsetsComparedFrames":@(stats.offsetSamples),
            @"midiChannelControl":channels,
            @"classInfoRestores":@(stats.states), @"corruptRejected":@(stats.rejected),
            @"legacyAufxRestores":@(stats.legacyRestores), @"wrongIdentityRejected":@(stats.wrongIdentityRejected),
            @"guardedPresetEdits":@(stats.guardedEdits), @"stalePresetEditsRejected":@(stats.staleEditsRejected),
            @"hostTempoChanges":@(stats.follows), @"bankImports":@(stats.imports),
            @"slotsStored":@(stats.stored), @"currentSoundIsolation":@YES, @"globalPresetSharing":@YES,
            @"midiAllPrograms":@(extra.programs), @"extraPCBlocks":@(extra.pcBlocks),
            @"interleavedFormats":@(extra.stereoFormats), @"interleavedBlocks":@(extra.stereoBlocks),
            @"interleavedSamples":@(extra.stereoSamples), @"interleavedMaxError":@(extra.stereoError),
            @"hardware":@NO, @"installed":@(useInstalledAU())};
        auto data=[NSJSONSerialization dataWithJSONObject:report options:NSJSONWritingSortedKeys error:nullptr];
        CHECK(data);std::fwrite(data.bytes,1,data.length,stdout);std::puts("");
    }
}
