#pragma once
#include "Processor.hpp"
#include "GlobalFile.hpp"
#include <condition_variable>

namespace study {
// One coordinator per loaded AU image. The audio callback only sees its own
// predecoded bank. A process without an open editor also follows file changes.
class Library {
    using Guard=std::lock_guard<std::mutex>;
    using Bank=chroma::Bank;
    using Session=chroma::Session;
    GlobalFile file;
    Bytes current;
    bool unavailable=false,stopping=false;
    std::mutex lifecycle,serial;
    std::condition_variable wake;
    std::thread watcher;
    std::vector<Processor*> units;

    struct Prepared {
        Processor* p;
        std::unique_ptr<Session> slots;
        Snapshot labels{};
        explicit Prepared(Processor& unit):p(&unit){
            labels.rate=p->model->panel.rate;
            slots=Archive::blank(float(labels.rate));
        }
        bool load(const Bytes& bytes){
            Bank::Names names{};
            if(p->legacy.size()>16&&!Bank::decodeNamed(*slots,names,p->legacy))return false;
            if(!Processor::overlay(*slots,names,labels,bytes))return false;
            for(int i=0;i<chroma::programCount;i++)
                std::memcpy(labels.names[i],names[i].c_str(),names[i].size()+1);
            return true;
        }
        void apply(const Command* stored=nullptr)noexcept{
            p->boundary([&]{
                auto& m=*p->model;
                auto& view=m.display();
                Archive::swapBanks(m.sound(),*slots);
                Processor::copyLabels(m.panel,labels);
                if(stored){
                    ++view.writes;++view.changes;
                    // A PC received during the disk write keeps its focus.
                    if(stored->expectedRecall==view.recallRevision&&stored->expectedFocus==view.focus){
                        view.stored=view.focus=stored->event.value;
                        view.recalled=view.missing=-1;
                        view.error=0;
                    }
                    if(stored->event.saveToken){
                        view.saveToken=stored->event.saveToken;
                        view.saveTarget=stored->event.value;view.saveError=0;
                    }
                }
                // Passive library refreshes only affect labels and the next PC.
                // Do not announce a recall or an empty slot for a past event.
                ++m.panel.editRevision;
                m.rack.refreshSlots();
                p->publish();
            });
        }
    };
    using Batch=std::vector<std::unique_ptr<Prepared>>;
    bool prepareAll(Batch& changes,const Bytes& bytes){
        for(auto* p:units){
            auto next=std::make_unique<Prepared>(*p);
            if(!next->load(bytes))return false;
            changes.push_back(std::move(next));
        }
        return true;
    }
    void availability(bool failed){
        if(unavailable==failed)return;
        unavailable=failed;
        for(auto* p:units)p->boundary([&]{
            p->model->panel.libraryUnavailable=failed;
            ++p->model->panel.editRevision;
            p->publish();
        });
    }
    bool refresh(bool force=false){
        if(!force&&!file.changed())return !unavailable;
        // Observe before reading so a concurrent atomic replacement always
        // causes another pass. Keep the last usable bank on read/CRC failure.
        file.acknowledge();
        Bytes disk;
        if(!file.read(disk)||(disk.empty()&&!current.empty()&&!units.empty())){
            availability(true);return false;
        }
        if(disk==current){availability(false);return true;}
        if(!disk.empty()){
            auto check=Archive::blank(48000);
            Bank::Names names{};
            if(disk.size()<16||disk[4]!=3||!Bank::decodeNamed(*check,names,disk)){
                availability(true);return false;
            }
        }
        Batch changes;
        if(!prepareAll(changes,disk)){availability(true);return false;}
        current.swap(disk);unavailable=false;
        for(auto& next:changes)next->apply();
        return true;
    }
    void watch(){
        std::unique_lock<std::mutex> lock(serial);
        unsigned failures=0;
        while(!wake.wait_for(lock,std::chrono::milliseconds(300),[&]{return stopping;})){
            // Permission recovery and transient read errors may not change
            // the file stamp. Retry periodically while the bank is offline.
            if(!unavailable)failures=0;
            try { refresh(unavailable&&(++failures%8)==0); }
            catch(...){availability(true);}
        }
    }
    bool edit(Processor& p,Command cmd){
        if(!Processor::validLabel(cmd))return false;
        GlobalFile::Lock held;
        if(!file.lock(held)||!refresh(true))return false;
        const int pc=cmd.event.value;
        const bool rename=cmd.event.cc==kRename;
        auto staged=Archive::blank(float(p.model->panel.rate));
        Bank::Names names{};
        if(!current.empty()&&!Bank::decodeNamed(*staged,names,current))return false;
        bool ok=false;
        p.boundary([&]{
            p.flush();
            auto& m=*p.model;
            if(m.editable(cmd)){
                ok=Archive::stage(*staged,m.sound(),pc,rename);
                cmd.expectedRecall=m.display().recallRevision;
                cmd.expectedFocus=m.display().focus;
            }
            p.publish();
        });
        if(!ok)return false;
        names[pc]=cmd.name;
        auto encoded=Bank::encodeNamed(*staged,names);
        Batch changes;
        if(encoded.empty()||!prepareAll(changes,encoded)||!file.write(encoded))return false;
        file.acknowledge();
        current.swap(encoded);
        for(auto& next:changes)next->apply(next->p==&p&&!rename?&cmd:nullptr);
        return true;
    }
    bool recallLegacy(Processor& p,const Command& cmd){
        const int pc=cmd.event.value;
        auto old=Archive::blank(float(p.model->panel.rate));
        Bank::Names names{};
        if(!Bank::decodeNamed(*old,names,p.legacy)||!old->exists(pc))return false;
        bool ok=false;
        p.boundary([&]{
            p.flush();
            auto& m=*p.model;
            if(m.editable(cmd)&&m.panel.isGlobal(pc)&&m.panel.isLegacy(pc)){
                Archive::swapBanks(m.sound(),*old);
                m.handle({live::Recall,pc});
                Archive::swapBanks(m.sound(),*old);
                ok=m.display().error==0;
                if(ok)m.display().focus=m.display().recalled=-1;
            }
            p.publish();
        });
        return ok;
    }
    Library()=default;
    ~Library(){
        if(watcher.joinable()){
            {Guard lock(serial);stopping=true;}
            wake.notify_one();watcher.join();
        }
    }
public:
    static Library& shared(){static Library library;return library;}
    void attach(Processor& p){
        Guard life(lifecycle),lock(serial);
        refresh(units.empty());
        p.legacy=Bank::encodeNamed(p.model->sound(),{});
        Prepared next(p);
        if(!next.load(current))throw std::runtime_error("bank");
        next.labels.libraryUnavailable=unavailable;
        next.apply();
        units.push_back(&p);
        if(!watcher.joinable()){
            stopping=false;
            try { watcher=std::thread([this]{watch();}); }
            catch(...){units.pop_back();throw;}
        }
    }
    void detach(Processor& p){
        Guard life(lifecycle);
        {
            Guard lock(serial);
            std::erase(units,&p);
            if(!units.empty())return;
            stopping=true;
        }
        wake.notify_one();
        if(watcher.joinable())watcher.join();
    }
    void prepare(Processor& p,double rate){
        Guard lock(serial);
        p.prepare(rate);
    }
    bool command(Processor& p,const Command& cmd){
        const auto cc=cmd.event.cc;
        if(cc!=live::Store&&cc!=kRename&&cc!=kRecallLegacy)return p.command(cmd);
        Guard lock(serial);
        return cc==kRecallLegacy?recallLegacy(p,cmd):edit(p,cmd);
    }
    Bytes save(Processor& p,bool bankOnly){
        Guard lock(serial);
        return p.save(bankOnly,&p.legacy);
    }
    bool restore(Processor& p,const Bytes& bytes,bool bankOnly){
        Guard lock(serial);
        refresh();
        return p.restore(bytes,bankOnly,&current,unavailable);
    }
};
} // namespace study
