#pragma once
#include "engine.hpp"

namespace chroma {

// R480. One grid cell per 1/24 beat. Whole-value semantics allow a host
// preset to own an independent copy, including the current loop phases.
class Gesture {
    friend class Bank;
    static constexpr int capacity=2048;
    struct Track {
        std::uint8_t values[2][capacity]{};
        int bank=0,length=0,staged=0,origin=0;
        double phase=0;
        int manual=-1;
        bool moved=false;
        void clearDraft() {
            staged=origin=0;
            manual=-1;
            moved=false;
        }
        void erase() {
            clearDraft();
            bank=length=0;
            phase=0;
        }
        bool changed() const {
            const auto& take=values[1-bank];
            return staged>1 && std::abs(int(take[staged-1])-int(take[0]))>5;
        }
        void record(int grid,int fallback) {
            // Last manual value in a cell wins. Only finalized cells can
            // mark the take as moved. Unwritten cells never enter playback.
            if(!staged) origin=grid;
            const int j=grid-origin;
            if(j>=staged) moved=moved || changed();
            values[1-bank][j]=std::uint8_t(manual<0?fallback:manual);
            staged=j+1;
        }
        void commit() {
            if(manual>=0 && (moved || changed())) {
                bank=1-bank;
                length=staged;
                phase=0;
            }
            clearDraft();
        }
    };
    Track tracks[8]{};
    double cell=48000.*60.,time=0;
    bool recording=false;
    void finish() {
        for(auto& t:tracks) t.commit();
        recording=false;
        time=0;
    }
    static bool validTempo(float bpm) {
        return bpm==0.f || (bpm>=20.f && bpm<=400.f);
    }
public:
    void prepare(float sampleRate) {
        cell=60.*((sampleRate>=8000.f && sampleRate<=384000.f)?sampleRate:48000.f);
        reset();
    }
    void reset() {
        for(auto& t:tracks) t.erase();
        recording=false;
        time=0;
    }
    // Replace the edit buffer with a single, precomputed controller loop.
    // Use the current sample clock. No work or storage scales with sample rate.
    void loadLoop(int cc,const std::uint8_t* values,int length){
        reset();
        if(!values||cc<64||cc>71||length<1||length>capacity)return;
        auto& t=tracks[cc-64];
        for(int i=0;i<length;++i)t.values[0][i]=std::min<int>(127,values[i]);
        t.length=length;
    }
    bool isRecording() const { return recording; }
    bool hasTracks() const {
        for(const auto& t:tracks) if(t.length>0)return true;
        return false;
    }

    // Pass only external control messages here. The host also sends primary
    // controls to Engine, so a live turn is effective before the next tick.
    bool setCC(int cc,int value,float bpm) {
        if(value<0 || value>127 || !validTempo(bpm)) return false;
        if(cc==81) {
            reset();
            return true;
        }
        if(cc==80) {
            if(value>=64 && !recording) {
                for(auto& t:tracks)t.clearDraft();
                recording=true;
                time=0;
            } else if(value<64 && recording) finish();
            return true;
        }
        if(cc<64 || cc>71) return false;
        Track& t=tracks[cc-64];
        if(recording) t.manual=value;
        else t.erase();
        return true;
    }

    // Call once per frame before Engine::tick. The phase unit is BPM*24
    // per sample and a grid cell spans 60*sampleRate, so integer tempo
    // boundaries stay exact and changing BPM does not reset the phase.
    void tick(Engine& engine,float bpm) {
        const double step=(validTempo(bpm) && bpm>0.f?double(bpm):120.)*24.;
        const int grid=std::min(capacity-1,int(time/cell));
        for(int i=0;i<8;++i) {
            Track& t=tracks[i];
            const int cc=i+64;
            const bool writing=recording && t.manual>=0;
            const int old=engine.patch().cc[cc];
            if(recording && (writing || !t.length)) t.record(grid,old);
            if(!t.length) continue;
            if(!writing) {
                const int next=t.values[t.bank][std::min(t.length-1,int(t.phase/cell))];
                if(old!=next) engine.setCC(cc,next);
            }
            t.phase+=step;
            const double loop=cell*t.length;
            if(t.phase>=loop)t.phase-=loop;
        }
        if(recording) {
            time+=step;
            if(time>=capacity*cell)finish();
        }
    }
};
} // namespace chroma
