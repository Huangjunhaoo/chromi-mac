#pragma once
#include "Controls.hpp"
#include "State.hpp"
#include <mach/mach_time.h>
#include <thread>
#include <mutex>

namespace study {
using Bytes=std::vector<std::uint8_t>;
struct Model {
    live::Rack rack;
    Snapshot panel{};
    explicit Model(double fs,bool midi){
        if(!rack.prepare(float(fs),live::firstPatch()))throw std::invalid_argument("sample rate");
        panel.rate=fs;panel.midi=midi;
    }
    chroma::Session& sound(){return rack.session;}
    live::Display& display(){return rack.s;}
    void sync(){rack.sync();panel.view=rack.s;}
    void midi(const live::MidiEvent& e){rack.midiEvent(e);}
    void handle(live::Event e){
        if(e.cc==kFollow){panel.follow=e.value!=0;return;}
        rack.apply(e);
    }
    bool editable(const Command& cmd)const noexcept{
        const auto& e=cmd.event;
        if(e.value<0||e.value>=chroma::programCount)return false;
        // Check the display directly: a just-flushed host parameter can
        // already have changed the selection before panel publication.
        if(e.ifRecallRevision&&e.ifRecallRevision!=rack.s.recallRevision)return false;
        return !cmd.expectedEpoch ||
            (cmd.expectedEpoch==panel.epoch && cmd.expectedEditRevision==panel.editRevision &&
             cmd.expectedRecall==rack.s.recallRevision && cmd.expectedFocus==rack.s.focus);
    }
    bool command(const Command& cmd){
        const auto& e=cmd.event;
        if(e.cc==live::Store||e.cc==kRename){
            if(!editable(cmd))return false;
            if(e.cc==live::Store){
                rack.apply(e);
                if(rack.s.error)return false;
            }else if(!sound().exists(e.value))return false;
            std::memcpy(panel.names[e.value],cmd.name,sizeof cmd.name);
            ++panel.editRevision;
        }else handle(e);
        return true;
    }
    void reset(){
        sound().stop(1);
        sound().clearBuffers();
        panel.peakIn=panel.peakOut=0;
    }
    void refresh(){rack.refreshSlots();sync();}
    void setRate(double rate){
        // Finish a take at the old rate before scaling its playback phase.
        if(sound().gestureState()==2)sound().setCC(80,0);
        if(!rack.changeRate(float(rate)))throw std::invalid_argument("sample rate");
        panel.rate=rate;
    }
    void restoreNames(const chroma::Bank::Names& src){
        for(int i=0;i<chroma::programCount;++i)
            std::memcpy(panel.names[i],src[i].c_str(),src[i].size()+1);
    }
};
// A producer reserves one cell per timestamped message. Sequence numbers stop
// an old generation from passing through a project restore or transport reset.
struct Packet {unsigned offset=0,epoch=0; int key=0,arg=0,status=0;};
class Inbox {
    static constexpr unsigned capacity=2048;
    struct Cell {std::atomic<unsigned> turn{};Packet message;};
    std::array<Cell,capacity> ring{};
    std::atomic<unsigned> write{0};
    unsigned read=0;
public:
    Inbox(){for(unsigned i=0;i<capacity;i++)ring[i].turn.store(i);}
    bool put(Packet p)noexcept{
        unsigned w=write.load(std::memory_order_relaxed);
        for(int i=0;i<16;i++){
            auto& c=ring[w%capacity];
            if(c.turn.load(std::memory_order_acquire)!=w){
                unsigned next=write.load(std::memory_order_relaxed);
                if(next==w)return false;
                w=next;continue;
            }
            if(write.compare_exchange_weak(w,w+1,std::memory_order_relaxed)){
                c.message=p;c.turn.store(w+1,std::memory_order_release);return true;
            }
        }
        return false;
    }
    // The sole consumer frees only fully published packets from earlier
    // generations. A producer that already saw the new epoch keeps its slot.
    void discardBefore(unsigned epoch) noexcept {
        for(unsigned i=0;i<capacity;++i){
            auto& c=ring[read%capacity];
            if(c.turn.load(std::memory_order_acquire)!=read+1 ||
               std::int32_t(c.message.epoch-epoch)>=0)break;
            c.turn.store(read+capacity,std::memory_order_release);++read;
        }
    }
    bool pop(Packet& p,unsigned epoch)noexcept{
        auto& c=ring[read%capacity];
        if(c.turn.load(std::memory_order_acquire)!=read+1)return false;
        // Do not consume events submitted after a concurrent reset.
        if(std::int32_t(c.message.epoch-epoch)>0)return false;
        p=c.message;c.turn.store(read+capacity,std::memory_order_release);++read;
        return true;
    }
};
class Processor {
    friend class Library;
    // Only accessed with the library mutex, never by the renderer.
    Bytes legacy;
    static bool overlay(chroma::Session& dest,chroma::Bank::Names& names,
                        Snapshot& panel,const Bytes& shared){
        if(shared.empty()){
            for(int pc=0;pc<chroma::programCount;++pc)if(dest.exists(pc))
                panel.legacySlots[pc/64]|=std::uint64_t(1)<<(pc%64);
            return true;
        }
        auto other=Archive::blank(float(panel.rate));
        chroma::Bank::Names otherNames{};
        if(!chroma::Bank::decodeNamed(*other,otherNames,shared))return false;
        Archive::merge(dest,names,*other,otherNames,panel);
        return true;
    }
    static void copyLabels(Snapshot& to,const Snapshot& from)noexcept{
        std::memcpy(to.names,from.names,sizeof to.names);
        std::memcpy(to.globalSlots,from.globalSlots,sizeof to.globalSlots);
        std::memcpy(to.legacySlots,from.legacySlots,sizeof to.legacySlots);
        to.libraryUnavailable=from.libraryUnavailable;
    }
    std::unique_ptr<Model> model;
    struct Automation {std::atomic<int> current{0},pending{-1};};
    Automation controls[192];
    Inbox inbox;
    std::atomic<unsigned> generation{1};
    unsigned activeGeneration=1;
    bool hostRecallPending=false;
    static constexpr int maxEvents=2048;
    Packet timeline[maxEvents]{};
    int count=0;
    std::atomic_flag writer=ATOMIC_FLAG_INIT,screen=ATOMIC_FLAG_INIT;
    std::mutex control;
    Snapshot preview{};
    std::atomic<bool> dirty{false},previewStale{false};
    std::atomic<uint64_t> lastRender{0};
    uint64_t idleTime=0;
    struct Request {void* object;void (*call)(void*);};
    std::atomic<Request*> request{nullptr};
    void accept()noexcept{
        if(auto* task=request.load(std::memory_order_acquire)){
            task->call(task->object);
            request.store(nullptr,std::memory_order_release);
        }
    }
    // Only the non-real-time owner waits. During playback the renderer
    // accepts a short prepared command at a block boundary. Decoding,
    // text conversion and deletion always stay on the calling thread.
    template<class F> void boundary(F fn){
        std::lock_guard<std::mutex> guard(control);
        Request task{&fn,[](void* f){(*static_cast<F*>(f))();}};
        request.store(&task,std::memory_order_release);
        while(request.load(std::memory_order_acquire)){
            auto last=lastRender.load(std::memory_order_relaxed);
            if((!last||mach_absolute_time()-last>idleTime)&&!writer.test_and_set(std::memory_order_acquire)){
                accept();
                writer.clear(std::memory_order_release);
                break;
            }
            std::this_thread::sleep_for(std::chrono::microseconds(70));
        }
    }
    void publish()noexcept{
        model->sync();
        const auto& s=model->panel;
        for(const auto& spec:parameters)
            controls[spec.id].current.store(value(spec.id,s.view,s.follow),std::memory_order_relaxed);
        if(!screen.test_and_set(std::memory_order_acquire)){
            preview=s;
            previewStale.store(false,std::memory_order_release);
            screen.clear(std::memory_order_release);
        }else previewStale.store(true,std::memory_order_release);
    }
    void flush()noexcept{
        if(!dirty.exchange(false,std::memory_order_acq_rel))return;
        const auto before=model->display().recallRevision;
        for(const auto& spec:parameters){
            int n=controls[spec.id].pending.exchange(-1,std::memory_order_acquire);
            if(n>=0)model->handle(eventFor(spec.id,n));
        }
        // A panel read can flush a host Program change before the next render.
        hostRecallPending|=model->display().recallRevision!=before;
    }
    void clearEvents(){
        activeGeneration=++generation;count=0;hostRecallPending=false;
        inbox.discardBefore(activeGeneration);
        for(const auto& spec:parameters)controls[spec.id].pending.store(-1,std::memory_order_release);
    }
    void events(){
        Packet p;
        const unsigned epoch=activeGeneration;
        for(int i=0;i<maxEvents&&count<maxEvents&&inbox.pop(p,epoch);i++){
            if(p.epoch!=epoch)continue;
            int j=count++;
            while(j&&timeline[j-1].offset>p.offset){
                timeline[j]=timeline[j-1];--j;
            }
            timeline[j]=p;
        }
    }
public:
    explicit Processor(bool midi):model(std::make_unique<Model>(48000,midi)){
        mach_timebase_info_data_t base{};
        mach_timebase_info(&base);
        idleTime=uint64_t(55000000)*base.denom/std::max(1u,base.numer);
        publish();
    }
    int parameter(unsigned id)const noexcept{
        const auto& a=controls[id];
        int pending=a.pending.load(std::memory_order_acquire);
        return pending>=0?pending:a.current.load(std::memory_order_relaxed);
    }
    bool set(int id,int n,unsigned offset)noexcept{
        if(offset)return inbox.put({offset,generation.load(),id,n,0});
        controls[id].pending.store(n,std::memory_order_release);
        dirty.store(true,std::memory_order_release);return true;
    }
    bool midi(unsigned status,unsigned a,unsigned b,unsigned offset)noexcept{
        // A legacy preset can still contain a pedal target. Leave its archive
        // intact, but let the host alone map CC11 to AU parameters.
        if((status&0xf0u)==0xb0u && a==11)return true;
        return inbox.put({offset,generation.load(),int(a),int(b),int(status)});
    }
    void prepare(double fs){
        // AUInitialize runs with processing detached.
        flush();
        if(fs!=model->panel.rate)model->setRate(fs);
        reset();
    }
    void reset(){
        // Rotate on request, even when a block already owns the writer.
        ++generation;
        if(writer.test_and_set(std::memory_order_acquire))return;
        activeGeneration=generation.load(std::memory_order_acquire);count=0;
        inbox.discardBefore(activeGeneration);
        flush();model->reset();publish();
        lastRender.store(0);writer.clear(std::memory_order_release);
    }
    void get(Snapshot& out){
        // The last update may come from the file watcher while the host
        // is suspended. Retry a skipped publication on a non-render reader.
        if(dirty.load(std::memory_order_acquire)||previewStale.load(std::memory_order_acquire))
            boundary([&]{flush();publish();});
        while(screen.test_and_set(std::memory_order_acquire))std::this_thread::yield();
        out=preview;
        screen.clear(std::memory_order_release);
    }
    static bool validLabel(const Command& cmd){
        const auto n=strnlen(cmd.name,sizeof cmd.name);
        if(n>chroma::Bank::maxNameBytes)return false;
        NSString* name=[[NSString alloc] initWithBytes:cmd.name length:n encoding:NSUTF8StringEncoding];
        if(!name)return false;
        for(NSUInteger i=0;i<name.length;i++){
            const unichar c=[name characterAtIndex:i];
            if(c<32||(c>=127&&c<=159)||c==0x2028||c==0x2029)return false;
        }
        return true;
    }
    bool command(const Command& cmd){
        int cc=cmd.event.cc;
        if(cc==live::Expression)return false;
        if((cc==kRename||cc==live::Store)&&!validLabel(cmd))return false;
        bool ok=false;
        boundary([&]{flush();ok=model->command(cmd);publish();});
        return ok;
    }
    Bytes save(bool bankOnly,const Bytes* projectBank=nullptr){
        Snapshot meta{};get(meta);
        auto scratch=std::make_unique<chroma::Session>();
        if(!scratch->prepare(float(meta.rate)))return {};
        boundary([&]{
            flush();model->sync();meta=model->panel;
            Archive::copy(*scratch,model->sound(),bankOnly||!projectBank);
            publish();
        });
        chroma::Bank::Names names{};
        for(int i=0;i<chroma::programCount;i++)names[i]=meta.names[i];
        return bankOnly?chroma::Bank::encodeNamed(*scratch,names):
            Archive::encode(*scratch,names,meta.view,meta.follow,projectBank);
    }
    bool restore(const Bytes& bytes,bool bankOnly,const Bytes* shared=nullptr,bool unavailable=false){
        Snapshot meta{};get(meta);
        auto next=std::make_unique<Model>(meta.rate,meta.midi);
        chroma::Bank::Names names{};
        if(bankOnly){
            if(!chroma::Bank::decodeNamed(next->sound(),names,bytes))return false;
        }else if(!Archive::decode(next->sound(),names,next->display(),next->panel.follow,bytes))return false;
        Bytes projectBank;
        if(shared){
            projectBank=bankOnly?chroma::Bank::encodeNamed(next->sound(),names):Archive::embedded(bytes);
            if(projectBank.empty()||!overlay(next->sound(),names,next->panel,*shared))return false;
            next->panel.libraryUnavailable=unavailable;
        }
        next->restoreNames(names);next->refresh();
        bool applied=false;
        boundary([&]{
            if(next->panel.rate!=model->panel.rate)return;
            unsigned rev=model->panel.epoch+1;
            if(bankOnly){
                flush();
                Archive::swapBanks(model->sound(),next->sound());
                copyLabels(model->panel,next->panel);
                auto& s=model->display();
                s.focus=s.recalled=s.stored=s.missing=-1;s.error=0;
                ++s.recallRevision;++s.changes;model->refresh();
            }else{
                clearEvents();
                next->display().recallRevision=model->display().recallRevision+1;
                next->display().orderRevision=model->display().orderRevision+1;
                model.swap(next);
            }
            model->panel.epoch=rev?rev:1;
            publish();applied=true;
        });
        if(applied&&shared)legacy.swap(projectBank);
        return applied;
    }
    bool process(const float* l,const float* r,float* a,float* b,unsigned n,bool bypass,double tempo)noexcept{
        if(writer.test_and_set(std::memory_order_acquire)){
            for(unsigned i=0;i<n;i++){a[i]=l[i];if(b)b[i]=r?r[i]:l[i];}
            return false;
        }
        const auto epoch=generation.load(std::memory_order_acquire);
        if(epoch!=activeGeneration){activeGeneration=epoch;count=0;inbox.discardBefore(epoch);model->reset();}
        flush();accept();events();
        // Only a successful incoming program change should invalidate host
        // controls. The editor may be closed or hidden by the clip launch.
        const auto beforeRecall=model->display().recallRevision;
        auto& s=model->sound();
        const bool syncHost=model->panel.follow&&tempo>=20&&tempo<=400;
        if(syncHost){s.stop(1);s.setTempo(float(tempo));}
        float inPeak=0,outPeak=0;
        int index=0;
        for(unsigned i=0;i<n;i++){
            while(index<count&&timeline[index].offset<=i){
                const Packet& e=timeline[index++];
                if(syncHost&&e.status==248)continue;
                if(e.status)model->midi({e.status,e.key,e.arg,0});
                else model->handle(eventFor(e.key,e.arg));
                if(syncHost)s.setTempo(float(tempo));
            }
            const auto x=chroma::routing::safe({l[i],r?r[i]:l[i]},8.f);
            auto y=bypass?x:s.tick(x);
            if(!b)y.l=.5f*(y.l+y.r);
            a[i]=y.l;if(b)b[i]=y.r;
            inPeak=std::max({inPeak,std::abs(x.l),std::abs(x.r)});
            outPeak=std::max({outPeak,std::abs(y.l),std::abs(y.r)});
        }
        count-=index;
        for(int j=0;j<count;j++){timeline[j]=timeline[j+index];timeline[j].offset-=n;}
        ++model->panel.renderSerial;
        model->panel.peakIn=inPeak;model->panel.peakOut=outPeak;
        const bool recalled=hostRecallPending||model->display().recallRevision!=beforeRecall;
        hostRecallPending=false;
        publish();accept();
        lastRender.store(mach_absolute_time(),std::memory_order_relaxed);
        writer.clear(std::memory_order_release);
        return recalled;
    }
};
} // namespace study
