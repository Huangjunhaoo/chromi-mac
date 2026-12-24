// Compiled after Unit from Host.mm. No editor, DAW or hardware MIDI port.
static NSString* checkedHome(NSString* expected){
    phase="verify private test home before loading the AU";
    auto env=NSProcessInfo.processInfo.environment;
    CHECK([env[@"HOME"] isEqual:expected] && [env[@"CFFIXED_USER_HOME"] isEqual:expected]);
    // Foundation can return /tmp for a HOME spelled /private/tmp on macOS.
    NSString* home=expected.stringByResolvingSymlinksInPath;
    CHECK([NSHomeDirectory().stringByResolvingSymlinksInPath isEqual:home]);
    NSURL* support=[NSFileManager.defaultManager URLsForDirectory:NSApplicationSupportDirectory
                                                       inDomains:NSUserDomainMask].firstObject;
    CHECK([support.path.stringByResolvingSymlinksInPath isEqual:
           [home stringByAppendingPathComponent:@"Library/Application Support"]]);
    NSString* work=home.stringByDeletingLastPathComponent;
    NSString* root=work.stringByDeletingLastPathComponent;
    CHECK([home.lastPathComponent isEqual:@"home"]);
    CHECK([work.lastPathComponent hasPrefix:@"chromi-au-global."]);
    CHECK([root isEqual:@"/private/tmp"] || [root isEqual:@"/tmp"]);
    CHECK([home isEqual:expected.stringByStandardizingPath]);
    return home;
}

static NSData* readFile(NSString* path){
    NSData* data=[NSData dataWithContentsOfFile:path];
    CHECK(data.length>0);
    return data;
}

static void recall(Unit& u,int pc,int mix,const char* name){
    OK(MusicDeviceMIDIEvent(u.au,0xc0,pc,0,13));
    u.render(64,true);
    // Read the host parameter before any panel access can refresh the bank.
    CHECK(u.parameter(70)==mix && u.parameter(kProgram)==pc);
    const auto s=u.read();
    CHECK(s.view.exists(pc) && s.view.focus==pc && s.view.p.cc[70]==mix);
    CHECK(!std::strcmp(s.names[pc],name));
}

static void reject(Unit& u,const Command& cmd,NSString* path,NSData* expected){
    CHECK(AudioUnitSetProperty(u.au,kCommand,global,0,&cmd,sizeof cmd)!=noErr);
    CHECK([readFile(path) isEqualToData:expected]);
}

static void seed(AudioComponent component,NSString* project,NSString* bank){
    phase="save an empty project and then populate the shared library";
    Unit u(component,44100);u.init();
    const auto before=u.read();
    for(int pc=0;pc<chroma::programCount;pc++)CHECK(!before.view.exists(pc));
    u.command(70,41);
    CHECK([u.state() writeToURL:[NSURL fileURLWithPath:project] error:nil]);
    u.command(70,23);u.command(live::Store,0,u8"初版");
    u.command(70,91);u.command(live::Store,127,u8"远山");
    CHECK(readFile(bank).length>16);
}

static void update(AudioComponent component){
    phase="overwrite and rename in another process";
    Unit u(component);u.init();
    recall(u,0,23,u8"初版");
    u.command(70,75);u.command(live::Store,0,u8"新版");
    u.command(kRename,127,u8"远山 🎸");
}

static void observe(AudioComponent component,NSString* project,NSString* bank){
    phase="restore an older empty ClassInfo at 96 kHz";
    NSData* original=readFile(bank);
    NSDictionary* saved=[NSDictionary dictionaryWithContentsOfURL:[NSURL fileURLWithPath:project] error:nil];
    CHECK(saved);
    Unit player(component,96000);
    OK(player.load(saved));player.init();player.render(64,true);
    CHECK(player.parameter(70)==41 && player.read().rate==96000);
    recall(player,0,23,u8"初版");recall(player,127,91,u8"远山");
    CHECK([readFile(bank) isEqualToData:original]);

    Unit editing(component);editing.init();
    recall(editing,0,23,u8"初版");
    editing.command(70,57);
    Command pending{};pending.event={live::Store,0};pending.guard(editing.read());
    std::strcpy(pending.name,"Stale");

    phase="headless PC after a separate process updates the library";
    NSArray<NSString*>* args=NSProcessInfo.processInfo.arguments;
    NSTask* writer=[NSTask new];
    writer.executableURL=[NSURL fileURLWithPath:args[0]];
    writer.arguments=@[args[1],args[2],@"update"];
    CHECK([writer launchAndReturnError:nil]);
    [writer waitUntilExit];
    CHECK(writer.terminationReason==NSTaskTerminationReasonExit && writer.terminationStatus==0);
    [NSThread sleepForTimeInterval:2.0];
    // No panel queries, project loads or editor activity before the first PC.
    recall(player,0,75,u8"新版");recall(player,127,91,u8"远山 🎸");

    phase="another instance keeps its live edit and rejects stale writes";
    NSData* updated=readFile(bank);
    CHECK(![updated isEqualToData:original]);
    CHECK(editing.parameter(70)==57 && editing.parameter(kProgram)==0);
    reject(editing,pending,bank,updated);
    pending.event={kRename,0};
    reject(editing,pending,bank,updated);
    CHECK(editing.read().view.p.cc[70]==57 && editing.parameter(kProgram)==0);
    recall(editing,0,75,u8"新版");
    CHECK(player.parameter(70)==91 && player.parameter(kProgram)==127);
}

