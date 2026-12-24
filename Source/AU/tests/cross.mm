// Compiled with the corresponding Host.mm test helpers up to and including Unit.
} // anonymous namespace from Host.mm
int main(int argc,char** argv) {
    @autoreleasepool {
        CHECK(argc==3 && !useInstalledAU());
        auto component=loadLocal([NSString stringWithUTF8String:argv[1]]);
        NSString* file=[NSString stringWithUTF8String:argv[2]];
        Unit u(component);
        constexpr int ch=5;
        constexpr int slotA=12,slotB=127;
        constexpr const char* nameA=u8"临时甲";
        constexpr const char* nameB=u8"临时乙";
#if OLD_AU
        phase="store presets in Chromi " OLD_VERSION;
        u.init();
        u.command(kChannel,ch);
        auto bind=[&](int target){
            if constexpr(LEGACY_BOUND)u.command(live::Expression,target);
        };
        bind(70);
        u.command(70,24);u.command(69,37);
        u.command(live::Store,slotA,nameA);
        bind(69);
        u.command(70,88);u.command(69,76);
        u.command(live::Store,slotB,nameB);
        bind(70);
        u.command(70,96);u.command(69,51);
        u.render(64,true);
        NSError* error=nil;
        auto data=[NSPropertyListSerialization dataWithPropertyList:u.state() format:NSPropertyListBinaryFormat_v1_0 options:0 error:&error];
        CHECK(data && !error && [data writeToFile:file atomically:YES]);
#else
        phase="restore " OLD_VERSION " state into 1.7.1";
        auto data=[NSData dataWithContentsOfFile:file];
        CHECK(data);
        NSError* error=nil;
        id state=[NSPropertyListSerialization propertyListWithData:data options:NSPropertyListImmutable format:nullptr error:&error];
        CHECK([state isKindOfClass:NSDictionary.class] && !error);
        OK(u.load((NSDictionary*)state));u.init();u.render(64,true);
#endif
        auto pc=[&](int n){
            OK(MusicDeviceMIDIEvent(u.au,0xc0+ch-1,n,0,13));
            u.render(64,true);
        };
        auto cc=[&](int code,int value){
            OK(MusicDeviceMIDIEvent(u.au,0xb0+ch-1,code,value,11));
            u.render(64,true);
        };
        auto check=[&](int focus,int mix,int amount,int target){
            const auto s=u.read();
            CHECK(s.view.exists(slotA) && s.view.exists(slotB));
            CHECK(!std::strcmp(s.names[slotA],nameA) && !std::strcmp(s.names[slotB],nameB));
#if !OLD_AU
            CHECK(!s.libraryUnavailable && s.isLegacy(slotA) && s.isLegacy(slotB));
            CHECK(!s.isGlobal(slotA) && !s.isGlobal(slotB));
#endif
            CHECK(s.view.channel==ch && u.parameter(kChannel)==ch);
            CHECK(s.view.focus==focus && u.parameter(kProgram)==focus);
            CHECK(s.view.p.cc[70]==mix && u.parameter(70)==mix);
            CHECK(s.view.p.cc[69]==amount && u.parameter(69)==amount);
            cc(11,117);
#if OLD_AU && LEGACY_BOUND
            CHECK(u.parameter(target)==117 && u.read().view.p.cc[target]==117);
#else
            CHECK(u.parameter(target)!=117 && u.read().view.p.cc==s.view.p.cc);
            CHECK(u.parameter(70)==mix && u.parameter(69)==amount);
#endif
            cc(70,42);
            CHECK(u.parameter(70)==42 && u.read().view.p.cc[70]==42);
        };
        phase="current edit CC11";check(slotB,96,51,70);
        phase="first PC CC11";pc(slotA);check(slotA,24,37,70);
        phase="second PC CC11";pc(slotB);check(slotB,88,76,69);
#if !OLD_AU
        const int directMix=int(u.parameter(70));
        phase="restoring a project does not publish its bank";
        {
            Unit empty(component);empty.init();
            const auto s=empty.read();
            CHECK(!s.libraryUnavailable && !s.view.exists(slotA) && !s.view.exists(slotB));
        }
        phase="select legacy PC 12 and save current";
        u.command(live::SelectSlot,slotA);
        const auto selected=u.read();
        CHECK(selected.view.focus==slotA && selected.view.p.cc[70]==24 && selected.view.p.cc[69]==37);
        Command save{};
        save.event={live::Store,slotA,0,0,selected.view.recallRevision};
        save.guard(selected);
        std::strcpy(save.name,nameA);
        u.set(kCommand,save);
        const auto promoted=u.read();
        CHECK(!promoted.libraryUnavailable && promoted.isGlobal(slotA));
        CHECK(promoted.isLegacy(slotB) && !promoted.isGlobal(slotB));
        phase="fresh instance MIDI recall of migrated PC 12";
        Unit fresh(component);fresh.init();
        OK(MusicDeviceMIDIEvent(fresh.au,0xc0+ch-1,slotA,0,13));
        fresh.render(64,true);
        const auto recalled=fresh.read();
        CHECK(recalled.isGlobal(slotA) && !recalled.isLegacy(slotA));
        CHECK(!recalled.view.exists(slotB) && !recalled.isGlobal(slotB) && !recalled.isLegacy(slotB));
        CHECK(recalled.view.focus==slotA && fresh.parameter(kProgram)==slotA);
        CHECK(!std::strcmp(recalled.names[slotA],nameA) && fresh.parameter(70)==24 && fresh.parameter(69)==37);
        phase="PC 127 remains available only in the restored project";
        pc(slotB);
        CHECK(u.read().view.focus==slotB && u.parameter(70)==88 && u.parameter(69)==76);
        OK(MusicDeviceMIDIEvent(fresh.au,0xc0+ch-1,slotB,0,13));
        fresh.render(64,true);
        CHECK(fresh.read().view.focus==slotA && fresh.parameter(70)==24 && fresh.parameter(69)==37);
        std::printf(R"({"status":"PASS","from":"%s","to":"1.7.1","midiChannel":%d,"presets":[%d,%d],)"
                    R"("namesVerified":2,"currentEditVerified":true,"legacyCC11Responded":%d,"legacyCC11Ignored":%d,)"
                    R"("newCC11Ignored":3,"newDirectCC70Mix":%d,"legacySlots":[12,127],"restoreLeftGlobalEmpty":true,)"
                    R"("saveCurrentMigratedPC":12,"freshInstanceMidiPC":12,"projectOnlyPC":127,"hardware":false})" "\n",
                    OLD_VERSION,ch,slotA,slotB,LEGACY_BOUND?3:0,LEGACY_BOUND?0:3,directMix);
#endif
    }
    return 0;
}
