#pragma once
#include "common.hpp"

namespace chroma { namespace timecolor {
// Q31 is confined to control and read-head state. R426 uses two
// independently truncated products and a separate last-row path.
namespace drift {
constexpr int full=2147483647, half=1073741824;
constexpr double Q=2147483648.;
inline int word(float x){return int(std::clamp(double(x)*Q,0.,double(full)));}
inline int mul(int a,int b){
    const int64_t p=int64_t(a)*b;
    return int(p/2147483648LL-(p<0 && p%2147483648LL!=0));
}
inline int move(int x,int goal,int step){return x+std::clamp(goal-x,-step,step);}
template<int N> struct Grid {
    int row,frac;
    explicit Grid(int q){
        const int cell=q<0xa3d70a?0:q>0x7f5c28f6?N*256:1+int((int64_t(q)*(256*N))>>31);
        row=cell>>8;frac=(cell&255)<<23;
    }
    int read(const int (&values)[N+1])const{
        return row==N?values[N]:mul(values[row],full-frac)+mul(values[row+1],frac);
    }
};
struct Tape {
    int advance=0,span=0,drive=0,level=0;
    static Tape at(int q){
        Grid<6> g(q);
        const int pace[]={143881,201863,201863,257698,257698,257698,257698};
        // R379: startup replaces the last four depth endpoints with H.
        const int depth[]={536870912,1202590843,1954210120,full,full,full,full};
        const int bias[]={0,0,0,0,0,107374182,214748365};
        const int gain[]={751619277,966367642,966367642,966367642,1181116006,1932735283,1932735283};
        return {g.read(pace),g.read(depth),g.read(bias),g.read(gain)};
    }
    void adopt(int q){
        const auto next=at(q);
        constexpr int d=386547072;
        advance=next.advance;
        span=move(span,next.span,d);
        drive=move(drive,next.drive,d);
        level=move(level,next.level,d);
    }
};
struct Walker {
    int pos=0,goal=0;
    template<class Rng> void tick(int pace,Rng& rng){
        const int old=pos;
        pos=move(old,goal,pace);
        if(pos==goal && (old!=pos || !old))goal=int(rng.bits()*2u);
    }
};
struct ReelMotion {
    Tape ctl;
    Walker head[2],loss[2];
    int speed[2]{},strength[2]{},target[2]{},hold[2]{},countdown=0;
    int position=0,step=0;
    template<class Rng> float oscillator(Rng& rng){
        if(step<0)position=std::max(0,position+step);
        else position+=std::min(full-position,step);
        if(!position || position==full){
            constexpr int low=214748368;
            const int r=low+int((int64_t(rng.bits())*(full-low))>>30);
            const int stride=int((int64_t(r)*287783)>>30);
            step=position?-stride:stride;
        }
        return float(position/Q);
    }
    template<class Rng> void tick(uint64_t t,Rng& rng,Frame& offset,Frame& lossGain){
        for(auto& h:head)h.tick(ctl.advance,rng);
        if((t&63)==48){
            // Right precedes left. A newly reached loss target may also be
            // replaced by the countdown on this same reference frame.
            for(int i=1;i>=0;--i){
                target[i]=ctl.level;
                if(--hold[i]<0){
                    constexpr int rates[]={0x82203,0xb6c85,0x931ca,0x763c5,0x8738c};
                    speed[i]=4*rates[rng.pick(5)];
                    hold[i]=250+rng.pick(2751);
                }
            }
        }
        if(--countdown<=0){
            countdown=1000+rng.pick(2001);
            for(int& dest:target)dest=rng.pick(ctl.level);
        }
        for(int i=0;i<2;i++){
            const int v=strength[i],goal=target[i];
            strength[i]=v-214748<goal?goal:std::max(goal,mul(v,full-214748));
            if((t&3)==3)loss[i].tick(speed[i],rng);
        }
        const int samples=ctl.span>>25;
        auto read=[&](int i){return float((int64_t(head[i].pos)*samples)>>23)/256.f;};
        auto amp=[&](int i){return float((full-mul(strength[i],loss[i].pos))/Q);};
        offset={read(0),read(1)};
        lossGain={amp(0),amp(1)};
    }
};
struct SliceMotion {
    int probability=0,depth=0,goal=0,current=0;
    double clock=0;
    bool nextInner=true;
    static SliceMotion at(int q){
        Grid<4> g(q);
        constexpr int gates[]={0,708669604,full,full,full};
        constexpr int depths[]={0,0,0,1417339208,full};
        SliceMotion result;
        result.probability=g.read(gates);result.depth=g.read(depths);
        return result;
    }
    int threshold()const{return mul(100,probability);}
    // Service the speed request with the previous depth, then update both
    // control lanes. A slice ending on this frame sees the new gate.
    void service(int q,int nominal,int random,bool inner,bool force){
        const int positive=mul(mul(2*random,depth),mul(nominal,150323855));
        goal=nominal+positive-mul(depth,mul(nominal,75161928));
        if(inner){
            const auto targets=at(q);
            probability=move(probability,targets.probability,half);
            depth=move(depth,targets.depth,half);
        }
        if(force)current=goal;
    }
    void advance(){
        if(current==goal)return;
        const int delta=std::clamp(current-goal,-524288,524287);
        current=goal+mul(delta,full-536871);
        if(std::abs(current-goal)<=4295)current=goal;
    }
    // The segment clock lives at the host sample rate. Update the control
    // recurrence in 48 kHz units to avoid changing its capture threshold.
    double serviceTime=0;
    template<class Rng> double tick(float d,int length,float scale,bool entering,bool retime,Rng& rng){
        if(entering){clock=0;serviceTime=0;nextInner=true;}
        if(retime && !entering)serviceTime=0;
        if(serviceTime<=1.e-8){
            const int count=std::max(2,int(std::round(length/double(scale))));
            const int nominal=int(float(1.f/count)*Q);
            service(word(d),nominal,int(rng.bits()),nextInner,entering||retime);
            nextInner=!nextInner;serviceTime+=960.;
        }
        serviceTime-=1./scale;
        clock+=1./scale;
        while(clock>=1.-1.e-8){advance();clock-=1.;}
        return current/double(scale);
    }
};
} // namespace drift
} }
