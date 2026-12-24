#pragma once
#include "core/bank.hpp"
#include "midi.hpp"
#include <atomic>
#include <array>
#include <cstdint>
#include <algorithm>
#include <cmath>

namespace study { struct Model; }
namespace live {
// Single writer and single reader, with ownership transferred at start/stop.
template<class T,unsigned N> class Pipe {
    std::array<T,N> data{};
    alignas(64) std::atomic<unsigned> w{0};
    alignas(64) std::atomic<unsigned> r{0};
public:
    bool put(const T& x){
        const auto a=w.load(std::memory_order_relaxed), b=(a+1)%N;
        if(b==r.load(std::memory_order_acquire))return false;
        data[a]=x;w.store(b,std::memory_order_release);return true;
    }
    bool get(T& x){
        const auto a=r.load(std::memory_order_relaxed);
        if(a==w.load(std::memory_order_acquire))return false;
        x=data[a];r.store((a+1)%N,std::memory_order_release);return true;
    }
};
static_assert(std::atomic<unsigned>::is_always_lock_free);
enum Control:int { OrderChange=128, Trails, Speed, Mask, Store, Recall, Input, Listen, Expression, Dual, Channel, Silence,
    SelectSlot, FlipKeep, FlipModule, FlipMaster, FlipTrails, FlipCapture, BankBoundary };
struct Event {
    int cc=0, value=0;
    // A drop is relative to the visible chain. Menu selections are absolute.
    unsigned ifOrderRevision=0;
    // UI saves carry only numbers across the real-time queue, never strings.
    unsigned saveToken=0, ifRecallRevision=0, selectionToken=0;
};
struct Display {
    chroma::Patch p;
    int route=0, gesture=0, loop=0, stored=-1, recalled=-1, missing=-1, error=0;
    int trim=0, listen=-12, mapping=-1, channel=0;
    unsigned changes=0, writes=0, orderRevision=1;
    // Sticky save acknowledgement survives a subsequent MIDI recall in the
    // same callback or coalesced snapshots. One named save may be outstanding.
    unsigned saveToken=0, recallRevision=1;
    int saveTarget=-1,saveError=0;
    int focus=-1; // Last successful store/recall or explicit UI selection.
    unsigned selectionAck=0;
    static_assert(chroma::programCount==128, "Two 64-bit words cover PC 0 through PC 127");
    uint64_t slots[2]={};
    bool exists(int i)const{return i>=0&&i<chroma::programCount&&((slots[i/64]>>(i%64))&1u);}
};
inline chroma::Order orderFor(int n){
    chroma::Order order{0,1,2,3};
    for(int j=0;j<n&&j<23;j++)std::next_permutation(order.begin(),order.end());
    return order;
}
inline int orderIndex(const chroma::Order& order){
    chroma::Order item{0,1,2,3};
    int n=0;
    do {if(item==order)return n; ++n;}while(std::next_permutation(item.begin(),item.end()));
    return -1;
}
inline chroma::Patch firstPatch(){
    chroma::Patch p;
    p.setCC(16,22);p.setCC(17,0);p.setCC(18,0);p.setCC(19,44);
    p.setCC(103,0);p.setCC(104,0);p.setCC(106,0);
    p.cc[65]=36;p.cc[67]=32;p.cc[68]=74;p.cc[69]=62;
    p.cc[70]=127;p.cc[71]=28;p.cc[76]=17;p.trails=true;
    return p;
}
// One in-flight request. The UI owns its storage until the event is
// consumed, then regains ownership with the corresponding snapshot.
struct BankTask {
    virtual void atBoundary(chroma::Session&, Display&) noexcept=0;
};
class Rack {
    friend struct ::study::Model; // AU reuses the queue's event handling at sample offsets.
    Pipe<Event,2048> events;
    struct Snapshot { Display display; unsigned bankAck; };
    Pipe<Snapshot,256> snapshots;
    BankTask* bankTask=nullptr;
    unsigned bankAck=0;
    Display s;
    chroma::Session session;
    float rate=0;
    chroma::routing::Slope trim,volume;
    int pulses=0;
    bool muted=false;
    static float db(float value){return value<=-60?0.f:std::pow(10.f,value/20.f);}
    void sync(){
        s.p=session.patch();
        s.route=session.captureRoute();s.gesture=session.gestureState();
        s.loop=session.captureState();s.mapping=session.expressionTarget();
    }
    void routeChanged(){
        if(++s.orderRevision==0)s.orderRevision=1;
        pulses=0; // publish the new chain at this callback boundary
    }
    void apply(Event m){
        // Ignore a stale relative adjustment even if the UI is still awaiting
        // the successful recall snapshot. Store has its own ack/error path.
        if(m.cc!=Store && m.ifRecallRevision && m.ifRecallRevision!=s.recallRevision)return;
        const int v=m.value;
        if(m.cc>=0&&m.cc<=127){
            session.setCC(m.cc,v);
            return;
        }
        switch(m.cc){
            case OrderChange:
                if(v>=0&&v<24&&(!m.ifOrderRevision||m.ifOrderRevision==s.orderRevision)){
                    if(session.setOrder(orderFor(v)))routeChanged();
                }
                break;
            case Trails:session.setTrails(v!=0);break;
            case Speed:session.setTempo(v);break;
            case Mask:session.setDualMask(v);break;
            case FlipKeep:
                if(v>=0&&v<4)session.setDualMask(session.patch().dualMask^(1u<<v));
                pulses=0;break;
            case FlipModule:
                if(v>=0&&v<4)session.setCC(103+v,session.patch().enabled(v)?0:127);
                pulses=0;break;
            case FlipMaster:session.setCC(91,session.patch().master()?0:127);pulses=0;break;
            case FlipTrails:session.setTrails(!session.patch().trails);pulses=0;break;
            case FlipCapture:session.setCC(83,session.captureRoute()?0:127);pulses=0;break;
            case BankBoundary:
                bankTask->atBoundary(session,s);
                bankAck=m.saveToken;
                pulses=0;
                break;
            case Store:
                s.stored=s.recalled=s.missing=-1;
                if(m.ifRecallRevision&&m.ifRecallRevision!=s.recallRevision)s.error=3;
                else if(session.store(v)){
                    s.slots[v/64]|=uint64_t(1)<<(v%64);
                    s.focus=s.stored=v;s.error=0;++s.writes;
                }else s.error=1;
                if(m.saveToken){
                    s.saveToken=m.saveToken;s.saveTarget=v;s.saveError=s.error;
                    pulses=0;
                }
                ++s.changes;break;
            case SelectSlot:
                if(v<0||v>=chroma::programCount)break;
                s.selectionAck=m.selectionToken;
                // Empty UI slots are valid save destinations. Order them with
                // pending stores/recalls, but leave the current sound untouched.
                if(!session.exists(v)){
                    s.focus=v;s.stored=s.recalled=s.missing=-1;s.error=0;
                    ++s.changes;pulses=0;break;
                }
                [[fallthrough]];
            case Recall:
                s.recalled=s.stored=s.missing=-1;
                if(session.recall(v)){
                    if(++s.recallRevision==0)s.recallRevision=1;
                    s.focus=s.recalled=v;s.error=0;routeChanged();
                }
                else {s.error=2;s.missing=v;pulses=0;}
                ++s.changes;break;
            case Input:s.trim=std::clamp(v,-24,18);trim.set(db(s.trim),int(rate*.01));break;
            case Listen:s.listen=std::clamp(v,-60,0);volume.set(muted?0:db(s.listen),int(rate*.01));break;
            case Expression:session.bindExpression(v);break;
            case Channel:s.channel=std::clamp(v,0,16);break;
            case Dual:session.toggleGroup();pulses=0;break;
            case Silence:{
                muted=true;
                const int n=int(rate*.005);
                if(volume.goal==0 && volume.left>n)volume.set(volume.now,0);
                volume.set(0,n);break;
            }
        }
    }
    void midiEvent(const MidiEvent& e){
        if(e.status==248){session.pulse(1,e.timeNs);return;}
        if(e.status==252){session.stop(1);return;}
        if(s.channel && (e.status&15)+1!=s.channel)return;
        if((e.status&240)==176){
            if(e.data1==11)session.expression(e.data2);
            else if(e.data1>=0&&e.data1<128)session.setCC(e.data1,e.data2);
        } else if((e.status&240)==192 && e.data1>=0&&e.data1<chroma::programCount)apply({Recall,e.data1});
    }
    void drain(){
        Event e;
        for(int i=0;i<512&&events.get(e);i++) apply(e);
        MidiEvent me;
        if(midi)for(int i=0;i<512&&midi->pop(me);i++)midiEvent(me);
    }
    static void meter(std::atomic<unsigned>& a,float x){
        unsigned now=unsigned(10000*chroma::clamp(x,0,8));
        if(now>a.load(std::memory_order_relaxed))a.store(now,std::memory_order_relaxed);
    }
public:
    Midi* midi=nullptr; // frozen while the device owns the session
    std::atomic<bool> quiet{false};
    std::atomic<unsigned> input{0},output{0},overload{0},cycles{0};
    Display view;
    unsigned receivedBankAck=0;
    bool submit(BankTask& task,unsigned token,bool running){
        bankTask=&task;
        if(!post({BankBoundary,0,0,token},running))return false;
        if(!running)receivedBankAck=bankAck;
        return true;
    }
    float sampleRate()const{return rate;}
    chroma::Session& offline(){return session;} // only after stop
    bool prepare(float fs,const chroma::Patch& p){
        if(!session.prepare(fs,p))return false;
        rate=fs;s.slots[0]=s.slots[1]=0;s.stored=s.recalled=s.focus=-1;
        s.selectionAck=0;s.saveToken=0;
        sync();view=s;
        return true;
    }
    bool changeRate(float sampleRate){
        if(!chroma::Bank::retime(session,sampleRate))return false;
        rate=sampleRate;refreshSlots();
        return true;
    }
    void refreshSlots(){
        s.slots[0]=s.slots[1]=0;
        for(int i=0;i<chroma::programCount;i++)if(session.exists(i))s.slots[i/64]|=uint64_t(1)<<(i%64);
        sync();view=s;
    }
    void beforeStart(){
        sync();view=s;muted=false;quiet.store(false);
        trim.set(db(s.trim),0);volume.set(0,0);volume.set(db(s.listen),int(rate*.045));
        pulses=0;cycles.store(0);input.store(0);output.store(0);overload.store(0);
    }
    void afterStop(){
        midi=nullptr;
        poll();Event event;while(events.get(event))apply(event);
        if(session.gestureState()==2)session.setCC(80,0);
        session.stop(1);session.clearBuffers();
        sync();view=s;receivedBankAck=bankAck;
    }
    bool post(Event e,bool running){
        if(running)return events.put(e);
        apply(e);sync();view=s;return true;
    }
    void poll(){
        Snapshot frame;
        while(snapshots.get(frame)){view=frame.display;receivedBankAck=frame.bankAck;}
    }
    static void process(void* ptr,const float* l,const float* r,float* a,float* b,unsigned n){
        auto& obj=*static_cast<Rack*>(ptr);
        obj.drain();
        float inPeak=0,outPeak=0;
        bool hit=false;
        for(unsigned i=0;i<n;i++){
            const float gain=obj.trim.next(),v=obj.volume.next();
            const float x=chroma::routing::safeSample(l[i],8)*gain;
            const float y=r?chroma::routing::safeSample(r[i],8)*gain:x;
            inPeak=std::max({inPeak,std::abs(x),std::abs(y)});
            auto processed=obj.session.tick({x,y});
            hit|=std::abs(processed.l)>=.99999f||std::abs(processed.r)>=.99999f;
            a[i]=processed.l*v;b[i]=processed.r*v;
            outPeak=std::max({outPeak,std::abs(a[i]),std::abs(b[i])});
        }
        meter(obj.input,inPeak);meter(obj.output,outPeak);
        if(hit || inPeak>=1)obj.overload.store(1,std::memory_order_relaxed);
        if(obj.pulses<=0){
            obj.sync();obj.snapshots.put({obj.s,obj.bankAck});obj.pulses=int(obj.rate/60);
        }
        obj.pulses-=int(n);
        if(obj.muted&&obj.volume.now==0)obj.quiet.store(true,std::memory_order_release);
        obj.cycles.fetch_add(1,std::memory_order_release);
    }
};
} // namespace live
