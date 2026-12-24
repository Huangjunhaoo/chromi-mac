#pragma once
#include "Protocol.hpp"
namespace study {
struct Spec { int id; const char* title; int minimum,maximum; AudioUnitParameterUnit unit=kAudioUnitParameterUnit_Indexed; };
constexpr auto bit=kAudioUnitParameterUnit_Boolean;
constexpr auto raw=kAudioUnitParameterUnit_Generic;
constexpr Spec parameters[]={
    {kProgram,"Program (PC)",0,127},
    {16,"Character Mode",0,4},{17,"Movement Mode",0,4},{18,"Diffusion Mode",0,4},{19,"Texture Mode",0,4},
    {64,"Character Tilt",0,127,raw},{65,"Character Amount",0,127,raw},
    {66,"Movement Rate",0,127,raw},{67,"Movement Amount",0,127,raw},
    {68,"Diffusion Time",0,127,raw},{69,"Diffusion Amount",0,127,raw},
    {70,"Mix",0,127,raw},{71,"Texture Amount",0,127,raw},
    {72,"Character Sensitivity",0,127,raw},{73,"Character Level",0,127,raw},
    {74,"Movement Secondary",0,127,raw},{75,"Movement Level",0,127,raw},
    {76,"Diffusion Secondary",0,127,raw},{77,"Diffusion Wet Level",0,127,raw},
    {78,"FX Level",0,127,raw},{79,"Texture Level",0,127,raw},
    {83,"Capture PRE",0,1,bit},{84,"Filter Style",0,2},{91,"FX On",0,1,bit},
    {103,"Character On",0,1,bit},{104,"Movement On",0,1,bit},{105,"Diffusion On",0,1,bit},{106,"Texture On",0,1,bit},
    {kOrder,"Module Order",0,23},{kTrails,"Trails",0,1,bit},
    {kTempo,"Tempo (0 = Free)",0,400,kAudioUnitParameterUnit_BPM},{kMask,"Keep Modules",0,14},
    {kChannel,"MIDI Channel (0 = All)",0,16},
    {kFollow,"Follow Host Tempo",0,1,bit}
};
inline const Spec* findSpec(unsigned id) noexcept {
    for(const auto& p:parameters)if(id==unsigned(p.id))return &p;
    return nullptr;
}
inline int value(int id,const live::Display& s,bool follow){
    const auto& p=s.p;
    if(id>=16&&id<=19)return std::min(4,p.effect(id-16));
    if(id>=64&&id<=79)return p.cc[id];
    if(id>=103&&id<=106)return p.cc[id]>=64;
    switch(id){
        case 83:return s.route;
        case 84:return p.style();
        case 91:return p.master();
        case kOrder:return live::orderIndex(p.order);
        case kMask:return p.dualMask==15?0:int(p.dualMask);
        case kTempo:return int(std::lround(p.bpm));
        case kTrails:return p.trails;
        case kProgram:return std::max(0,s.focus);
        case kFollow:return follow;
        case kChannel:return s.channel;
        default:return 0;
    }
}
inline live::Event eventFor(int id,int v){
    if(id>=16&&id<=19)return {id,22*v};
    if((id>=103&&id<=106)||id==91||id==83)return {id,127*v};
    if(id==84)return {id,44*v};
    if(id==kProgram)return {live::SelectSlot,v};
    if(id==kTempo&&v>0&&v<20)v=20;
    return {id,v};
}
inline CFStringRef choice(int id,int index){
    static const char* const labels[][5]={
        {"Drive","Sweeten","Fuzz","Howl","Swell"},
        {"Doubler","Vibrato","Phaser","Tremolo","Pitch"},
        {"Cascade","Reels","Space","Collage","Reverse"},
        {"Filter","Squash","Cassette","Broken","Interference"}};
    if(id>=16&&id<=19)return CFStringCreateWithCString(nullptr,labels[id-16][index],kCFStringEncodingUTF8);
    if(id==84)return CFStringCreateCopy(nullptr,index==0?CFSTR("LPF"):index==1?CFSTR("TILT"):CFSTR("HPF"));
    if(id==kOrder){
        constexpr char letters[]="CMDT";
        const auto o=live::orderFor(index);
        return CFStringCreateWithFormat(nullptr,nullptr,CFSTR("%c > %c > %c > %c"),letters[o[0]],letters[o[1]],letters[o[2]],letters[o[3]]);
    }
    if(id==kProgram)return CFStringCreateWithFormat(nullptr,nullptr,CFSTR("PC %d"),index);
    return nullptr;
}
}
