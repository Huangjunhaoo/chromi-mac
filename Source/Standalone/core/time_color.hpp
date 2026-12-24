#pragma once
#include "common.hpp"
#include "drift.hpp"
#include "return_dynamics.hpp"

namespace chroma { namespace timecolor {
// The random service is local to REELS and COLLAGE. Other blocks on the
// hardware can consume draws between calls. Neither state is global here.
struct Draws {
    std::array<uint32_t,32> pool{};
    uint32_t state=0, last=0;
    uint32_t next(){return state=state*1664525u+1013904223u;}
    void reset(){
        state=0;
        for(int i=0;i<8;i++) next();
        for(auto& slot:pool) slot=next();
        last=pool.back();
    }
    uint32_t bits(){
        auto& v=pool[last&31];last=v;v=next();
        return last&0x3fffffff;
    }
    int pick(int n){return int((uint64_t(bits())*n)>>30);}
    double value(){return bits()*(1./1073741824.);}
};

// One-pole state increment at the original sample rate. Match the
// continuous time constant, leaving a=1 as a true pass-through.
inline float rate(float a,float scale){
    return a>=1.f||scale==1.f?a:1.f-std::pow(1.f-a,1.f/scale);
}
// Two distinct read modes. TIME sweeps use a moving fractional head.
// A change of sync period switches to two integer heads temporarily.
struct TapeTime {
    int delay=0,goal=0,previousGoal=0,retarget=0;
    float ms=0,lastBeat=0;
    uint32_t age=0;
    float weight=1.f;
    bool dual=false;
    static int samples(float v) {return int(48.f*v)*256;}
    void init(float v,float beat) {
        ms=v;lastBeat=beat;goal=delay=samples(v);dual=false;weight=1;age=0;retarget=0;
    }
    void set(float v,float beat){
        // A second tempo edit can replace a head at nearly full gain.
        // Retain one outgoing tap for a short host-only edge transition.
        if(dual && goal!=samples(v)){
            previousGoal=goal;
            retarget=400;
        }
        if(lastBeat!=beat){
            if(!dual)weight=0;
            lastBeat=beat;
            dual=true;
            age=0;
        }
        if(dual)ms=v;
        else {
            // Keep the single-precision multiply separate from the add.
            volatile float delta=(ms-v)*.94604998827f;
            ms=v+delta;
        }
        goal=samples(ms);
    }
    void tick(){
        if(retarget>0)--retarget;
        if(dual){
            weight=std::min(1.f,weight+89478.f/2147483648.f);
            if(++age>24000 && weight>=1.f && !retarget){dual=false;delay=goal;}
        }else {
            const int bound=std::clamp(std::abs(goal-delay)/8192,1,1024);
            delay+=std::clamp(goal-delay,-bound,bound);
        }
    }
};
struct Envelope {
    float current=0,target=0,start=0,dest=0;
    int i=400;
    void tick(const std::array<float,400>& w){
        if(i==400){
            i=current==target?384:0;
            if(std::abs(target-current)<.000208334f)current=target;
            start=current;dest=target;
        }
        current=lerp(start,dest,w[i++]);
    }
};
struct Reel {
    TapeTime transport;
    ReturnCurve returnCurve;
    float top=0;
    Envelope output,loop;
    float ready=0.f,driveTarget=0.f,extra=0.f,seenFb=0.f;
    drift::ReelMotion motion;
    double phase=0,time=0;
    uint64_t ticks=0;
    float u=0,v=0,ampU=0,ampV=0,cut=0;
    float gain=0,cache=0,drive=0;
    float hp=0.f,lp=0.f;
    float hpTarget=0,lpTarget=0,hpStep=.129761f/256,lpStep=.574383f/256;
    Frame offset{},lossGain{1.f,1.f};

