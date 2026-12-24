#pragma once
#include "common.hpp"

namespace chroma {

// One owner, one before/after pair per stereo frame. Only prepare may allocate.
// POST=0 and PRE=1 refer to the public position, opposite the firmware flag.
class Capture {
    struct Loop {
        int base=0, begin=0, end=0, cursor=0;
        bool shortLoop=false;
    };
    std::vector<Frame> memory;
    Loop play{}, outgoing{};
    int capacity=0, minimum=0, threshold=0, period=0, fade=0;
    int wanted=0, active=0, routeGain=0, recordBase=0, length=0;
    int remaining=0, rise=0;
    bool recording=false, finishPending=false, ranBefore=false;
    Frame stage1{},stage2{};
    int coefficient=0, target=0, step=0, shortK=0;

    static float shape(float p) {
        p=clamp(p,0.f,1.f);
        return p*p*(3.f-2.f*p);
    }
    static float finite(float x) {
        return std::isfinite(x)?clamp(x,-1.f,1.f):0.f;
    }
    static Frame limited(Frame x) { return {finite(x.l),finite(x.r)}; }
    static Frame tiny(Frame x) {
        return {std::abs(x.l)<1.e-24f?0.f:x.l,std::abs(x.r)<1.e-24f?0.f:x.r};
    }
    int index(int base,int offset) const {
        const int p=base+offset;
        return p>=capacity?p-capacity:p;
    }
    void stop() {
        play={}; outgoing={}; length=recordBase=remaining=rise=0;
        recording=finishPending=false;
        stage1={}; stage2={}; coefficient=target=step=0;
        active=wanted; routeGain=fade;
    }
    void start() {
        if(recording) {finishPending=false; return;}
        recordBase=0;
        if(play.end>0) {
            outgoing=play;
            remaining=fade;
            // The outgoing head has only fade more reads. A short loop lives
            // beyond its own long prefix. In a long loop protect the first
            // two fade spans whenever the old head is near either boundary.
            const bool nearWrap=play.cursor<fade || play.cursor+fade>play.end;
            recordBase=index(play.base,nearWrap?2*fade:0);
        }
        play={};
        recording=true; length=0; finishPending=false;
    }
    void finish() {
        if(!recording) return;
        if(length<minimum) { finishPending=true; return; }
        recording=finishPending=false;
        const bool shortLoop=length<threshold;
        const int begin=shortLoop?length-period:0;
        play={recordBase,begin,length,begin,shortLoop};
        rise=0;
        const int code=shortLoop?shortK:2147483647;
        if(code!=target) {
            target=code;
            step=std::max(1,std::abs(target-coefficient)/256);
        }
    }
    Frame read(Loop& h) {
        Frame y=memory[index(h.base,h.cursor)];
        if(h.shortLoop && h.cursor>=h.end-fade) {
            // Blend toward the samples preceding the loop start, so that
            // the next sample follows the bridge without shortening the loop.
            const int p=h.cursor-(h.end-fade);
            const Frame prefix=memory[index(h.base,h.begin-fade+p)];
            y=y+(prefix-y)*shape(float(p+1)/fade);
        }
        if(++h.cursor>=h.end) h.cursor=h.begin;
        return y;
    }
    Frame filter(Frame wet) {
        if(coefficient<target) coefficient+=std::min(step,target-coefficient);
        if(coefficient>target) coefficient-=std::min(step,coefficient-target);
        const float k=coefficient*(1.f/2147483648.f);
        stage1=tiny(stage1+(wet-stage1)*k);
        stage2=tiny(stage2+(stage1-stage2)*k);
        return stage2;
    }
    Frame service(Frame x) {
        if(memory.empty()) return x;
        Frame wet{};
        const bool hasReturn=remaining>0 || play.end>0;
        if(remaining>0) {
            if(rise<fade)++rise;
            wet=read(outgoing)*(shape(float(remaining)/fade)*shape(float(rise)/fade));
            if(--remaining==0)outgoing={};
        }
        if(play.end>0) {
            if(rise<fade)++rise;
            wet=wet+read(play)*shape(float(rise)/fade);
        }
        if(recording) {
            memory[index(recordBase,length)]=limited(x);
            ++length;
            if(length==capacity || (finishPending && length>=minimum)) finish();
        }
        if(hasReturn) wet=filter(wet);
        else stage1=stage2={};
        const float g=shape(float(routeGain)/fade);
        if(active!=wanted) {
            if(routeGain>0)--routeGain;
            if(routeGain==0)active=wanted;
        } else if(routeGain<fade) ++routeGain;
        return hasReturn?limited(x+wet*g):x;
    }
public:
    void prepare(float sampleRate) {
        const float rate=clamp(sampleRate,8000.f,192000.f);
        auto scale=[rate](int n){return int(std::round(n*double(rate)/48000.));};
        capacity=int(std::round(30.*rate));
        minimum=scale(16016); threshold=scale(28000);
        period=scale(8000); fade=scale(400);
        const double l=double(0x318c7540)/2147483648.;
        shortK=int((1.-std::pow(1.-l,48000./rate))*2147483648.);
        memory.assign(capacity,Frame{});
        reset();
    }
    void reset() {
        wanted=0; ranBefore=false;
        stop();
    }
    bool setCC(int cc,int value) {
        if(value<0 || value>127 || (cc!=82 && cc!=83)) return false;
        if(cc==83) {
            wanted=value>=64?1:0;
            if(!recording && !play.end && !remaining) {
                active=wanted; routeGain=fade;
            }
        } else if(value<=43) stop();
        else if(value<=87) finish();
        else start();
        return true;
    }
    int state() const { return recording ? 2 : (play.end>0 ? 1 : 0); }
    int route() const { return wanted; }
    Frame before(Frame x) {
        ranBefore=active==1;
        return ranBefore?service(x):x;
    }
    Frame after(Frame x) {
        const bool skip=ranBefore;
        ranBefore=false;
        return skip?x:service(x);
    }
};
} // namespace chroma
