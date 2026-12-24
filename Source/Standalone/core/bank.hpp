#pragma once
#include "session.hpp"
#include <array>
#include <cstring>
#include <string>
#include <limits>

namespace chroma {

// CCBK v1/v2 have 80 slots. v3 (named) and v4 (unnamed) allow PC 0–127.
// Offline only. No native struct layout, current patch, captured
// samples or external clock state appears on the wire.
class Bank {
    using Byte=std::uint8_t;
    using Bytes=std::vector<Byte>;
    using U32=std::uint32_t;
    using U64=std::uint64_t;
    static_assert(sizeof(float)==4 && std::numeric_limits<float>::is_iec559,
                  "CCBK v1 requires IEEE 754 binary32");
    static constexpr int keys[]={16,17,18,19,64,65,66,67,68,69,70,71,72,73,
                                 74,75,76,77,78,79,84,92,103,104,105,106};
    static constexpr U64 divisions=35280000; // exact grid for 44.1, 48 and 96 kHz at integer BPM
    static constexpr std::size_t header=16;
    static constexpr int legacyCount=80;
    static constexpr std::size_t recordMax=40+8*(10+Gesture::capacity);
    static_assert(programCount==128, "CCBK PC slots cover one MIDI data byte");
    static U32 crc(const Bytes& b) {
        U32 c=0xffffffffu;
        for(std::size_t i=0;i<b.size();++i) {
            if(i>=12 && i<16)continue;
            c^=b[i];
            for(int j=0;j<8;++j)c=(c>>1)^((c&1u)?0xedb88320u:0u);
        }
        return ~c;
    }
    static void put(Bytes& b,U64 x,int n) {
        for(int i=0;i<n;++i){ b.push_back(Byte(x&255)); x>>=8; }
    }
    static void word(Bytes& b,std::size_t i,U32 v) {
        for(int j=0;j<4;++j){ b[i++]=Byte(v&255);v>>=8; }
    }
    struct Reader {
        const Bytes& b;
        std::size_t pos=0;
        bool ok=true;
        U64 get(std::size_t n=1) {
            if(n>b.size()-pos){ok=false;return 0;}
            U64 x=0;
            for(std::size_t j=0;j<n;++j)x|=U64(b[pos++])<<(8*j);
            return x;
        }
    };
public:
    // Kept by the UI. The DSP session and its callback never own text.
    using Names=std::array<std::string,programCount>;
    static constexpr std::size_t maxNameBytes=240;
    static constexpr std::size_t maxNamedSize=header+programCount*(recordMax+2+maxNameBytes);

