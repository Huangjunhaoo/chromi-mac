#pragma once
#include "common.hpp"

namespace chroma {
namespace movement_detail {
inline float row(float u, const float (&tab)[7]) {
    const float x = u*6.0f;
    const int i = std::min(5,int(x));
    return lerp(tab[i],tab[i+1],x-float(i));
}
inline float cycles(float u, float bpm, float freeHz) {
    constexpr float ratio[7]={.125f,.25f,.5f,1.f,1.5f,2.f,4.f};
    return bpm>0.f ? clamp(bpm*ratio[std::min(6,int(7*u))]/60.f,.01f,40.f) : freeHz;
}
inline float vibratoHz(float u) {
    constexpr float vc[7]={0,.166f,.25f,.333f,.5f,.833f,1};
    float x=row(u,vc);
    float f=x<=.5f ? .5f+7*x : (x<.83f ? 4+(x-.5f)*(4/.33f) : 8+(x-.83f)*(8/.17f));
    for (float edge : {3.f,4.f,6.25f}) if (f>edge && f<edge+.25f) f=edge;
    return f;
}
inline int pitchStep(float u) {
    // The central pair straddles unison. R155 gives a wide detent on both sides.
    constexpr int step[24]={-2048,-1926,-1797,-1660,-1515,-1362,-1199,-1027,-845,-651,-446,-229,
                            243,501,774,1064,1371,1696,2041,2405,2792,3202,3636,4096};
    const bool up = u>=.5f;
    const float x=up ? (u-.6f)/.32f : (u-.05f)/.35f;
    return step[(up?12:0)+std::min(11,int(clamp(x,0,1)*12))];
}
inline int tap(float amount) {
    return amount<41.f/127 ? 0 : amount<64.f/127 ? 1 : amount<89.f/127 ? 2 : 3;
}
} // movement_detail

class Movement {
    struct Line {
        Delay l,r;
        void prepare(int n) {l.prepare(n);r.prepare(n);}
        void reset() {l.reset();r.reset();}
        void push(Frame x) {l.push(x.l);r.push(x.r);}
        Frame read(float dl,float dr) const {return {l.read(dl),r.read(dr)};}
    };
    struct Clock {
        double p=0;
        float phase(float inc) {
            p+=inc;
            p-=std::floor(p);
            return float(p);
        }
    };
    // A continuous random ramp. No random-number calls to the host.
    struct Wander {
        uint32_t seed=1;
        float t=1.f,a=0,b=0,speed=1.f;
        float uniform() {
            seed^=seed<<13;seed^=seed>>17;seed^=seed<<5;
            return float(seed>>8)*(1.f/16777216.f);
        }
        float advance(float inc) {
            if (t>=1.f) {
                t-=1.f;a=b;b=2*uniform()-1.f;speed=.58f+uniform()*1.1f;
            }
            float y=lerp(a,b,t*t*(3.f-2.f*t));
            t+=inc*speed;
            return y;
        }
    };
    struct Filter {
        float a=0,b=0;
        float low(float x,float k,float res) {
            a+=k*(x-a+clamp(2*(a-b),-1,1)*res);
            b+=k*(a-b);
            return b;
        }
    };
    struct State {
        Clock osc[7]{};
        Wander rnd[10]{};
        float baseDelay[3]{};
        Frame doublerLow{},doublerDC{};
        float apIn[2][12]{},apOut[2][12]{},tapGain[4]{},fb[2]{};
        float dryLag=0,vibDepth=0;
        Filter tremLP[2]{},tremHP[2]{};
        Frame colour[4]{};
        float shift=0;
        bool started[5]{};
    } s;
    float sr=48000,dt=1.f/48000,scale=1;
    float lowK=0,highK=0,pitchK=0,joinK=0;
    Line longD,smallD[3],vibD,phaseD,pitchD;
    float pole(float hz) const {return 1.f-std::exp(-2.f*pi*hz*dt);}
    static float wave(float phase) {return std::sin(2*pi*phase);}
    static Frame ap(Line& line, Frame x, float lag, float gl, float gr) {
        auto old=line.read(lag,lag);
        Frame store={x.l+gl*old.l,x.r+gr*old.r};
        line.push(store);
        return {old.l-gl*store.l,old.r-gr*store.r};
    }
    Frame doubler(Frame x,float rate,float amount,float drift,bool stereo) {
        using movement_detail::row;
        constexpr float distances[3][7]={
            {420,572,698,835,1067,1578,1896},
            {580,790,965,1155,1476,2181,2269},
            {725,988,1206,1444,1845,2728,3566}};
        constexpr float depths[7]={8,20,32,44,44,44,44};
        constexpr float speeds[7]={.5f,.5f,.6f,.7f,.8f,.9f,.9f};
        constexpr float frequency[3]={.2825f,.9718f,.476f};
        constexpr float mix[3]={.41f,.33f,.26f};
        const float speed=row(drift,speeds),depth=row(drift,depths);
        const float bias=drift*drift*65*s.rnd[0].advance(.56f*dt);
        Frame wet{};
        for(int i=0;i<3;i++) {
            const float wanted=row(rate,distances[i]);
            float& d=s.baseDelay[i];
            if(!s.started[0])d=wanted;
            d+=clamp((wanted-d)/(4096.f*scale),-4.f/scale,4.f/scale);
            float phase=s.osc[i].phase(frequency[i]*speed*dt);
            const float move=lerp(wave(phase),s.rnd[i+1].advance(2*speed*dt),.62f*drift);
            const float lag=(d+depth*move+bias)*scale;
            float skew=stereo ? (7+2*i)*(1+2*std::min(1.f,drift*6))*scale:0;
            wet=wet+longD.read(lag,lag+skew)*mix[i];
        }
        // Transform input for future taps. Dry remains untouched.
        Frame a=ap(smallD[0],x,130*scale,.175f+.19f*drift,stereo?.37f:.175f+.19f*drift);
        a=ap(smallD[1],a,341*scale,.425f-.27f*drift,stereo?.29f:.425f-.27f*drift);
        a=ap(smallD[2],a,114*scale,.125f+.16f*drift,stereo?.24f:.125f+.16f*drift);
        longD.push(a);
        s.doublerLow=s.doublerLow+(wet-s.doublerLow)*lowK;
        s.doublerDC=s.doublerDC+(s.doublerLow-s.doublerDC)*highK;
        return x+(s.doublerLow-s.doublerDC)*amount;
    }
    Frame vibrato(Frame x,float rate,float amount,float drift,float bpm,bool stereo) {
        using namespace movement_detail;
        constexpr float depthRate[7]={1,1,.5f,.375f,.1875f,.1875f,.09375f};
        constexpr float depthKnob[7]={0,.1f,.3f,.4f,.5f,.6f,1};
        const float f=cycles(rate,bpm,vibratoHz(rate));
        float limit=row(rate,depthRate);
        if(bpm>0)limit=clamp(1.25f/f,.075f,1.f);
        const float goal=limit*row(amount,depthKnob);
        if(!s.started[1])s.vibDepth=goal;
        s.vibDepth+=joinK*(goal-s.vibDepth);
        float common=wave(s.osc[3].phase(f*dt));
        float l=lerp(common,s.rnd[4].advance(dt*2.3f*f),drift);
        float r=lerp(common,s.rnd[5].advance(dt*2.3f*f),drift);
        if(!stereo)r=l;
        vibD.push(x);
        const float d=s.vibDepth*scale;
        auto wet=vibD.read(1+d*(384+256*l),1+d*(384+256*r));
        return x+(wet-x)*clamp(amount*25,0,1);
    }
    Frame phaser(Frame x,float rate,float amount,float drift,float bpm,bool stereo) {
        using namespace movement_detail;
        const float f=cycles(rate,bpm,.07f*std::exp2(6.25f*rate));
        float p=s.osc[4].phase(f*dt);
        float random=s.rnd[6].advance((f+.12f)*dt*2);
        int choice=tap(amount);
        for(int i=0;i<4;i++) {
            const float target=i==choice ? 1.f : 0.f;
            if(!s.started[2])s.tapGain[i]=target;
            else s.tapGain[i]+=joinK*(target-s.tapGain[i]);
        }
        const float lag=.15f+3.9f*amount;
        if(!s.started[2])s.dryLag=lag;
        s.dryLag+=joinK*(lag-s.dryLag);
        float time=1+s.dryLag*scale;
        auto dry=phaseD.read(time,time);phaseD.push(x);
        auto side=[&](int c,float in) {
            float ph=p+(c&&stereo ? .09f+.19f*drift:0);
            float mod=lerp(wave(ph),random,.72f*drift);
            float freq=680.f*std::exp2((1.f+1.55f*amount)*mod);
            float g=std::tan(pi*std::min(.37f,freq*dt)),coef=(1-g)/(1+g);
            float z=in+s.fb[c]*(.12f+.44f*amount),sum=0;
            int t=0;
            for(int i=0;i<12;i++) {
                float y=coef*(z+s.apOut[c][i])-s.apIn[c][i];
                s.apIn[c][i]=z;s.apOut[c][i]=y;z=y;
                if(i==3||i==5||i==7||i==11)sum+=z*s.tapGain[t++];
            }
            s.fb[c]=sum/(1.f+.5f*std::abs(sum));
            return sum;
        };
        Frame y{side(0,x.l),side(1,x.r)};
        float engage=clamp(amount*8,0,1);
        return x+((dry+y)*.5f-x)*engage;
    }
    Frame tremolo(Frame x,float rate,float amount,float drift,float bpm,bool stereo) {
        float f=movement_detail::cycles(rate,bpm,.33f*std::exp2(5.5f*rate));
        float p=s.osc[5].phase(f*dt);
        float alt=s.rnd[7].advance(2.4f*f*dt);
        float motion=lerp(-std::cos(2*pi*p),alt,drift);
        float atten=.5f*amount*(1+motion);
        float skew=stereo ? .36f*drift*amount*wave(p):0;
        float low=pole(lerp(13400,2900,atten)),high=pole(40+230*atten);
        auto side=[&](int c,float in,float pan) {
            float z=s.tremLP[c].low(in,low,.2f*amount+.14f*drift);
            z-=s.tremHP[c].low(z,high,.35f*amount+.12f*drift);
            return lerp(in,z,.68f*amount)*(1-atten)*(1+pan);
        };
        return {side(0,x.l,skew),side(1,x.r,-skew)};
    }
    Frame pitch(Frame x,float rate,float amount,float drift) {
        float next=float(movement_detail::pitchStep(rate));
        if(!s.started[4])s.shift=next;
        s.shift+=clamp(next-s.shift,-.25f/scale,.25f/scale);
        const float deviation=std::max(208.f,.1f*std::abs(s.shift))*drift;
        float delta=(s.shift+deviation*s.rnd[8].advance(dt*3.2f))/4096.f;
        float span=9216*scale;
        float p=float(s.osc[6].p);
        s.osc[6].phase(-delta/span);
        Frame wet{};
        pitchD.push(x);
        for(int i=0;i<3;i++) {
            float u=p+float(i)/3;
            if(u>=1)u-=1;
            float window=(1-std::cos(2*pi*u))/3;
            float delay=1+span*u;
            wet=wet+pitchD.read(delay,delay)*window;
        }
        float shortLag=1+(490+120*drift*s.rnd[9].advance(1.7f*dt))*scale;
        wet=wet+(pitchD.read(shortLag,shortLag)-wet)*(.12f*drift);
        for(auto& z:s.colour) {z=z+(wet-z)*pitchK;wet=z;}
        return x*std::min(1.f,2-2*amount)+wet*std::min(1.f,2*amount);
    }
public:
    void prepare(float sampleRate) {
        sr=clamp(sampleRate,8000,384000);dt=1.f/sr;scale=sr/48000;
        lowK=pole(7400);highK=pole(115);pitchK=pole(11500);joinK=pole(34);
        longD.prepare(int(sr*.100f)+8);
        for(auto& d:smallD)d.prepare(int(.009f*sr)+8);
        vibD.prepare(int(.016f*sr)+8);
        phaseD.prepare(64);pitchD.prepare(int(.193f*sr)+8);
        reset();
    }
    void reset() {
        s=State{};
        for(unsigned i=0;i<10;i++)s.rnd[i].seed=0xa32467e1u^(0x9e3779b9u*(i+1));
        s.osc[1].p=.32;s.osc[2].p=.67;
        longD.reset();vibD.reset();phaseD.reset();pitchD.reset();
        for(auto& d:smallD)d.reset();
    }
    Frame tick(int effect,Frame input,const Knobs& k) {
        const float u=clamp(k.primary,0,1),a=clamp(k.amount,0,1),d=clamp(k.alt,0,1);
        bool wide=k.style==0||k.style==1||k.style==6;
        Frame y;
        switch(effect) {
            case 0:y=doubler(input,u,a,d,wide);break;
            case 1:y=vibrato(input,u,a,d,k.bpm,wide);break;
            case 2:y=phaser(input,u,a,d,k.bpm,wide);break;
            case 3:y=tremolo(input,u,a,d,k.bpm,wide);break;
            case 4:y=pitch(input,u,a,d);break;
            default:return input;
        }
        s.started[effect]=true;
        return y;
    }
};
} // namespace chroma
