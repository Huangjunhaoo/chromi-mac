#import <Cocoa/Cocoa.h>
#import <AudioUnit/AudioUnit.h>
#import <AudioToolbox/AudioUnitUtilities.h>
#import <AudioUnit/AUCocoaUIView.h>
#include <AudioUnitSDK/AUMIDIEffectBase.h>
#include "Library.hpp"

namespace study {
static constexpr auto invalid=kAudioUnitErr_InvalidPropertyValue;
static constexpr auto global=kAudioUnitScope_Global;
using Base=ausdk::AUMIDIEffectBase;
class Unit:public Base {
    std::unique_ptr<Processor> dsp;
    std::atomic<bool> bypass{false};
    std::vector<float> in0,in1,out0,out1;
    unsigned nIn=2,nOut=2;
public:
    explicit Unit(AudioComponentInstance instance):Base(instance,false),dsp(std::make_unique<Processor>(true)){
        Library::shared().attach(*dsp);
    }
    ~Unit()override{Library::shared().detach(*dsp);}
    UInt32 SupportedNumChannels(const AUChannelInfo** info)override{
        static constexpr AUChannelInfo pairs[]={{1,1},{1,2},{2,2}};
        if(info)*info=pairs;
        return std::size(pairs);
    }
    bool ValidFormat(AudioUnitScope scope,AudioUnitElement el,const AudioStreamBasicDescription& f)override{
        if(el||f.mSampleRate<44100||f.mSampleRate>96000||!std::isfinite(f.mSampleRate)||
           f.mChannelsPerFrame<1||f.mChannelsPerFrame>2)return false;
        if(f.mChannelsPerFrame==2&&!(f.mFormatFlags&kAudioFormatFlagIsNonInterleaved)){
            if(f.mBytesPerFrame!=8||f.mBytesPerPacket!=8)return false;
            auto planar=f;planar.mFormatFlags|=kAudioFormatFlagIsNonInterleaved;
            planar.mBytesPerFrame=planar.mBytesPerPacket=4;
            return Base::ValidFormat(scope,el,planar);
        }
        return Base::ValidFormat(scope,el,f);
    }
    OSStatus Initialize()override{
        auto fi=GetStreamFormat(kAudioUnitScope_Input,0),fo=GetStreamFormat(kAudioUnitScope_Output,0);
        if(fi.mSampleRate!=fo.mSampleRate||!ValidFormat(kAudioUnitScope_Input,0,fi)||
           !ValidFormat(kAudioUnitScope_Output,0,fo))return kAudioUnitErr_FormatNotSupported;
        auto n=GetMaxFramesPerSlice();
        if(!n||n>1048576)return kAudioUnitErr_TooManyFramesToProcess;
        nIn=fi.mChannelsPerFrame;nOut=fo.mChannelsPerFrame;
        auto rc=Base::Initialize();if(rc)return rc;
        in0.resize(n);in1.resize(n);out0.resize(n);out1.resize(n);
        Library::shared().prepare(*dsp,fo.mSampleRate);
        return noErr;
    }
    void Cleanup()override{dsp->reset();Base::Cleanup();}
    OSStatus Reset(AudioUnitScope scope,AudioUnitElement el)override{
        auto rc=Base::Reset(scope,el);if(!rc)dsp->reset();return rc;
    }
    bool SupportsTail()override{return true;}
    Float64 GetTailTime()override{return 60.;}
    bool ShouldBypassEffect()override{return false;}
    void SetBypassEffect(bool state)override{Base::SetBypassEffect(state);bypass.store(state);}
    bool CanScheduleParameters() const override{return false;}
    OSStatus GetParameterList(AudioUnitScope scope,AudioUnitParameterID* ids,UInt32& count)override{
        count=scope==global?std::size(parameters):0;
        if(ids)for(unsigned i=0;i<count;i++)ids[i]=parameters[i].id;
        return noErr;
    }
    OSStatus GetParameterInfo(AudioUnitScope scope,AudioUnitParameterID id,AudioUnitParameterInfo& info)override{
        auto* p=findSpec(id);
        if(!p||scope!=global)return kAudioUnitErr_InvalidParameter;
        info={};info.flags=kAudioUnitParameterFlag_IsWritable|kAudioUnitParameterFlag_IsReadable;
        info.unit=p->unit;info.minValue=p->minimum;info.maxValue=p->maximum;
        live::Display defaults{};defaults.p=live::firstPatch();
        info.defaultValue=value(id,defaults,false);
        FillInParameterName(info,CFStringCreateWithCString(nullptr,p->title,kCFStringEncodingUTF8),true);
        return noErr;
    }
    OSStatus GetParameterValueStrings(AudioUnitScope scope,AudioUnitParameterID id,CFArrayRef* arr)override{
        auto* p=findSpec(id);
        if(!p||scope!=global||p->unit!=kAudioUnitParameterUnit_Indexed)return kAudioUnitErr_InvalidParameter;
        CFStringRef first=choice(id,0);if(!first)return kAudioUnitErr_InvalidProperty;
        CFRelease(first);
        if(arr){
            auto a=CFArrayCreateMutable(nullptr,0,&kCFTypeArrayCallBacks);
            for(int i=p->minimum;i<=p->maximum;i++){
                auto name=choice(id,i);CFArrayAppendValue(a,name);CFRelease(name);
            }
            *arr=a;
        }
        return noErr;
    }
    OSStatus GetParameter(AudioUnitParameterID id,AudioUnitScope scope,AudioUnitElement el,float& out)override{
        if(scope!=global||el||!findSpec(id))return kAudioUnitErr_InvalidParameter;
        out=dsp->parameter(id);return noErr;
    }
    OSStatus SetParameter(AudioUnitParameterID id,AudioUnitScope scope,AudioUnitElement el,float v,UInt32 offset)override{
        auto* p=findSpec(id);
        if(!p||scope!=global||el||!std::isfinite(v))return kAudioUnitErr_InvalidParameter;
        int n=int(std::lround(std::clamp(v,float(p->minimum),float(p->maximum))));
        return dsp->set(id,n,offset)?OSStatus(noErr):kAudioUnitErr_CannotDoInCurrentContext;
    }
    OSStatus MIDIEvent(UInt32 status,UInt32 a,UInt32 b,UInt32 offset)override{
        if(status>255||a>=128||b>=128)return noErr;
        if((status&240)!=176&&(status&240)!=192&&status!=248&&status!=252)return noErr;
        return dsp->midi(status,a,b,offset)?OSStatus(noErr):kAudioUnitErr_CannotDoInCurrentContext;
    }
    OSStatus GetPropertyInfo(AudioUnitPropertyID id,AudioUnitScope scope,AudioUnitElement el,
                             UInt32& size,bool& writable)override{
        if(scope==global&&!el){
            writable=false;
            if(id==kAudioUnitProperty_CocoaUI){size=sizeof(AudioUnitCocoaViewInfo);return noErr;}
            if(id==kPanel){size=sizeof(Snapshot);return noErr;}
            if(id==kCommand){size=sizeof(Command);writable=true;return noErr;}
            if(id==kBankData){size=sizeof(CFDataRef);writable=true;return noErr;}
        }
        return Base::GetPropertyInfo(id,scope,el,size,writable);
    }
    OSStatus GetProperty(AudioUnitPropertyID id,AudioUnitScope scope,AudioUnitElement el,void* out)override{
        if(scope==global&&!el&&out){
            if(id==kAudioUnitProperty_CocoaUI){
                auto* data=static_cast<AudioUnitCocoaViewInfo*>(out);
                NSBundle* bundle=[NSBundle bundleForClass:NSClassFromString(@"CSStudyViewFactory")];
                if(!bundle.bundleURL)return kAudioUnitErr_InvalidProperty;
                data->mCocoaAUViewBundleLocation=(__bridge_retained CFURLRef)bundle.bundleURL;
                data->mCocoaAUViewClass[0]=CFStringCreateCopy(nullptr,CFSTR("CSStudyViewFactory"));
                return noErr;
            }
            if(id==kPanel){dsp->get(*static_cast<Snapshot*>(out));return noErr;}
            if(id==kCommand){*static_cast<Command*>(out)={};return noErr;}
            if(id==kBankData){
                auto bytes=Library::shared().save(*dsp,true);if(bytes.empty())return invalid;
                *static_cast<CFDataRef*>(out)=CFDataCreate(nullptr,bytes.data(),bytes.size());return noErr;
            }
        }
        return Base::GetProperty(id,scope,el,out);
    }
    OSStatus SetProperty(AudioUnitPropertyID id,AudioUnitScope scope,AudioUnitElement el,const void* data,UInt32 size)override{
        if(scope==global&&!el){
            if(id==kPanel)return kAudioUnitErr_PropertyNotWritable;
            if(id==kCommand){
                if(!data||size!=sizeof(Command))return invalid;
                return Library::shared().command(*dsp,*static_cast<const Command*>(data))?OSStatus(noErr):invalid;
            }
            if(id==kBankData){
                if(!data||size!=sizeof(CFDataRef))return invalid;
                return load(*static_cast<const CFDataRef*>(data),true);
            }
        }
        return Base::SetProperty(id,scope,el,data,size);
    }
    OSStatus load(CFDataRef data,bool bankOnly){
        if(!data||CFGetTypeID(data)!=CFDataGetTypeID())return invalid;
        auto n=CFDataGetLength(data);
        if(n<16||size_t(n)>(bankOnly?chroma::Bank::maxNamedSize:Archive::maxBytes))return invalid;
        auto first=CFDataGetBytePtr(data);
        if(!Library::shared().restore(*dsp,{first,first+n},bankOnly))return invalid;
        return noErr;
    }
    OSStatus SaveState(CFPropertyListRef* state)override{
        if(!state)return invalid;
        auto bytes=Library::shared().save(*dsp,false);if(bytes.empty())return invalid;
        CFPropertyListRef base=nullptr;
        auto rc=Base::SaveState(&base);if(rc)return rc;
        auto dict=CFDictionaryCreateMutableCopy(nullptr,0,static_cast<CFDictionaryRef>(base));CFRelease(base);
        auto data=CFDataCreate(nullptr,bytes.data(),bytes.size());
        CFDictionarySetValue(dict,CFSTR("ChromiState"),data);CFRelease(data);*state=dict;
        return noErr;
    }
    OSStatus RestoreState(CFPropertyListRef state)override{
        if(!state||CFGetTypeID(state)!=CFDictionaryGetTypeID())return invalid;
        auto d=static_cast<CFDictionaryRef>(state);
        auto desc=GetComponentDescription();
        auto matches=[&](CFStringRef key,UInt32 want){
            auto number=static_cast<CFNumberRef>(CFDictionaryGetValue(d,key));SInt32 found=0;
            return number&&CFGetTypeID(number)==CFNumberGetTypeID()&&
                CFNumberGetValue(number,kCFNumberSInt32Type,&found)&&UInt32(found)==want;
        };
        // Older Chromi audio effects used the same archive. Hosts may supply
        // that state directly, even though only the Music Effect is registered.
        const bool compatibleType=matches(CFSTR("type"),desc.componentType) ||
            (desc.componentType==kAudioUnitType_MusicEffect && matches(CFSTR("type"),kAudioUnitType_Effect));
        if(!compatibleType || !matches(CFSTR("subtype"),desc.componentSubType) ||
           !matches(CFSTR("manufacturer"),desc.componentManufacturer))return invalid;
        return load(static_cast<CFDataRef>(CFDictionaryGetValue(d,CFSTR("ChromiState"))),false);
    }
    OSStatus ProcessBufferLists(AudioUnitRenderActionFlags& flags,const AudioBufferList& src,
                                AudioBufferList& dst,UInt32 n)override{
        if(!n)return noErr;
        if(n>in0.size())return kAudioUnitErr_TooManyFramesToProcess;
        auto valid=[n](const AudioBufferList& list,unsigned channels){
            if(list.mNumberBuffers!=1&&list.mNumberBuffers!=channels)return false;
            const unsigned width=channels/list.mNumberBuffers;
            for(unsigned i=0;i<list.mNumberBuffers;i++){
                const auto& b=list.mBuffers[i];
                if(b.mNumberChannels!=width||b.mDataByteSize<n*width*sizeof(float)||!b.mData)return false;
            }
            return true;
        };
        if(!valid(src,nIn)||!valid(dst,nOut))return kAudio_ParamError;
        const auto* l=static_cast<const float*>(src.mBuffers[0].mData);
        const float* r=nullptr;
        if(flags&kAudioUnitRenderAction_OutputIsSilence){
            std::fill_n(in0.data(),n,0.f);r=l=in0.data();
        }else if(nIn==2){
            if(src.mNumberBuffers==2)r=static_cast<const float*>(src.mBuffers[1].mData);
            else{
                for(unsigned i=0;i<n;i++){in0[i]=l[2*i];in1[i]=l[2*i+1];}
                l=in0.data();r=in1.data();
            }
        }
        auto* left=static_cast<float*>(dst.mBuffers[0].mData);
        float* a=left;float* b=nullptr;
        if(nOut==2){
            if(dst.mNumberBuffers==2)b=static_cast<float*>(dst.mBuffers[1].mData);
            else {a=out0.data();b=out1.data();}
        }
        double beat=0,tempo=0;
        if(dsp->parameter(kFollow)&&CallHostBeatAndTempo(&beat,&tempo)!=noErr)tempo=0;
        if(dsp->process(l,r,a,b,n,bypass.load(),tempo)){
            // Refresh all linked parameters once per block after publication.
            AudioUnitParameter param{GetComponentInstance(),kAUParameterListener_AnyParameter,global,0};
            AUParameterListenerNotify(nullptr,nullptr,&param);
        }
        if(a!=left)for(unsigned i=0;i<n;i++){left[i*2]=a[i];left[i*2+1]=b[i];}
        flags&=~kAudioUnitRenderAction_OutputIsSilence;
        return noErr;
    }
};
} // namespace study
// A single Music Effect accepts audio, MIDI and host parameter automation.
using Chromi=study::Unit;
AUSDK_COMPONENT_ENTRY(ausdk::AUMIDIEffectFactory,Chromi)
