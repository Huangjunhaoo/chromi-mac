// Offline AU archive checks. No plugin discovery, filesystem or MIDI I/O.
#include "../State.hpp"
#include <cstdlib>
#include <cstdio>
#include <new>
#ifdef NDEBUG
#error Assertions must be enabled
#endif

namespace mem{
bool watch=false;
unsigned allocs=0,frees=0;
void* get(std::size_t n){
    if(watch)++allocs;
    if(auto p=std::malloc(n?n:1))return p;
    throw std::bad_alloc();
}
void put(void* p)noexcept{if(watch&&p)++frees;std::free(p);}
}
void* operator new(std::size_t size){return mem::get(size);}
void* operator new[](std::size_t size){return mem::get(size);}
void operator delete(void* p)noexcept{mem::put(p);}
void operator delete[](void* p)noexcept{mem::put(p);}
void operator delete(void* p,std::size_t)noexcept{mem::put(p);}
void operator delete[](void* p,std::size_t)noexcept{mem::put(p);}

namespace {
using chroma::Session;
using chroma::Bank;
using study::Archive;
using Bytes=std::vector<std::uint8_t>;
using Names=Bank::Names;
int rejected=0;
void reseal(Bytes& s){
    std::uint32_t crc=0xffffffff;
    for(std::size_t j=0;j<s.size();++j){
        if(j>=20&&j<24)continue;
        crc^=s[j];
        for(int k=0;k<8;++k)crc=(crc>>1)^(0xedb88320u*(crc&1));
    }
    crc=~crc;
    for(int j=0;j<4;++j)s.at(20+j)=std::uint8_t(crc>>(8*j));
}
void malformed(){
    Session s;
    Names names{};
    live::Display v;
    bool follow=false;
    assert(Archive::encode(s,names,v,false).empty());
    assert(s.prepare(48000,live::firstPatch()));
    const auto empty=Archive::encode(s,names,v,false);
    assert(empty.size()==96);
    assert(s.store(127));
    names[127]="雨";
    v.focus=127;v.channel=2;follow=true;
    assert(s.setCC(69,39)&&s.setCC(83,127));
    auto before=Archive::encode(s,names,v,follow);
    auto reject=[&](const Bytes& data){
        assert(!Archive::decode(s,names,v,follow,data));
        assert(Archive::encode(s,names,v,follow)==before);
        ++rejected;
    };
    for(std::size_t i=0;i<empty.size();i++){
        reject(Bytes(empty.begin(),empty.begin()+i));
        Bytes b=empty;b[i]^=1;reject(b);
    }
    for(auto p:std::initializer_list<std::pair<int,int>>{
        {0,42},{4,2},{5,4},{6,128},{7,17},{8,128},{9,1},{10,1},{11,1},
        {12,15},{15,255},{16,55},{19,255},{28,2},{44,4},{46,0},{56,1},{95,255}}){
        Bytes b=empty;b.at(p.first)=std::uint8_t(p.second);reseal(b);reject(b);
    }
    reject(Bytes(Archive::maxBytes+1,0));
    assert(Archive::decode(s,names,v,follow,empty));
    assert(!follow&&v.channel==0&&v.focus==-1&&!s.exists(127)&&names==Names{});
    assert(v.route==0&&v.mapping==-1&&!v.slots[0]&&!v.slots[1]);
    v.focus=128;assert(Archive::encode(s,names,v,false).empty());
    v.focus=0;v.channel=17;assert(Archive::encode(s,names,v,false).empty());
}
void moving(){
    Session s,mirror,fresh;
    Names n{},restored{};
    assert(s.prepare(48000,live::firstPatch())&&mirror.prepare(48000));
    for(int pc=0;pc<128;++pc){
        assert(s.setCC(69,pc)&&s.setOrder(live::orderFor(pc%24))&&s.store(pc));
        n[pc]=std::to_string(pc)+" 夜雨 🎸";
    }
    n[127]=std::string(240,'x');
    auto bank=Bank::encodeNamed(s,n);
    assert(s.setOrder({3,2,0,1})&&s.bindExpression(68)&&s.setCC(83,127));
    assert(s.setTempo(120)&&s.setCC(80,127)&&s.setCC(82,127));
    const int values[]={8,79,43};
    for(int value:values){
        assert(s.setCC(65,value));
        for(int j=0;j<1000;++j)s.tick({.01f,0});
    }
    assert(s.setCC(80,0));
    for(int j=0;j<1250;++j)s.tick({});
    assert(s.setCC(69,42)&&s.setDualMask(5)&&s.setCC(92,32)&&s.setCC(91,17));
    s.setTrails(true);
    for(int i=0;i<=24;i++)s.pulse(1,100000ull+20000000ull*i);
    assert(s.patch().bpm==125);
    live::Display v;
    v.focus=127;v.channel=16;
    const auto blob=Archive::encode(s,n,v,true);
    assert(!blob.empty()&&s.captureState()==2&&s.gestureState()==1);
    assert(Bank::encodeNamed(s,n)==bank);
    mem::watch=true;
    Archive::copy(mirror,s);
    mem::watch=false;
    assert(mirror.captureState()==0&&mirror.patch().bpm==120);
    assert(Archive::encode(mirror,n,v,true)==blob);
    assert(Archive::encode(s,n,v,true)==blob&&s.captureState()==2);
    for(int rate:{44100,48000,96000}){
        assert(fresh.prepare(float(rate),live::firstPatch()));
        assert(fresh.setCC(82,127));
        live::Display out;
        bool follow=false;
        assert(Archive::decode(fresh,restored,out,follow,blob));
        assert(follow&&out.channel==16&&out.focus==127&&out.route==1&&out.mapping==68);
        assert(out.loop==0&&fresh.captureState()==0&&out.gesture==1);
        assert(out.p.bpm==120&&out.p.cc==s.patch().cc&&out.p.order==s.patch().order);
        assert(out.p.dualMask==5&&out.p.dualBits==10&&out.p.trails&&!out.p.master());
        assert(restored==n&&Bank::encodeNamed(fresh,restored)==bank);
        assert(Archive::encode(fresh,restored,out,follow)==blob);
        for(int j=0;j<12000;++j){
            fresh.tick({});
            assert(fresh.patch().cc[65]==values[((5*rate+192*j)/(4*rate))%3]);
        }
        for(int pc=0;pc<128;++pc){
            assert(out.exists(pc)&&fresh.recall(pc)&&fresh.patch().cc[69]==pc);
            assert(fresh.patch().order==live::orderFor(pc%24));
        }
    }
    assert(fresh.prepare(48000)&&fresh.store(12));
    const auto oldPatch=s.patch();
    mem::watch=true;
    Archive::swapBanks(s,fresh);
    Archive::copy(mirror,s);
    mem::watch=false;
    assert(!s.exists(0)&&s.exists(12)&&!s.exists(127)&&fresh.exists(127));
    assert(!mirror.exists(0)&&mirror.exists(12)&&!mirror.exists(127));
    assert(s.patch().cc==oldPatch.cc&&s.captureState()==2);
}
void recording(){
    Session a,b;
    Names n{};
    live::Display v;
    bool follow=true;
    assert(a.prepare(48000)&&b.prepare(48000));
    assert(a.setCC(80,127)&&a.setCC(82,127));
    for(int k:{4,96,37}){
        assert(a.setCC(67,k));
        for(int i=0;i<1000;++i)a.tick({});
    }
    v.focus=80;
    auto blob=Archive::encode(a,n,v,false);
    assert(a.gestureState()==2&&a.captureState()==2);
    assert(Archive::decode(b,n,v,follow,blob));
    assert(!follow&&v.focus==80&&!v.exists(80)&&v.gesture==1&&v.loop==0);
    b.tick({});assert(b.patch().cc[67]==4);
    for(int i=0;i<1000;++i)b.tick({});
    assert(b.patch().cc[67]==96);
}
}
int main(){
    malformed(); moving(); recording();
    assert(!mem::allocs&&!mem::frees);
    std::printf("{\"status\":\"PASS\",\"rates\":3,\"presets\":128,\"copyAllocs\":%u,\"copyFrees\":%u,\"rejected\":%d,\"recording\":true,\"maxBytes\":%zu}\n",
                mem::allocs,mem::frees,rejected,Archive::maxBytes);
}