static void reopen(AudioComponent component,NSString* project,NSString* bank){
    phase="fresh process restores project without replacing shared programs";
    NSData* updated=readFile(bank);
    NSDictionary* saved=[NSDictionary dictionaryWithContentsOfURL:[NSURL fileURLWithPath:project] error:nil];
    CHECK(saved);
    Unit u(component,88200);u.init();OK(u.load(saved));u.render(64,true);
    CHECK(u.parameter(70)==41 && u.read().rate==88200);
    recall(u,127,91,u8"远山 🎸");recall(u,0,75,u8"新版");
    phase="project save keeps the active sound without copying global slots";
    auto checkSources=[&](bool withLegacy){
        const auto rack=u.read();
        CHECK(rack.isGlobal(0) && rack.isGlobal(127));
        for(int pc=0;pc<chroma::programCount;pc++)
            CHECK(rack.isLegacy(pc)==(withLegacy && pc==0));
    };
    checkSources(false);
    NSDictionary* globalEdit=u.state();
    u.command(70,31);
    OK(u.load(globalEdit));u.render(64,true);
    CHECK(u.parameter(70)==75);
    checkSources(false);

    phase="conflicting legacy slot stays available without replacing global PC";
    // The old named CCBK bank contains only slot 0, with a distinct sound.
    chroma::Session old;
    CHECK(old.prepare(48000,live::firstPatch()) && old.setCC(70,12) && old.store(0));
    chroma::Bank::Names labels{};
    labels[0]=u8"工程旧版";
    const auto bytes=chroma::Bank::encodeNamed(old,labels);
    CHECK(bytes.size()>16);
    CFDataRef legacy=CFDataCreate(nullptr,bytes.data(),bytes.size());
    CHECK(legacy);
    u.set(kBankData,legacy);
    CFRelease(legacy);
    auto checkConflict=[&]{
        checkSources(true);
        Command stale{};stale.event={kRecallLegacy,0};stale.guard(u.read());
        recall(u,127,91,u8"远山 🎸");
        reject(u,stale,bank,updated);
        CHECK(u.parameter(70)==91&&u.read().view.focus==127);
        u.command(kRecallLegacy,0);u.render(64,true);
        CHECK(u.read().view.focus==-1 && u.parameter(70)==12);
        recall(u,0,75,u8"新版");
        CHECK([readFile(bank) isEqualToData:updated]);
    };
    checkConflict();
    NSDictionary* mixed=u.state();
    OK(u.load(globalEdit));checkSources(false);
    OK(u.load(mixed));checkConflict();
    recall(u,127,91,u8"远山 🎸");
    CHECK([readFile(bank) isEqualToData:updated]);
}

static void interrupted(AudioComponent component,NSString* bank){
    phase="interrupted shared storage retains the live bank and recovers";
    NSString* previous=[bank.stringByDeletingLastPathComponent stringByAppendingPathComponent:@"Programs.previous.ccbk"];
    NSData* backup=readFile(previous);
    NSData* content=readFile(bank);
    Unit u(component);u.init();
    recall(u,0,75,u8"新版");
    auto manager=NSFileManager.defaultManager;
    NSString* held=[bank stringByAppendingString:@".offline"];
    CHECK([manager moveItemAtPath:bank toPath:held error:nil]);
    auto waitFor=[&](bool unavailable){
        for(int i=0;i<80;i++){
            if(u.read().libraryUnavailable==unavailable)return;
            [NSThread sleepForTimeInterval:.05];
        }
        CHECK(false);
    };
    waitFor(true);
    Command cmd{};cmd.event={live::Store,0};
    CHECK(AudioUnitSetProperty(u.au,kCommand,global,0,&cmd,sizeof cmd)!=noErr);
    CHECK(![manager fileExistsAtPath:bank] && [readFile(previous) isEqualToData:backup]);
    recall(u,127,91,u8"远山 🎸");
    CHECK([manager moveItemAtPath:held toPath:bank error:nil]);
    waitFor(false);
    recall(u,0,75,u8"新版");
    CHECK([readFile(bank) isEqualToData:content]);
}

static void damaged(AudioComponent component,NSString* bank){
    phase="a corrupt library must survive a failed store byte for byte";
    NSMutableData* corrupt=[readFile(bank) mutableCopy];
    static_cast<unsigned char*>(corrupt.mutableBytes)[corrupt.length-1]^=1;
    CHECK([corrupt writeToFile:bank atomically:YES]);
    {
        Unit u(component);u.init();
        Command cmd{};cmd.event={live::Store,0};std::strcpy(cmd.name,"Unsafe");
        reject(u,cmd,bank,corrupt);
        CHECK(u.read().libraryUnavailable);
    }
    CHECK([readFile(bank) isEqualToData:corrupt]);
}
} // anonymous namespace from Host.mm

int main(int argc,char** argv){
    @autoreleasepool {
        CHECK(argc==4);
        identity=argv[3];
        NSString* home=checkedHome([NSString stringWithUTF8String:argv[2]]);
        NSString* project=[home stringByAppendingPathComponent:@"empty.plist"];
        NSString* bank=[home stringByAppendingPathComponent:@"Library/Application Support/Chicken Chukka/Chromi/Programs.ccbk"];
        auto component=loadLocal([NSString stringWithUTF8String:argv[1]]);
        if(!std::strcmp(identity,"seed"))seed(component,project,bank);
        else if(!std::strcmp(identity,"observe"))observe(component,project,bank);
        else if(!std::strcmp(identity,"update"))update(component);
        else if(!std::strcmp(identity,"reopen"))reopen(component,project,bank);
        else if(!std::strcmp(identity,"interrupted"))interrupted(component,bank);
        else if(!std::strcmp(identity,"damaged"))damaged(component,bank);
        else return 64;
    }
    return 0;
}
