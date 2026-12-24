// Offline control tests. No AU registration, file library, editor or device.
#import <Foundation/Foundation.h>
#include "../Processor.hpp"
#include <cstdio>
#include <stdexcept>

namespace {
using namespace study;
#define CHECK(x) do { if(!(x))throw std::runtime_error(#x); } while(false)

struct Rig {
    std::unique_ptr<Processor> p=std::make_unique<Processor>(true);
    float silent[2048]{},left[2048]{},right[2048]{};
    Rig(){p->prepare(48000);}
    Snapshot read(){
        Snapshot s{};p->get(s);return s;
    }
    bool block(unsigned frames=64,double bpm=0){
        CHECK(frames && frames<=std::size(silent));
        return p->process(silent,silent,left,right,frames,false,bpm);
    }
    void pulseTrain(double host){
        // At 48 kHz, one pulse every 1000 frames is 120 BPM. The first
        // pulse establishes the anchor, followed by 24 intervals.
        for(int i=0;i<25;i++){
            CHECK(p->midi(0xf8,0,0,0));
            CHECK(!block(1000,host));
        }
    }
    void store(int pc,int amount){
        CHECK(p->set(69,amount,0));
        Command c{};c.event={live::Store,pc};
        CHECK(p->command(c));
    }
};

void clockPriority(bool startWithClock){
    Rig t;
    if(startWithClock){
        t.pulseTrain(0);
        CHECK(t.read().view.p.bpm==120);
    }
    CHECK(t.p->set(kFollow,1,0));
    CHECK(!t.block(64,93.5));
    CHECK(t.read().follow && t.read().view.p.bpm==93.5);
    t.pulseTrain(93.5);
    CHECK(t.read().view.p.bpm==93.5);
    CHECK(!t.block(64,111) && t.read().view.p.bpm==111);
    CHECK(t.p->set(kFollow,0,0));
    t.pulseTrain(0);
    CHECK(!t.read().follow && t.read().view.p.bpm==120);
}

void recordingRateChange(){
    Rig t;
    CHECK(t.p->set(kTempo,120,0));
    CHECK(t.p->midi(0xb0,80,127,0));
    CHECK(t.p->midi(0xb0,69,15,0));
    CHECK(!t.block(1000));
    CHECK(t.p->midi(0xb0,69,84,0));
    CHECK(!t.block(1000));
    CHECK(t.read().view.gesture==2 && t.p->parameter(69)==84);
    // Simulate Cleanup then Initialize at a different rate, without CC80 off.
    t.p->reset();
    t.p->prepare(96000);
    CHECK(t.read().rate==96000 && t.read().view.gesture==1);
    // The two recorded steps must survive at twice their frame length.
    CHECK(!t.block(2000) && t.p->parameter(69)==15);
    CHECK(!t.block(2000) && t.p->parameter(69)==84);
    CHECK(!t.block(1) && t.p->parameter(69)==15);
}

void programRefresh(bool pollPanel){
    Rig t;
    t.store(12,17);t.store(127,93);
    CHECK(t.p->parameter(kProgram)==127 && t.p->parameter(69)==93);
    CHECK(t.p->set(kProgram,12,0));
    if(pollPanel){
        CHECK(t.read().view.focus==12);
        CHECK(t.read().view.p.cc[69]==17);
    }
    // The AU wrapper uses this return value to refresh linked host controls.
    const bool notify=t.block();
    CHECK(t.p->parameter(kProgram)==12 && t.p->parameter(69)==17);
    CHECK(notify);
    CHECK(!t.block() && !t.block());
}

void emptyPrograms(){
    Rig t;
    t.store(12,37);
    const auto before=t.read().view.recallRevision;
    CHECK(t.p->set(kProgram,45,0));
    CHECK(!t.block() && t.read().view.focus==45);
    CHECK(t.p->set(kProgram,46,0));
    CHECK(t.read().view.focus==46 && !t.block());
    CHECK(t.p->midi(0xc0,79,0,13));
    CHECK(!t.block() && !t.block());
    const auto s=t.read();
    CHECK(s.view.focus==46 && s.view.recallRevision==before && s.view.p.cc[69]==37);
    CHECK(t.p->midi(0xc0,12,0,13));
    CHECK(t.block() && t.read().view.focus==12 && !t.block());
}
}

int main(){
    @autoreleasepool {
        int passed=0,failed=0;
        auto run=[&](const char* name,auto test){
            try {test();++passed;}
            catch(const std::exception& e){
                std::fprintf(stderr,"FAIL %s: %s\n",name,e.what());++failed;
            }
        };
        run("SYNC rejects competing MIDI clock",[]{clockPriority(false);});
        run("SYNC takes over active MIDI clock",[]{clockPriority(true);});
        run("CC80 recording across sample rate change",recordingRateChange);
        run("Program at offset zero, panel polled",[]{programRefresh(true);});
        run("Program at offset zero, no panel",[]{programRefresh(false);});
        run("empty slots and MIDI PC notification",emptyPrograms);
        std::printf("{\"status\":\"%s\",\"passed\":%d,\"failed\":%d}\n",failed?"FAIL":"PASS",passed,failed);
        return failed?1:0;
    }
}
