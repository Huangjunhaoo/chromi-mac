#pragma once
#include "common.hpp"

namespace chroma { namespace timecolor {
// Host convention for these two effects: unity corresponds to one
// internal 1/256 unit. Input trim and hardware calibration are independent.
struct ReturnCurve {
    float in=1.f,out=1.f;
    void configure(float d,int mode=0){
        const int g=3-std::clamp(mode,0,3);
        const float upper=clamp((d-.125f)*2.30f,0.f,2.f);
        const float power=d<.125f?g*(8.f*d):g+upper;
        const int octave=int(power);
        const float part=power-octave;
        // Only the first two segments are reachable (d <= 1).
        const float lift=upper<=1.f?1.f+.5696f*upper:1.5696f+1.5712f*(upper-1.f);
        in=float(1<<octave)*(1.f+part);
        out=std::min(1.f,lift*(1.f-.5f*part)/float(1<<octave));
    }
    float tick(float x)const{
        const float y=clamp(in*x,-1.f,1.f);
        return (y-y*y*y/3.f)*out;
    }
};

// Stereo-linked controller before the slice history. The gain table is
// evaluated analytically in prepare, never allocated on the audio thread.
struct SliceDetector {
    struct State {
        double power=0,z1=0,z2=0,env=0,ratio=0;
        double clock=0,energy=0;
        double gain=0,goal=0,makeup=0;
        uint64_t frame=0;
        int index=0;
    } s;
    std::array<float,656> curve{};
    double step=1.;
    void prepare(float sampleRate){
        step=48000./sampleRate;
        for(int i=0;i<=655;++i)curve[i]=float(std::exp2(-3.5*i/2047.));
        reset();
    }
    void reset(){s={};}
    static float scaled(float x){return clamp(x*.125f,-1.f,1.f);}
    // The detector takes the sum of absolute values before squaring, so
    // an antiphase pair produces the same envelope as an in-phase pair.
    void update(double energy,double threshold=4343078./2147483648.) {
        const uint64_t t=s.frame++;
        if(t%1216==0)s.ratio+=.1*(.32-s.ratio);
        // First successful service sets level, the next refreshes timing.
        s.makeup=std::min(578934208./536870912.,s.makeup+214748./536870912.);
        s.power+=.125*(energy-s.power);
        if(s.power<1.e-24)s.power=0;
        if((t&7)==7){
            const double q=std::max(0.,.5*std::sqrt(s.power)-threshold);
            s.z1+=.5439*(q-s.z1);
            s.z2+=.5439*(s.z1-s.z2);
            const double attack=t<1216?.07:.5994842052;
            const double release=t<1216?.99909901619:.9952144623;
            s.env=std::min(1.,attack*s.z2+release*s.env);
            if(s.env<1.e-24)s.env=s.z1=s.z2=0;
            s.index=std::min(655,int(2047.*std::min(1.,2.*s.env)*s.ratio));
            s.goal=curve[s.index];
        }
        s.gain+=.002*(s.goal-s.gain);
    }
    Frame tick(Frame x){
        const Frame in{scaled(x.l),scaled(x.r)};
        const float level=std::min(1.f,std::abs(in.l)+std::abs(in.r));
        // Integrate the energy across each 48 kHz reference interval.
        // Sampling only its last host frame loses alternate peaks at 96 kHz.
        const double energy=double(level)*level;
        if(step==1.)update(energy);
        else for(double remaining=step;remaining>0.;){
            const double span=std::min(remaining,1.-s.clock);
            s.energy+=span*energy;
            s.clock+=span;remaining-=span;
            if(s.clock>=1.-1.e-12){
                update(s.energy);
                s.energy=s.clock=0.;
            }
        }
        return in*float(8.*s.makeup*s.gain);
    }
};
struct SliceTone {
    float value=.763431f,target=.763431f,increment=0.f;
    int request=6000;
    static int requestFor(bool fast,float fb){
        return fast?3000+std::clamp(int(2000.*(1.-fb)),0,1999):6000;
    }
    static float coefficient(int hz) {
        return float(2.*std::sin(3.141592653589793*(hz/32)*32./48000.));
    }
    void set(bool fast,float feedback,float scale){
        int wanted=requestFor(fast,feedback);
        if(request==wanted)return;
        request=wanted;
        target=coefficient(wanted);
        increment=std::abs(target-value)/(256.f*scale);
    }
    float tick(){
        value+=clamp(target-value,-increment,increment);
        return value;
    }
};
} }
