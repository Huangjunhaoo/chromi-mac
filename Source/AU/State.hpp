#pragma once
#include "Protocol.hpp"
#include <memory>

namespace study {

// Project state, independent of disk preset files and other AU instances.
// CHAU v1: 24-byte little-endian header, a named CCBK v3 bank, then a
// one-record CCBK v1 containing the live edit (including gesture phases).
// 0 magic, 4 version, 5 flags, 6 focus (255=none), 7 channel, 8 CC91,
// 9..11 reserved, 12 bank length, 16 edit length, 20 CRC32 excluding itself.
struct Archive {
private:
    using Session=chroma::Session;
    using Bank=chroma::Bank;
    using Byte=std::uint8_t;
    using Bytes=std::vector<Byte>;
    using Word=std::uint32_t;
    static constexpr std::size_t header=24;
    static constexpr std::size_t maxEdit=16+(Bank::maxNamedSize-16)/chroma::programCount-2-Bank::maxNameBytes;
    static Word checksum(const Bytes& blob){
        Word value=0xffffffffu;
        for(std::size_t i=0;i<blob.size();++i){
            if(i>=20&&i<header)continue;
            value^=blob[i];
            for(int bit=0;bit<8;++bit)value=(value>>1)^(value&1?0xedb88320u:0u);
        }
        return ~value;
    }
    static void put(Bytes& blob,std::size_t i,Word value){
        for(int k=0;k<4;++k)blob[i+k]=Byte(value>>(8*k));
    }
    static Word get(const Bytes& blob,std::size_t i){
        Word value=0;
        for(int k=0;k<4;++k)value|=Word(blob[i+k])<<(8*k);
        return value;
    }
    static bool prepared(const Session& s){return s.bank.size()==chroma::programCount;}
public:
    static constexpr std::size_t maxBytes=header+Bank::maxNamedSize+maxEdit;

    static void swapBanks(Session& a,Session& b) noexcept {
        a.bank.swap(b.bank);
    }

    // A bank-only scratch session needs a slot array and a gesture time base.
    static std::unique_ptr<Session> blank(float fs){
        auto s=std::make_unique<Session>();
        s->bank.resize(chroma::programCount);
        s->gesture.prepare(fs);
        return s;
    }
    static void merge(Session& dest,Bank::Names& names,const Session& shared,
                      const Bank::Names& sharedNames,Snapshot& meta){
        for(int i=0;i<chroma::programCount;++i){
            const auto mask=std::uint64_t(1)<<(i%64);
            if(dest.exists(i))meta.legacySlots[i/64]|=mask;
            if(!shared.exists(i))continue;
            meta.globalSlots[i/64]|=mask;
            dest.bank[i]=shared.bank[i];
            names[i]=sharedNames[i];
        }
    }
    // Capture exactly one slot at a block boundary. The live bank does not
    // change until the file replacement has succeeded.
    static bool stage(Session& dest,const Session& src,int pc,bool rename) noexcept{
        auto& saved=dest.bank[pc];
        if(rename){
            if(!src.exists(pc))return false;
            saved=src.bank[pc];
        }else{
            if(src.gesture.isRecording())return false;
            saved.patch=src.patch();
            saved.patch.bpm=src.clock.internal();
            saved.gesture=src.gesture;
            saved.expression=src.mapping;
            saved.route=src.captureRoute();
            saved.present=true;
        }
        return true;
    }

    // Both sessions are already prepared at the same rate. The caller owns
    // the source exclusively at this boundary. Do not copy DSP/Capture history,
    // strings or vectors. Only slots that actually exist need their tracks.
    static void copy(Session& dest,const Session& src,bool copyBank=true) noexcept {
        if(&dest==&src)return;
        assert(prepared(dest)&&prepared(src));
        if(!prepared(dest)||!prepared(src))return;
        if(copyBank)for(int i=0;i<chroma::programCount;++i){
            if(src.bank[i].present)dest.bank[i]=src.bank[i];
            else dest.bank[i].present=false;
        }
        auto patch=src.patch();
        patch.bpm=src.clock.internal();
        dest.clock.reset();
        dest.clock.setInternal(patch.bpm);
        dest.fx.apply(patch);
        dest.mapping=src.mapping;
        dest.gesture=src.gesture;
        dest.capture.reset();
        dest.capture.setCC(83,src.captureRoute()?127:0);
    }