    // 48 kHz reference clock, all units below are stereo pairs. The
    // 16/32/64/432/864 services advance only while REELS is selected.
    void step48(float a,float d,float fb,float wet,float hpWanted,float lpWanted,Draws& rng,
                const std::array<float,400>& w,float ms,float beat) {
        const auto t=ticks++;
        if((t&255)==240){
            ampU+=(.5f-ampU)/256.f; ampV+=(.82f-ampV)/256.f;
        }
        if((t&31)==0){
            phase+=221122./2147483648.;
            if(phase>=1)phase=0;
            u=ampU*float(.5+.5*std::sin(6.28318530718*phase));
            v=ampV*motion.oscillator(rng);
        }
        if(t && t%432==0){
            transport.set(ms,beat);
            cut=clamp(cut+(seenFb>.36f?.001f:-.001f),0.f,.05f);
            if(t%864==432){
                ready=std::min(1.f,ready+.09f);
                // Above the final direct row, the extra return rises in
                // bounded increments and decays over six inner services.
                top+=clamp((a>=.63999f?1.f:0.f)-top,-.18f,.18f);
                seenFb+=clamp(ready*(fb+.3f*top)-seenFb,-.075f,.075f);
                driveTarget+=clamp(ready*a-driveTarget,-.075f,.075f);
                motion.ctl.adopt(drift::word(d));
                extra=float(motion.ctl.drive/drift::Q);
                gain=float(motion.ctl.level/drift::Q);
                hpTarget+=clamp(hpWanted-hpTarget,-.075f,.075f);
                lpTarget+=clamp(lpWanted-lpTarget,-.075f,.075f);
            }
            output.target=ready*std::max(0.f,wet-cut);
            loop.target=ready*(fb+.3f*top);
            hpStep=std::abs(hpTarget-hp)/256.f;
            lpStep=std::abs(lpTarget-lp)/256.f;
        }
        if(t<432){
            hp=std::min(.129761f,hp+hpStep);lp=std::min(.574383f,lp+lpStep);
        }else{
            hp+=clamp(hpTarget-hp,-hpStep,hpStep);
            lp+=clamp(lpTarget-lp,-lpStep,lpStep);
        }
        output.tick(w);loop.tick(w);transport.tick();
        if((t&31)==15) cache+=(driveTarget+extra-cache)*.0625f;
        if((t&31)==31) {
            drive+=(cache-drive)*.002f;
            if(std::abs(cache-drive)<.002f)drive=cache;
            returnCurve.configure(drive);
        }
        motion.tick(t,rng,offset,lossGain);
    }
    float feedback(float x)const{return returnCurve.tick(x);}
};

// Generated offline in prepare. Independent rising and falling Kaiser
// half-windows; their sum is deliberately not constrained to one.
struct Splice {
    std::array<float,400> samples{};
    static double i0(double x){
        double sum=1,term=1;
        for(int k=1;k<=36;++k){term*=x*x/(4.*k*k);sum+=term;}
        return sum;
    }
    void prepare(){
        const double div=i0(15.);
        for(int i=0;i<400;i++)samples[i]=float(i0(30.*std::sqrt(double(i)*(799-i))/799.)/div);
    }
};
inline float grid(float x,int n){
    if(x<=0.f||x>=1.f)return x;
    return std::min(1.f,(1+int(n*x))/float(n));
}
struct SliceBus {
    Envelope blend,loop,mix;
    float high=0,filter=1,level=0;
    double clock=0;
    unsigned next=0;
    // Hold the signed step for a block of 16 reference frames (R268).
    // Enter in the warm state until the first Amount service.
    double pre=1.,preStep=0.;
    void movePre(unsigned phase){
        if((phase&15u)==0)preStep=std::trunc((filter-pre)*8388608.)/2147483648.;
        pre+=preStep;
    }
    static float feedback(float a,float top){
        return clamp(.24f*clamp(6.f*a-5.f,0.f,1.f)+.76f*top,0.f,1.f);
    }
    void step48(float a,const std::array<float,400>& w){
        if(next==0){
            next=1920;
            a=grid(a,1536);
            high+=clamp((a==1.f?1.f:0.f)-high,-.4f,.4f);
            float k=feedback(a,high);
            const float b=clamp(6.f*a-4.f,0.f,1.f);
            loop.target+=clamp(k-loop.target,-.5f,.5f);
            blend.target+=clamp(b-blend.target,-.5f,.5f);
            level+=clamp(clamp(6.f*a,0.f,1.f)-level,-.5f,.5f);
            mix.target=std::max(0.f,level-.33f*loop.target);
            float wanted=1.f-.236569f*b-.121544f*clamp(6.f*a-5.f,0.f,1.f);
            filter+=clamp(wanted-filter,-.5f,.5f);
        }
        movePre(1920-next);
        --next;
        blend.tick(w);loop.tick(w);mix.tick(w);
    }
    void tick(float value,float sr,const std::array<float,400>& w){
        clock+=48000./sr;
        while(clock>=1.){step48(value,w);clock-=1.;}
    }
};
inline int repeats(float amount){
    const int row=(int(1536.f*amount)+1)/256;
    return std::clamp(row-1,0,3);
}
} }
