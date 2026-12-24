// Exercise the AU render engine with a second thread repeatedly editing and
// round-tripping the project. No device, host library or external MIDI.
#import <Foundation/Foundation.h>
#include "../Library.hpp"
#include <cstdlib>
#include <cstdio>
#include <cassert>
#ifdef NDEBUG
#error Test needs assertions
#endif
static thread_local bool rendering=false;
static unsigned allocs=0,frees=0;
void* operator new(size_t n){
    if(rendering)++allocs;
    if(auto* p=std::malloc(n?n:1))return p;
    throw std::bad_alloc();
}
void operator delete(void* p)noexcept{if(rendering&&p)++frees;std::free(p);}
void* operator new[](size_t n){return ::operator new(n);}
void operator delete[](void* p)noexcept{::operator delete(p);}
void operator delete(void* p,size_t)noexcept{::operator delete(p);}
void operator delete[](void* p,size_t)noexcept{::operator delete(p);}
using namespace study;
int main(int argc,char** argv){
    @autoreleasepool {
        const bool shared=argc==2&&std::strcmp(argv[1],"--global")==0;
        assert(shared||argc==1);
        if(shared){
            NSString* home=NSHomeDirectory().stringByResolvingSymlinksInPath;
            NSString* parent=home.stringByDeletingLastPathComponent;
            NSString* root=parent.stringByDeletingLastPathComponent;
            auto env=NSProcessInfo.processInfo.environment;
            assert(([root isEqual:@"/tmp"]||[root isEqual:@"/private/tmp"])&&
                   [parent.lastPathComponent hasPrefix:@"chromi-au-realtime."]&&
                   [home.lastPathComponent isEqual:@"home"]&&
                   [home isEqual:[env[@"HOME"] stringByResolvingSymlinksInPath]]&&
                   [home isEqual:[env[@"CFFIXED_USER_HOME"] stringByResolvingSymlinksInPath]]);
        }
        auto proc=std::make_unique<Processor>(true);
        auto& library=Library::shared();
        if(shared){library.attach(*proc);library.prepare(*proc,48000);}
        else proc->prepare(48000);
        auto command=[&](int cc,int n){
            Command cmd{};cmd.event={cc,n};
            if(cc==live::Store)std::snprintf(cmd.name,sizeof cmd.name,"Slot %d",n);
            assert(shared?library.command(*proc,cmd):proc->command(cmd));
        };
        for(int i=0;i<128;i++){command(69,i);command(live::Store,i);}
        auto bank=shared?library.save(*proc,true):proc->save(true);
        auto second=std::make_unique<Processor>(true);
        if(shared){library.attach(*second);library.prepare(*second,96000);}
        unsigned blocks=0;
        std::atomic<bool> done{false};
        std::thread audio([&]{
            float a[256]{},b[256]{},c[256]{};
            for(int i=0;i<256;i++)a[i]=(i%23-11)/128.f;
            rendering=true;
            while(!done.load()||blocks<2048){
                unsigned n=32u<<(blocks%4);
                if(blocks%11==0)assert(proc->midi(0xc0,blocks%128,0,17));
                if(blocks%13==0)assert(proc->set(64,blocks%128,21));
                proc->process(a,a,b,c,n,false,0);
                for(unsigned i=0;i<n;i++)assert(std::isfinite(b[i])&&std::isfinite(c[i]));
                ++blocks;
            }
            rendering=false;
        });
        for(int i=0;i<96;i++){
            command(live::OrderChange,i%24);
            command(67,i);
            if(i%24==0){
                auto blob=shared?library.save(*proc,false):proc->save(false);
                assert(!blob.empty()&&(shared?library.restore(*proc,blob,false):proc->restore(blob,false)));
            }
            if(shared&&i%4==0){
                // The other project edits a name during playback, then restores it.
                Command cmd{};
                cmd.event={kRename,127};
                std::strcpy(cmd.name,i%8?"Slot 127":"Temporary");
                assert(library.command(*second,cmd));
            }
            Snapshot s{};proc->get(s);
            if(shared){
                assert(s.isGlobal(127)&&!s.isLegacy(127));
                assert(!std::strcmp(s.names[127],(i%8>=4)?"Slot 127":"Temporary"));
            }
            assert(s.view.p.valid()&&s.view.exists(127));
        }
        done.store(true);audio.join();
        proc->reset();
        assert(!allocs&&!frees&&bank==(shared?library.save(*proc,true):proc->save(true)));
        if(shared){library.detach(*second);library.detach(*proc);}
        std::printf("{\"status\":\"PASS\",\"blocks\":%u,\"concurrentGlobalRenames\":%d,\"edits\":192,\"roundtrips\":4,\"cppNew\":%u,\"cppDelete\":%u}\n",blocks,shared?24:0,allocs,frees);
    }
}