    // Non-render thread only. A partial gesture take is finalized on scratch
    // data. Neither slot 0 nor an in-progress recording is modified in s.
    static Bytes encode(Session& s,const Bank::Names& names,const live::Display& view,bool follow,const Bytes* original=nullptr){
        if(!prepared(s)||view.focus< -1||view.focus>=chroma::programCount||
           view.channel<0||view.channel>16)return {};
        // A project retains its legacy bank verbatim. Never embed a snapshot
        // of the user's global programs in a new host project.
        const auto encoded=original?Bytes{}:Bank::encodeNamed(s,names);
        const auto& bank=original?*original:encoded;
        if(bank.empty())return {};
        auto scratch=std::make_unique<Session>();
        scratch->bank.resize(chroma::programCount);
        auto& current=scratch->bank[0];
        current.patch=s.patch();
        current.patch.bpm=s.clock.internal();
        current.expression=s.mapping;
        current.route=s.captureRoute();
        current.gesture=s.gesture;
        if(current.gesture.isRecording())current.gesture.setCC(80,0,current.patch.bpm);
        current.present=true;
        const auto edit=Bank::encode(*scratch);
        if(edit.empty()||edit.size()>maxEdit)return {};
        Bytes blob(header,0);
        blob.reserve(header+bank.size()+edit.size());
        blob[0]='C';blob[1]='H';blob[2]='A';blob[3]='U';blob[4]=1;
        blob[5]=Byte((s.patch().trails?1:0)|(follow?2:0));
        blob[6]=view.focus<0?255:Byte(view.focus);
        blob[7]=Byte(view.channel);
        blob[8]=s.patch().cc[91];
        put(blob,12,Word(bank.size()));put(blob,16,Word(edit.size()));
        blob.insert(blob.end(),bank.begin(),bank.end());
        blob.insert(blob.end(),edit.begin(),edit.end());
        put(blob,20,checksum(blob));
        return blob;
    }

    // Call only after a successful decode, which checked both lengths and CRC.
    static Bytes embedded(const Bytes& blob){
        return {blob.begin()+header,blob.begin()+header+get(blob,12)};
    }

    // On failure, leave all destinations untouched. The fresh session carries
    // the destination sample rate so the inner reader rescales gesture phases.
    static bool decode(Session& fresh,Bank::Names& names,live::Display& view,bool& follow,const Bytes& blob){
        if(!prepared(fresh)||blob.size()<header||blob.size()>maxBytes)return false;
        if(blob[0]!='C'||blob[1]!='H'||blob[2]!='A'||blob[3]!='U'||blob[4]!=1||
           blob[5]>3||(blob[6]!=255&&blob[6]>=chroma::programCount)||blob[7]>16||
           blob[8]>127||blob[9]||blob[10]||blob[11])return false;
        const std::size_t bankSize=get(blob,12),editSize=get(blob,16);
        if(bankSize<16||bankSize>Bank::maxNamedSize||editSize<56||editSize>maxEdit||
           header+bankSize+editSize!=blob.size()||get(blob,20)!=checksum(blob))return false;
        const auto split=header+bankSize;
        if(blob[header+4]!=3||blob[split+4]!=1||blob[split+6]!=1||
           blob[split+7]!=0||blob[split+16]!=0)return false;
        auto scratch=std::make_unique<Session>();
        scratch->bank.resize(chroma::programCount);
        scratch->gesture=fresh.gesture;
        if(!Bank::decode(*scratch,Bytes(blob.begin()+split,blob.end())))return false;
        auto current=scratch->bank[0];
        current.patch.cc[91]=blob[8];
        current.patch.trails=(blob[5]&1)!=0;
        Bank::Names pending{};
        if(!Bank::decodeNamed(*scratch,pending,Bytes(blob.begin()+header,blob.begin()+split)))return false;
        if(!fresh.fx.apply(current.patch))return false;
        fresh.clock.reset();
        fresh.clock.setInternal(current.patch.bpm);
        fresh.mapping=current.expression;
        fresh.gesture=current.gesture;
        fresh.capture.setCC(83,current.route?127:0);
        fresh.clearBuffers();
        swapBanks(fresh,*scratch);
        names.swap(pending);
        follow=(blob[5]&2)!=0;
        view=live::Display{};
        view.focus=blob[6]==255?-1:int(blob[6]);
        view.channel=blob[7];
        view.p=fresh.patch();
        view.route=fresh.captureRoute();
        view.gesture=fresh.gestureState();
        view.mapping=fresh.expressionTarget();
        for(int pc=0;pc<chroma::programCount;++pc)
            if(fresh.exists(pc))view.slots[pc/64]|=std::uint64_t(1)<<(pc%64);
        return true;
    }
};
} // namespace study