    // Called with the callback detached. Keep live edits and saved gesture
    // phase intact rather than reloading the last stored program.
    static bool retime(Session& s,float fs){
        if(!(fs>=44100&&fs<=96000)||s.bank.size()!=programCount||s.gesture.isRecording())return false;
        const auto patch=s.patch();
        const int pre=s.captureRoute();
        const float bpm=s.clock.internal();
        if(!s.fx.prepare(fs,patch))return false;
        s.capture.prepare(fs);
        s.capture.setCC(83,pre?127:0);
        s.clock.prepare(fs);s.clock.setInternal(bpm);
        s.fx.setTempo(bpm);
        auto update=[&](Gesture& g) {
            const double newCell=60.*fs;
            for(auto& t:g.tracks) {
                if(t.length)t.phase=std::min(t.phase*(newCell/g.cell),std::nextafter(newCell*t.length,0.));
            }
            g.cell=newCell;
        };
        update(s.gesture);
        for(auto& program:s.bank)if(program.present)update(program.gesture);
        s.lastPre=s.lastPost=s.holdPre=s.holdPost={};
        s.stopLeft=0;s.stopFrames=int(std::lround(fs*.005));
        return true;
    }
    // The unnamed reader must reject named records so a read/edit/write
    // cycle cannot quietly discard the labels. Keep v1 bytes for low PCs.
    static std::vector<std::uint8_t> encode(const Session& s) {
        return writeBank(s,nullptr);
    }
    static bool decode(Session& s,const std::vector<std::uint8_t>& bytes){
        return readBank(s,nullptr,bytes);
    }
    static std::vector<std::uint8_t> encodeNamed(const Session& s,const Names& names){
        return writeBank(s,&names);
    }
    static bool decodeNamed(Session& s,Names& names,const std::vector<std::uint8_t>& bytes){
        return readBank(s,&names,bytes);
    }
private:
    // Strict UTF-8 scalar values, excluding C0, DEL and C1. Empty names
    // select the default slot label. Keep combining marks and emoji intact.
    static bool validName(const std::string& text){
        if(text.size()>maxNameBytes)return false;
        for(std::size_t i=0;i<text.size();){
            const Byte first=Byte(text[i++]);
            if(first<0x80){
                if(first<0x20||first==0x7f)return false;
                continue;
            }
            if(first<0xc2||first>0xf4)return false;
            const int rest=first<0xe0?1:first<0xf0?2:3;
            U32 cp=first & (0x3fu>>rest);
            for(int j=0;j<rest;++j){
                if(i==text.size())return false;
                const Byte next=Byte(text[i++]);
                if((next&0xc0)!=0x80)return false;
                cp=(cp<<6)|(next&0x3f);
            }
            if(cp<0xa0||(rest==2&&cp<0x800)||(rest==3&&cp<0x10000)||
               (cp>=0xd800&&cp<=0xdfff)||cp>0x10ffff)return false;
        }
        return true;
    }
    static Bytes writeBank(const Session& s,const Names* names){
        if(s.bank.size()!=programCount)return {};
        Bytes b={'C','C','B','K',Byte(names?3:1),0,0,0,0,0,0,0,0,0,0,0};
        for(int pc=0;pc<programCount;++pc) {
            const auto& saved=s.bank[pc];
            if(!saved.present)continue;
            if(!names && pc>=legacyCount)b[4]=4;
            const Patch& p=saved.patch;
            const Gesture& g=saved.gesture;
            if(!p.valid() || g.isRecording())return {};
            ++b[6];b.push_back(Byte(pc));
            for(int key:keys)b.push_back(p.cc[key]);
            for(int i:p.order)b.push_back(Byte(i));
            b.push_back(Byte(p.dualMask));b.push_back(Byte(p.dualBits));
            b.push_back(saved.expression<0?255:Byte(saved.expression));
            b.push_back(Byte(saved.route));
            U32 tempo=0;
            if(p.bpm!=0)std::memcpy(&tempo,&p.bpm,sizeof tempo);
            put(b,tempo,4);
            Byte mask=0;
            for(int i=0;i<8;++i)if(g.tracks[i].length)mask|=Byte(1u<<i);
            b.push_back(mask);
            for(const auto& t:g.tracks) {
                if(!t.length)continue;
                put(b,U64(t.length),2);
                const U64 phase=U64(std::llround((t.phase/g.cell)*divisions));
                put(b,std::min(phase,U64(t.length)*divisions-1),8);
                const auto& live=t.values[t.bank];
                b.insert(b.end(),live,live+t.length);
            }
            if(names){
                const auto& name=(*names)[pc];
                if(!validName(name))return {};
                put(b,name.size(),2);
                b.insert(b.end(),name.begin(),name.end());
            }
        }
        word(b,8,U32(b.size()-header));
        word(b,12,crc(b));
        return b;
    }
    static bool readBank(Session& s,Names* names,const Bytes& bytes){
        if(s.bank.size()!=programCount || bytes.size()<header || bytes.size()>maxNamedSize)return false;
        Reader in{bytes};
        if(in.get(4)!=0x4b424343u)return false;
        const auto version=in.get(2);
        const bool named=version==2 || version==3;
        if(named ? !names : version!=1 && version!=4)return false;
        const int limit=version<=2?legacyCount:programCount;
        const int count=int(in.get(2));
        if(count>limit || in.get(4)!=bytes.size()-header)return false;
        const std::size_t minimum=named?42:40;
        const std::size_t maximum=recordMax+(named?2+maxNameBytes:0);
        if(bytes.size()<header+count*minimum || bytes.size()>header+count*maximum ||
           in.get(4)!=crc(bytes))return false;
        Names pending{};
        std::vector<Session::Saved> fresh(programCount);
        int previous=-1;
        for(int k=0;k<count;++k) {
            if(bytes.size()-in.pos<minimum)return false;
            int pc=int(in.get());
            if(pc<=previous || pc>=limit)return false;
            previous=pc;
            auto& saved=fresh[pc];
            Patch& p=saved.patch;
            for(int key:keys)p.cc[key]=Byte(in.get());
            for(int& i:p.order)i=int(in.get());
            p.dualMask=unsigned(in.get());p.dualBits=unsigned(in.get());
            int expr=int(in.get());
            if(expr!=255 && (expr<64 || expr>71))return false;
            saved.expression=expr==255?-1:expr;
            saved.route=int(in.get());
            U32 tempo=U32(in.get(4));
            if(tempo!=0 && (tempo<0x41a00000u || tempo>0x43c80000u))return false;
            std::memcpy(&p.bpm,&tempo,sizeof tempo);
            if(saved.route>1 || !p.valid())return false;
            auto& g=saved.gesture;
            g.cell=s.gesture.cell;
            const unsigned mask=unsigned(in.get());
            for(int i=0;i<8;++i) {
                if(!(mask&(1u<<i)))continue;
                auto& t=g.tracks[i];
                t.length=int(in.get(2));
                U64 phase=in.get(8);
                if(!in.ok || t.length<2 || t.length>Gesture::capacity ||
                    phase>=U64(t.length)*divisions ||
                    std::size_t(t.length)>bytes.size()-in.pos)return false;
                // Split integer and fractional cells before scaling so exact
                // sample boundaries remain exact at common target rates.
                t.phase=(phase/divisions)*g.cell+((phase%divisions)*g.cell)/divisions;
                bool moved=false;
                for(int j=0;j<t.length;++j) {
                    int v=int(in.get());
                    if(v>127)return false;
                    t.values[0][j]=Byte(v);
                    if(std::abs(v-int(t.values[0][0]))>5)moved=true;
                }
                if(!moved)return false;
            }
            if(named){
                const std::size_t size=std::size_t(in.get(2));
                if(!in.ok || size>maxNameBytes || size>bytes.size()-in.pos)return false;
                pending[pc].assign(reinterpret_cast<const char*>(bytes.data()+in.pos),size);
                if(!validName(pending[pc]))return false;
                in.pos+=size;
            }
            saved.present=true;
        }
        if(!in.ok || in.pos!=bytes.size())return false;
        // Commit both destinations only after validating the last byte.
        // Decoding an unnamed bank also clears any previous labels.
        if(names)names->swap(pending);
        s.bank.swap(fresh);
        return true;
    }
};
} // namespace chroma
