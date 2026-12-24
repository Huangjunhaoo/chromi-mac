#include "midi.hpp"
#include <CoreMIDI/CoreMIDI.h>
#include <mach/mach_time.h>
#include <mutex>
#include <thread>

namespace live {
namespace midi_detail {
std::uint64_t packetTimeNs(std::uint64_t ticks,std::uint32_t numer,std::uint32_t denom){
    if(!ticks || !numer || !denom)return 0;
    const auto ns=static_cast<__uint128_t>(ticks)*numer/denom;
    return ns>UINT64_MAX?0:std::uint64_t(ns);
}
Inbox::Inbox(){
    for(unsigned i=0;i<capacity;++i)cells[i].serial.store(i,std::memory_order_relaxed);
}

void Inbox::put(MidiEvent e){
    auto n=head.load(std::memory_order_relaxed);
    for(unsigned attempt=0;attempt<16;++attempt){
        Cell& cell=cells[n%capacity];
        if(cell.serial.load(std::memory_order_acquire)!=n){
            const auto next=head.load(std::memory_order_relaxed);
            if(n==next)break;
            n=next;
            continue;
        }
        if(!head.compare_exchange_strong(n,n+1,std::memory_order_relaxed))continue;
        cell.event=e;
        cell.serial.store(n+1,std::memory_order_release);
        return;
    }
    lost.fetch_add(1,std::memory_order_relaxed);
}

bool Inbox::pop(MidiEvent& e){
    auto n=tail.load(std::memory_order_relaxed);
    Cell& cell=cells[n%capacity];
    if(cell.serial.load(std::memory_order_acquire)!=n+1)return false;
    if(!tail.compare_exchange_strong(n,n+1,std::memory_order_relaxed))return false;
    e=cell.event;
    cell.serial.store(n+capacity,std::memory_order_release);
    return true;
}

void Inbox::discardAfterClose(){
    // All producers are closed. A concurrent consumer can win a reservation,
    // in which case pop returns false although later items remain.
    MidiEvent discarded{};
    while(tail.load(std::memory_order_relaxed)!=head.load(std::memory_order_acquire))
        pop(discarded);
}

// MIDI 1.0 inside Universal MIDI Packets. Unknown or unsupported message
// bodies must not be reinterpreted as embedded controller messages.
void Inbox::receive(const std::uint32_t* words,unsigned count,std::uint64_t timeNs){
    static constexpr unsigned length[16]={1,1,1,2,2,4,1,1,2,2,2,3,3,4,4,4};
    while(count){
        const auto w=*words;
        const unsigned type=w>>28, size=length[type];
        if(count<size)return;
        const int s=(w>>16)&255, a=(w>>8)&255, b=w&255;
        if(type==1 && (s==0xf8 || s==0xfc) && !a && !b)put({s,0,0,timeNs});
        if(type==2 && a<128){
            if((s&0xf0)==0xb0 && b<128)put({s,a,b,timeNs});
            if((s&0xf0)==0xc0 && !b)put({s,a,0,timeNs});
        }
        words+=size;count-=size;
    }
}

void Gate::receive(const std::uint32_t* words,unsigned count,std::uint64_t timeNs){
    if(state.load(std::memory_order_acquire)&closed)return;
    const auto old=state.fetch_add(1,std::memory_order_acq_rel);
    if(!(old&closed))queue->receive(words,count,timeNs);
    state.fetch_sub(1,std::memory_order_release);
}

void Gate::close(){
    state.fetch_or(closed,std::memory_order_acq_rel);
    while(state.load(std::memory_order_acquire)!=closed)std::this_thread::yield();
}
} // namespace midi_detail

struct Midi::Impl {
    std::shared_ptr<midi_detail::Inbox> queue=std::make_shared<midi_detail::Inbox>();
    std::shared_ptr<midi_detail::Gate> gate;
    std::mutex control;
    MIDIClientRef client=0;
    MIDIEndpointRef endpoint=0;
    void close(){
        if(gate)gate->close();
        if(endpoint)MIDIEndpointDispose(endpoint);
        if(client)MIDIClientDispose(client);
        endpoint=0;client=0;
        gate.reset();
        queue->discardAfterClose();
    }
};
Midi::Midi():impl(std::make_unique<Impl>()){}
Midi::~Midi(){stop();}
unsigned Midi::dropped()const{return impl->queue->dropped();}
bool Midi::pop(MidiEvent& e){return impl->queue->pop(e);}
void Midi::stop(){
    std::lock_guard<std::mutex> guard(impl->control);
    impl->close();
}
bool Midi::start(std::string& error){
    std::lock_guard<std::mutex> guard(impl->control);
    error.clear();
    if(impl->endpoint)return true;
    // Cache the host tick scale on the control thread. If unavailable,
    // leave timestamps at zero for the existing audio-frame clock.
    mach_timebase_info_data_t base{};
    if(mach_timebase_info(&base)!=KERN_SUCCESS)base={};
    const auto gate=std::make_shared<midi_detail::Gate>(impl->queue);
    impl->gate=gate;
    OSStatus rc=MIDIClientCreate(CFSTR("Chromi"),nullptr,nullptr,&impl->client);
    if(rc==noErr){
        rc=MIDIDestinationCreateWithProtocol(impl->client,CFSTR("Chromi"),
            kMIDIProtocol_1_0,&impl->endpoint,
            ^(const MIDIEventList* list,void*){
                if(!list || list->protocol!=kMIDIProtocol_1_0 || !list->numPackets)return;
                const auto* p=&list->packet[0];
                for(UInt32 i=0;i<list->numPackets;++i){
                    const auto ns=midi_detail::packetTimeNs(p->timeStamp,base.numer,base.denom);
                    gate->receive(p->words,p->wordCount,ns);
                    if(i+1<list->numPackets)p=MIDIEventPacketNext(p);
                }
            });
    }
    if(rc!=noErr){
        impl->close();
        error="CoreMIDI OSStatus "+std::to_string(rc);
        return false;
    }
    return true;
}
} // namespace live
