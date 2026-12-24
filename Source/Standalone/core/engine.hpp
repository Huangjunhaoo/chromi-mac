#pragma once
#include "character.hpp"
#include "movement.hpp"
#include "diffusion.hpp"
#include "texture.hpp"
#include <cstddef>

namespace chroma {
using Order=std::array<int,4>;
struct Patch {
    std::array<unsigned char,128> cc{};
    Order order{0,1,2,3};
    unsigned dualMask=3, dualBits=0; // U selects the slots kept active by CC92.
    bool trails=false;
    float bpm=0;
    Patch(){
        for(int m=0;m<4;m++){cc[16+m]=110;cc[103+m]=127;}
        for(int q=64;q<=79;q++)cc[q]=64;
        cc[70]=cc[91]=cc[92]=127;
        cc[74]=cc[76]=0;
    }
    static bool supported(int n){
        return (n>=16 && n<=19) || (n>=64 && n<=79) || n==84 ||
               n==91 || n==92 || (n>=103 && n<=106);
    }
    static bool validOrder(Order o){
        unsigned b=0;
        for(int i:o){if (i<0 || i>3) return false; b|=1u<<i;}
        return b==15;
    }
    bool valid() const{
        for(auto x:cc) if(x>127)return false;
        return validOrder(order) && dualMask<=15 && dualBits<=15 &&
               (bpm==0 || (bpm>=20 && bpm<=400));
    }
    bool setCC(int n,int value){
        if(!supported(n)|| value<0 || value>127)return false;
        // cc[] stores canonical settings, not a transcript of controller events.
        // An OFF request retains the last choice; selecting again clears both bits.
        if(n>=16 && n<=19){
            int i=n-16;
            if(value>=110) {
                cc[103+i]=0;
                return true;
            }
            dualBits&=~(1u<<i);
            cc[103+i]=127;
        }else if(n>=103 && n<=106 && value>=64){
            int i=n-103;
            if(cc[16+i]>=110)cc[16+i]=0;
            dualBits&=~(1u<<i);
        }else if(n==92){
            unsigned keep=dualMask==15?0:dualMask;
            bool on=value>=64 || (value>=32 && keep!=0);
            cc[91]=on?127:0;
            if(value>=64)dualBits&=keep;
            else if(on)dualBits|=(15u^keep);
        }
        cc[n]=static_cast<unsigned char>(value);
        return true;
    }
    int effect(int m)const{return cc[16+m]/22;} // 5 is OFF
    int style()const{return cc[84]/44;}
    bool enabled(int m)const{
        return cc[103+m]>=64 && !(dualBits&(1u<<m)) && effect(m)<5;
    }
    bool master()const{return cc[91]>=64;}
};

namespace routing {
inline float safeSample(float a,float bound){
    if(!std::isfinite(a)||std::abs(a)<1.e-25f)return 0;
    return clamp(a,-bound,bound);
}
inline Frame safe(Frame x,float bound){
    return {safeSample(x.l,bound),safeSample(x.r,bound)};
}
inline Frame fade(Frame a,Frame b,float x){
    return x<=0?a:(x>=1?b:a+(b-a)*x);
}
inline float level(int code,bool global){
    const float q=clamp(1.05f*code/127.f-.025f,0,1);
    float knee=global?.35f:.4f;
    if(q<knee)return .5f+.5f*q/knee;
    return q<=1-knee?1.f:1.f+(q-1+knee)/knee;
}
// R221 ordinary scan, 113 reachable indices. The power law is evaluated
// only when the control changes. The dry side uses the complementary weight.
inline float mix(int code){
    constexpr unsigned char index[128]={
        0,0,3,5,7,8,10,11,12,13,14,15,16,17,18,19,
        20,21,22,23,24,25,26,27,28,28,29,30,31,32,33,34,
        35,35,36,37,38,39,40,41,42,43,43,44,46,47,48,49,
        50,51,51,52,53,54,54,55,56,57,58,59,60,61,62,63,
        64,65,65,66,67,68,69,70,71,72,72,73,74,75,76,76,
        77,78,79,80,81,82,83,84,85,85,86,87,88,89,89,90,
        91,93,94,95,97,98,99,100,101,102,103,104,105,106,107,108,
        109,109,110,111,112,113,113,114,115,116,117,118,125,127,127,127};
    return std::pow(index[code]/127.f,.7f);
}
struct Slope {
    float now=0,goal=0,step=0;
    int left=0;
    void set(float value,int frames){
        if(frames<=0){now=goal=value;step=0;left=0;return;}
        if(value==goal)return;
        goal=value;left=frames;step=(goal-now)/frames;
    }
    float next(){
        if(left>0)now=--left?now+step:goal;
        return now;
    }
};
inline float move(float value,float dest,float speed){
    return value<dest?std::min(dest,value+speed):std::max(dest,value-speed);
}
} // namespace routing

// One owner, block or sample boundaries. prepare / hardReset are offline.
// Patch changes and processing do not allocate. No file, device or GUI I/O.
class Engine {
    Character c;
    Movement m;
    Diffusion d;
    Texture t;
    Patch p;
    Order order{};
    struct Slot {
        int fx=5,style=0;
        float gate=0,feed=0;
    };
    Slot slot[4];
    // Match only Character's known fixed through-latency, leaving time effects intact.
    Frame recentDry[16]{};
    int cursor=0;
    routing::Slope control[16],wet,mixAlign;
    float fs=0,fadeStep=0,master=0,reorder=1,dryMaster=0;
    void target(int n,bool immediate){
        int code=p.cc[n];
        float x=code/127.f;
        int frames=immediate?0:int(fs*((n==68||n==66)?.012f:.006f)+.5f);
        if(n==70){
            wet.set(routing::mix(code),frames);
            mixAlign.set(wet.goal>0?1.f:0.f,frames);
        }
        if(n==73||n==75||n==77||n==79||n==78)x=routing::level(code,n==78);
        control[n-64].set(x,frames);
    }
    float knob(int n)const{return control[n-64].now;}
    Frame module(int i,Frame x) {
        Slot& a=slot[i];
        const int wanted=p.effect(i);
        const int style=(i==3 && wanted==0)?p.style():0;
        const bool change=a.fx!=wanted || a.style!=style;
        const bool engaged=p.enabled(i) && p.master();
        const bool tail=i==2 && p.trails && !change && !engaged;
        // Mute input before changing a time-based process. With trails on,
        // only the wet return remains connected while bypassed.
        bool playing=engaged && !change && wanted<5;
        a.feed=routing::move(a.feed,playing?1.f:0.f,fadeStep);
        bool output=playing || (tail && a.gate>0);
        const bool audible=a.gate>0;
        a.gate=routing::move(a.gate,output?1.f:0.f,fadeStep);
        // A hard cut discards the old audio instead of pausing it for
        // playback on resume. Wait for silence, and leave live trails and
        // ordinary effect changes alone. No sample buffers are swept here.
        if(audible && a.gate==0 && !engaged && !p.trails){
            switch(i){
                case 0:c.reset();break;
                case 1:m.reset();break;
                case 2:d.reset();break;
                default:t.reset();break;
            }
        }
        if(change && a.gate==0){a.fx=wanted;a.style=style;}
        if(a.fx==5 || a.gate==0)return x;
        Knobs k;
        k.primary=knob(64+2*i);
        k.amount=knob(65+2*i);
        k.alt=i==3?0.f:knob(72+2*i);
        k.style=a.style;k.bpm=p.bpm;
        float level=knob(73+2*i);
        Frame fx;
        switch(i){
            case 0:fx=c.tick(a.fx,x,k)*level;break;
            case 1:fx=m.tick(a.fx,x,k)*level;break;
            case 2:{
                const float direct=lerp(1.f,Diffusion::dryGain(a.fx,k.amount),a.feed);
                fx=x*direct+d.tick(a.fx,x*a.feed,k)*level;
                break;
            }
            default:fx=t.tick(a.fx,x,k)*level;break;
        }
        return routing::fade(x,routing::safe(fx,4.f),a.gate);
    }
public:
    bool prepare(float sampleRate,const Patch& patch=Patch{}){
        if(!(sampleRate>=44100 && sampleRate<=96000) || !patch.valid())return false;
        fs=sampleRate; p=patch; fadeStep=1.f/std::round(fs*.005f);
        c.prepare(fs);m.prepare(fs);d.prepare(fs);t.prepare(fs);
        init();
        return true;
    }
    const Patch& patch() const {return p;}
    bool setCC(int n,int value){
        if(!p.setCC(n,value))return false;
        if(n>=64 && n<=79)target(n,false);
        return true;
    }
    bool setOrder(Order requested){
        if(!Patch::validOrder(requested))return false;
        p.order=requested;return true;
    }
    bool setTempo(float bpm){
        if(bpm!=0 && !(bpm>=20 && bpm<=400))return false;
        p.bpm=bpm;return true;
    }
    void setTrails(bool on){p.trails=on;}
    bool apply(const Patch& patch){
        if(!patch.valid())return false;
        p=patch;
        for(int i=64;i<=79;i++)target(i,false);
        return true;
    }
    void hardReset(){
        assert(fs>0);
        c.reset();m.reset();d.reset();t.reset();
        init();
    }
    Frame tick(Frame input){
        assert(fs>0);
        Frame dry=routing::safe(input,1.f);
        for(auto& z:control)z.next();
        const float mix=wet.next();
        const bool diffTrail=p.trails && slot[2].fx!=5 && slot[2].gate>0;
        master=routing::move(master,(p.master()||diffTrail)?1.f:0.f,fadeStep);
        reorder=routing::move(reorder,order==p.order?1.f:0.f,fadeStep);
        if(reorder==0)order=p.order;
        Frame x=dry;
        for(int i:order)x=module(i,x);
        Frame fx=x*knob(78);
        const int ch=slot[0].fx;
        const int delay=(ch==0||ch==2||ch==3)?13:(ch==1?2:0);
        recentDry[cursor]=dry;
        const Frame reference=recentDry[(cursor+16-delay)&15];
        cursor=(cursor+1)&15;
        // At pure dry or bypass return the actual unprocessed input immediately.
        const float alignment=mixAlign.next()*slot[0].gate*reorder*dryMaster;
        // Keep dry gain on an independent ramp, even if trails are toggled
        // after master bypass. Wet history may still be returning.
        dryMaster=routing::move(dryMaster,p.master()?1.f:0.f,fadeStep);
        dry=routing::fade(dry,reference,alignment);
        if(dryMaster!=master){
            Frame delta=(x-dry)*(knob(78)*master)+dry*((knob(78)-1.f)*dryMaster);
            return routing::safe(dry+delta*(mix*reorder),1.f);
        }
        return routing::safe(routing::fade(dry,fx,mix*reorder*master),1.f);
    }
    void process(const float* left,const float* right,float* outL,float* outR,std::size_t count){
        assert((left&&outL&&outR)||count==0);
        for(std::size_t i=0;i<count;i++){
            const Frame y=tick({left[i],right?right[i]:left[i]});
            outL[i]=y.l;outR[i]=y.r;
        }
    }
private:
    void init(){
        cursor=0;
        for(auto& sample:recentDry)sample={};
        order=p.order;reorder=1;dryMaster=master=p.master()?1.f:0.f;
        for(int i=64;i<=79;i++)target(i,true);
        for(int i=0;i<4;++i){
            auto& a=slot[i];
            a.fx=p.effect(i);a.style=(i==3&&a.fx==0)?p.style():0;
            a.gate=a.feed=(p.master()&&p.enabled(i)&&a.fx<5)?1.f:0.f;
        }
    }
};
} // namespace chroma
