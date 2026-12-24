#pragma once
#include "engine.hpp"
#include "clock_sync.hpp"
#include "gesture.hpp"
#include "capture.hpp"

namespace study { struct Archive; }
namespace chroma {
inline constexpr int programCount=128; // MIDI 1.0 Program Change data byte.
// Optional controller layer. Fixed-size PC bank is allocated at prepare time.
// All events must be issued by one owner between samples, not concurrently.
class Session {
    friend class Bank;
    friend struct ::study::Archive; // AU project-state adapter, never active in the standalone.
    struct Saved {
        Patch patch;
        Gesture gesture;
        int expression=-1;
        int route=0;
        bool present=false;
    };
    Engine fx;
    ClockSync clock;
    Capture capture;
    Gesture gesture;
    std::vector<Saved> bank;
    int mapping=-1;
    Frame lastPre{},lastPost{},holdPre{},holdPost{};
    int stopFrames=0,stopLeft=0;
    void sync(){
        float b=clock.bpm();
        if(b!=fx.patch().bpm)fx.setTempo(b);
    }
public:
    bool prepare(float rate,const Patch& patch=Patch{}){
        if(!fx.prepare(rate,patch))return false;
        capture.prepare(rate);gesture.prepare(rate);clock.prepare(rate);
        clock.setInternal(patch.bpm);
        mapping=-1;bank.clear();bank.resize(programCount);
        lastPre=lastPost=holdPre=holdPost={};
        stopFrames=int(std::lround(rate*.005));stopLeft=0;
        return true;
    }
    const Patch& patch() const{return fx.patch();}
    int captureRoute() const{return capture.route();}
    int gestureState() const {return gesture.isRecording()?2:(gesture.hasTracks()?1:0);}
    int captureState() const {return capture.state();}
    // Offline only. Keep the selected capture route, patch, bank and Gesture.
    void clearBuffers() {
        clock.resetTap();
        int r=capture.route();
        capture.reset();capture.setCC(83,r?127:0);
        fx.hardReset();
        lastPre=lastPost=holdPre=holdPost={};
        stopLeft=0;
    }
    void setTrails(bool on){fx.setTrails(on);}
    bool setOrder(Order requested){return fx.setOrder(requested);}
    bool setDualMask(unsigned keep){
        if(keep>15)return false;
        Patch p=patch();
        p.dualMask=keep==15?0:keep;
        // A selection is a temporary overlay. Do not write module power CCs.
        // Reconcile it now, so adding a previously muted module works live.
        if(p.dualBits)p.dualBits=p.dualMask?(15u^p.dualMask):0;
        return fx.apply(p);
    }
    void toggleGroup(){
        if(patch().master()&&!patch().dualBits){setCC(92,32);return;}
        // Old saved patches can have suppressed bits inside the keep mask.
        // Explicit UI Restore clears those too. Raw CC92 semantics are unchanged.
        Patch p=patch();
        p.setCC(92,127);p.dualBits=0;
        fx.apply(p);
    }
    bool setTempo(float bpm){
        if(bpm!=0 && !(bpm>=20 && bpm<=400))return false;
        if(clock.internal()!=bpm)clock.setInternal(bpm);
        sync();return true;
    }
    void source(int mode){clock.source(mode);sync();}
    void pulse(int port,std::uint64_t timeNs=0){clock.pulse(port,timeNs);sync();}
    void stop(int port){clock.stop(port);sync();}
    bool bindExpression(int target){
        if(target!=-1 && (target<64||target>71))return false;
        mapping=target;return true;
    }
    int expressionTarget()const{return mapping;}
    bool expression(int value){return mapping>=0 && setCC(mapping,value);}
    bool setCC(int cc,int value){
        if(value<0||value>127)return false;
        // Capture invalidates the loop immediately. Slew only its last
        // contribution at the old insertion point; never reread a cleared loop.
        if(cc==82 && value<=43 && !stopLeft){
            holdPre=lastPre;holdPost=lastPost;
            stopLeft=stopFrames;
        }
        if(cc==82||cc==83)return capture.setCC(cc,value);
        if(cc==93){clock.tap();sync();return true;}
        if(cc==80||cc==81)return gesture.setCC(cc,value,clock.bpm());
        if(cc>=64&&cc<=71)gesture.setCC(cc,value,clock.bpm());
        return fx.setCC(cc,value);
    }
    bool exists(int pc)const{return pc>=0 && pc<int(bank.size()) && bank[pc].present;}
    bool store(int pc){
        if(pc<0||pc>=int(bank.size())||gesture.isRecording())return false;
        Saved& s=bank[pc];s.patch=patch();
        s.patch.bpm=clock.internal();
        s.gesture=gesture;s.expression=mapping;s.route=capture.route();
        s.present=true;
        return true;
    }
private:
    bool recallPatch(Patch p){
        if(!p.valid())return false;
        // Master bypass and trails are session settings. Never copy sample
        // buffers into a program. An existing live loop retains its content.
        p.cc[91]=patch().cc[91];p.trails=patch().trails;
        clock.setInternal(p.bpm);p.bpm=clock.bpm();
        return fx.apply(p);
    }
public:
    bool recallSound(const Patch& p,int cc,const std::uint8_t* values,int length){
        if(!recallPatch(p))return false;
        gesture.loadLoop(cc,values,length);
        mapping=-1;
        return capture.setCC(83,0);
    }
    bool recall(int pc){
        if(!exists(pc))return false;
        const Saved& s=bank[pc];
        if(!recallPatch(s.patch))return false;
        gesture=s.gesture;mapping=s.expression;
        return capture.setCC(83,s.route?127:0);
    }
    Frame tick(Frame x){
        sync();
        gesture.tick(fx,clock.bpm());
        const float a=stopLeft?float(--stopLeft)/stopFrames:0.f;
        const float gain=a*a*(3.f-2.f*a);
        x=routing::safe(x,1);
        Frame pre=capture.before(x);lastPre=pre-x;
        Frame out=fx.tick(pre+holdPre*gain);
        Frame post=capture.after(out);lastPost=post-out;
        Frame result=routing::safe(post+holdPost*gain,1);
        clock.tick();
        return result;
    }
    void process(const float* left,const float* right,float* outL,float* outR,std::size_t frames){
        assert((left&&outL&&outR)||frames==0);
        for(std::size_t i=0;i<frames;i++){
            auto y=tick({left[i],right?right[i]:left[i]});
            outL[i]=y.l;outR[i]=y.r;
        }
    }
};
} // namespace chroma
