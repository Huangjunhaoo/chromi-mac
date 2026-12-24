#pragma once
#include "../AU/GlobalFile.hpp"
#include "../AU/State.hpp"

// One transaction at a time. Strings, file operations, decoding and destruction
// belong to the main thread. The callback only captures one fixed-size program
// or swaps two preallocated banks and updates its numeric display.
class SharedPresets final: public live::BankTask {
    using Archive=study::Archive;
    using Bank=chroma::Bank;
    using Session=chroma::Session;
    using File=study::GlobalFile;
    using Bytes=File::Buffer;
    enum class Mode {Idle, Capture, Install, Saved, Renamed};
    Mode mode=Mode::Idle;
    File file;
    Bytes baseline,prepared;
    Bank::Names labels{};
    std::unique_ptr<Session> slots;
    int target=-1;
    unsigned revision=0,changes=0,selection=0,serial=0,token=0;
    int failure=0;
    bool submitted=false;
    std::string label;
    static bool decode(Session& dest,Bank::Names& names,const Bytes& bytes){
        return bytes.empty()||(bytes.size()>=16&&bytes[4]==3&&Bank::decodeNamed(dest,names,bytes));
    }
    // Compare only the slot the user saw, including its name and gestures.
    // A save from a different process to another slot is retained.
    bool unchanged(const Bytes& disk,const Session& latest,const Bank::Names& names,float fs)const{
        if(disk==baseline)return true;
        Bank::Names oldNames{};
        auto old=Archive::blank(fs);
        if(!decode(*old,oldNames,baseline)||old->exists(target)!=latest.exists(target)||
           oldNames[target]!=names[target])return false;
        if(!latest.exists(target))return true;
        auto one=Archive::blank(fs);
        if(!Archive::stage(*one,*old,target,true))return false;
        auto a=Bank::encodeNamed(*one,oldNames);
        return !a.empty()&&Archive::stage(*one,latest,target,true)&&a==Bank::encodeNamed(*one,names);
    }
    void atBoundary(Session& live,live::Display& s)noexcept override{
        if(mode==Mode::Capture){
            changes=s.changes;selection=s.selectionAck;
            failure=(s.recallRevision!=revision)?3:Archive::stage(*slots,live,target,false)?0:1;
            if(failure){s.saveError=failure;s.saveTarget=target;s.saveToken=token;}
            return;
        }
        Archive::swapBanks(live,*slots);
        s.slots[0]=s.slots[1]=0;
        for(int i=0;i<chroma::programCount;i++)if(live.exists(i))s.slots[i/64]|=std::uint64_t(1)<<(i%64);
        if(mode==Mode::Saved){
            // A PC or a selection made during the write wins over save focus.
            if(s.selectionAck==selection&&s.recallRevision==revision){
                s.focus=s.stored=target;s.recalled=-1;
                if(s.changes==changes){s.missing=-1;s.error=0;}
                ++s.changes;
            }
            ++s.writes;
            s.saveError=0;s.saveTarget=target;s.saveToken=token;
        }
    }
    void reset(){
        slots.reset();submitted=false;mode=Mode::Idle;token=0;target=-1;
    }
    void schedule(Mode m){
        mode=m;submitted=false;
        if(++serial==0)++serial;
        token=serial;
    }
    bool submit(live::Rack& rack,bool running){
        if(!submitted)submitted=rack.submit(*this,token,running);
        return submitted;
    }
public:
    enum Result { None,Updated,Stored,Renamed,Conflict,Unavailable,Recording,Displaced,Busy };
    bool busy()const{return mode!=Mode::Idle;}
    bool saving()const{return busy()&&mode!=Mode::Install;}
    bool changed()const{return file.changed();}
    bool pristine()const{return baseline.empty()&&!busy();}
    int destination()const{return target;}
    // Invoked only at launch when a legacy file is present. Preserve the
    // original. Global slots take precedence at identical PC numbers.
    bool migrate(const Bytes& legacy,float fs){
        File::Lock lock;
        if(!file.lock(lock))return false;
        Bytes disk;
        auto shared=Archive::blank(fs),old=Archive::blank(fs);
        Bank::Names names{},oldNames{};
        if(!file.read(disk)||!decode(*shared,names,disk)||!Bank::decodeNamed(*old,oldNames,legacy))return false;
        bool added=false;
        for(int i=0;i<chroma::programCount;++i)if(old->exists(i)&&!shared->exists(i)){
            if(!Archive::stage(*shared,*old,i,true))return false;
            names[i]=oldNames[i];added=true;
        }
        return !added||file.write(Bank::encodeNamed(*shared,names));
    }
    Result refresh(live::Rack& rack,bool running){
        if(busy())return Busy;
        file.acknowledge(); // observe before reading, never lose a replacement
        Bytes disk;
        if(!file.read(disk)||(disk.empty()&&!baseline.empty()))return Unavailable;
        if(disk==baseline)return None;
        auto fresh=Archive::blank(rack.sampleRate());
        labels={};
        if(!decode(*fresh,labels,disk))return Unavailable;
        prepared=std::move(disk);slots=std::move(fresh);
        schedule(Mode::Install);submit(rack,running);
        return None;
    }
    Result capture(live::Rack& rack,bool running,int pc,const char* name,unsigned rev){
        if(busy()||pc<0||pc>=chroma::programCount)return Busy;
        slots=Archive::blank(rack.sampleRate());
        target=pc;label=name;revision=rev;failure=0;
        schedule(Mode::Capture);
        if(!submit(rack,running)){reset();return Busy;}
        return None;
    }
private:
    Result commit(live::Rack& rack,bool running,bool rename,bool memoryOnly){
        File::Lock lock;
        Bytes disk;
        if(memoryOnly)disk=baseline;
        else{
            if(!file.lock(lock))return Busy;
            if(!file.read(disk)||(disk.empty()&&!baseline.empty()))return Unavailable;
        }
        const float fs=rack.sampleRate();
        auto fresh=Archive::blank(fs);
        labels={};
        if(!decode(*fresh,labels,disk))return Unavailable;
        if(!unchanged(disk,*fresh,labels,fs))return Conflict;
        if(rename?!fresh->exists(target):!Archive::stage(*fresh,*slots,target,true))return Conflict;
        labels[target]=label;
        auto bytes=Bank::encodeNamed(*fresh,labels);
        if(bytes.empty()||(!memoryOnly&&!file.write(bytes)))return Unavailable;
        if(!memoryOnly)file.acknowledge(); // still holding the common lock
        prepared=std::move(bytes);slots=std::move(fresh);
        schedule(rename?Mode::Renamed:Mode::Saved);
        // A full queue after a successful write is retried on the next poll.
        submit(rack,running);
        return None;
    }
public:
    Result rename(live::Rack& rack,bool running,int pc,const char* name,bool memoryOnly){
        if(busy()||pc<0||pc>=chroma::programCount)return Busy;
        target=pc;label=name;
        Result r=commit(rack,running,true,memoryOnly);
        if(r!=None)reset();
        return r;
    }
    Result pump(live::Rack& rack,bool running,Bank::Names& names,bool memoryOnly){
        if(!busy()||!submit(rack,running)||rack.receivedBankAck!=token)return None;
        if(mode==Mode::Capture){
            Result r=failure==3?Displaced:failure?Recording:commit(rack,running,false,memoryOnly);
            if(r!=None){reset();return r;}
            if(!submitted||rack.receivedBankAck!=token)return None;
        }
        const Result r=mode==Mode::Saved?Stored:mode==Mode::Renamed?Renamed:Updated;
        baseline.swap(prepared);prepared.clear();names.swap(labels);
        reset();
        return r;
    }
};
