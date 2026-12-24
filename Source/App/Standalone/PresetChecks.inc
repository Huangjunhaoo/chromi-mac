// Exercise real editor widgets offscreen. Supply typed text and the modal
// response in test mode so no window is ordered in or device connected.
@interface CheckPanel:Panel {
@public
    NSString* typedText;
    NSString* initialName;
    NSString* acceptTitle;
    BOOL destructive;
}
@end
@implementation CheckPanel
-(NSModalResponse)presentNameDialog:(NSAlert*)dialog{
    NSTextField* text=(NSTextField*)dialog.accessoryView;
    initialName=text.stringValue;
    acceptTitle=dialog.buttons.firstObject.title;
    destructive=dialog.buttons.firstObject.hasDestructiveAction;
    if(!typedText)return NSAlertSecondButtonReturn;
    text.stringValue=typedText;typedText=nil;
    return NSAlertFirstButtonReturn;
}
@end
// Exercise actual menu rows and save commands, without showing a window,
// connecting audio hardware, or accessing an Application Support folder.
static bool presetChecks(NSString* folder){
    CheckPanel* v=[[CheckPanel alloc]initWithFrame:R(0,0,W,H)];v->testMode=true;
    auto& rack=v->rack;
    auto& view=rack.view;
    auto draw=[&](NSString* file){
        NSImage* image=[[NSImage alloc]initWithSize:NSMakeSize(W,H)];
        [image lockFocusFlipped:YES];[v render];[image unlockFocus];
        if(file)writeBitmap([[NSBitmapImageRep alloc]initWithData:image.TIFFRepresentation],
                           [folder stringByAppendingPathComponent:file]);
    };
    draw(nil);
    const auto choose=[v atPoint:NSMakePoint(935,104)],copy=[v atPoint:NSMakePoint(1095,104)];
    const auto prev=[v atPoint:NSMakePoint(817,104)],next=[v atPoint:NSMakePoint(1032,104)];
#define CHECK_PRESET(x) do{if(!(x)){std::fprintf(stderr,"preset check failed line %d: %s\n",__LINE__,#x);return false;}}while(0)
    CHECK_PRESET(choose.kind==Presets&&copy.kind==Write&&prev.kind==PrevPC&&next.kind==NextPC);
    CHECK_PRESET(v->pc==-1&&view.p.cc==live::firstPatch().cc);
    NSMenu* m=[v menuForHit:choose];
    auto find=[&](NSMenu* menu,int code)->NSMenuItem*{
        for(NSMenuItem* row in menu.itemArray)if(row.representedObject){
            Hit h{};[row.representedObject getValue:&h size:sizeof h];
            if(h.val==code)return row;
        }
        return nil;
    };
    auto user=[&](NSMenu* menu,int pc)->NSMenuItem*{
        for(NSMenuItem* row in menu.itemArray)if(row.submenu){
            if(auto result=find(row.submenu,pc))return result;
        }
        return nil;
    };
    auto trigger=[&](NSMenuItem* row){
        return row&&row.enabled&&row.target==v&&row.action==@selector(selectAction:)&&
               [NSApp sendAction:row.action to:row.target from:row];
    };
    const auto rename=[&](){return trigger(find([v menuForHit:choose],v->pc));};
    const auto saveCurrent=[&](){return trigger([[v menuForHit:copy] itemWithTitle:@"保存当前"]);};
    CHECK_PRESET(m.numberOfItems==9&&![[v menuForHit:copy] itemWithTitle:@"保存当前"].enabled);
    CHECK_PRESET(!view.slots[0]&&!view.slots[1]&&v->library.pristine());
    CHECK_PRESET(![v renameSlot:0 name:@"空位"]&&![v renameSlot:128 name:@"越界"]);
    [v act:prev];CHECK_PRESET(v->pc==127);
    [v act:next];CHECK_PRESET(v->pc==0);
    NSMenu* destinations=[[v menuForHit:copy] itemWithTitle:@"另存为…"].submenu;
    CHECK_PRESET(destinations.numberOfItems==9);
    for(int first=0;first<128;first+=16){
        NSString* expected=[NSString stringWithFormat:@"PC %d–%d",first,first+15];
        for(NSMenu* menu in @[m,destinations]){
            auto row=[menu itemAtIndex:1+first/16];
            CHECK_PRESET([row.title isEqualToString:expected]&&row.submenu.numberOfItems==16);
            for(int k=0;k<16;k++){
                NSString* text=[NSString stringWithFormat:@"PC %d  空",first+k];
                CHECK_PRESET([[[row.submenu itemAtIndex:k] title] isEqualToString:text]);
            }
        }
    }
    for(int i=0;i<128;i++){
        auto pick=user(m,i);
        auto save=user(destinations,i);
        CHECK_PRESET(pick&&save&&[pick.title isEqualToString:save.title]&&[pick.title hasPrefix:slot(i)]);
        CHECK_PRESET(trigger(pick)&&v->pc==i);
    }
    CHECK_PRESET(!view.writes&&v->library.pristine());
    CHECK_PRESET(trigger(user(m,0)));
    [v issue:69 value:82];
    CHECK_PRESET(saveCurrent()); // cancel
    CHECK_PRESET(!view.exists(0)&&v->library.pristine()&&[v->acceptTitle isEqualToString:@"保存"]);
    v->typedText=@"  初稿  ";CHECK_PRESET(saveCurrent());
    CHECK_PRESET(view.exists(0)&&v->pc==0&&view.writes==1&&[[v nameForSlot:0] isEqualToString:@"初稿"]);
    [v issue:69 value:37];[v issue:live::OrderChange value:17];
    const auto saved=chroma::Bank::encode(rack.offline());
    CHECK_PRESET(rename()); // cancel
    CHECK_PRESET([v->initialName isEqualToString:@"初稿"]&&[[v nameForSlot:0] isEqualToString:@"初稿"]);
    v->typedText=@"清晨 🎸";CHECK_PRESET(rename());
    CHECK_PRESET([v->acceptTitle isEqualToString:@"确定"]&&!v->destructive);
    CHECK_PRESET([[v labelForSlot:0] isEqualToString:@"PC 0  清晨 🎸"]);
    CHECK_PRESET(view.p.cc[69]==37&&view.p.order==live::orderFor(17)&&view.writes==1);
    CHECK_PRESET(chroma::Bank::encode(rack.offline())==saved);
    CHECK_PRESET(![v renameSlot:0 name:@"坏\n名字"]);
    CHECK_PRESET(![v renameSlot:0 name:[@"音" stringByPaddingToLength:81 withString:@"音" startingAtIndex:0]]);
    CHECK_PRESET([[v nameForSlot:0] isEqualToString:@"清晨 🎸"]);
    m=[v menuForHit:choose];
    CHECK_PRESET([user(m,0).title containsString:@"清晨 🎸"]);
    NSMenu* saveAs=[[v menuForHit:copy] itemWithTitle:@"另存为…"].submenu;
    CHECK_PRESET(!user(saveAs,0).enabled);
    CHECK_PRESET(saveAs&&user(saveAs,127));
    v->typedText=@"夜雨";CHECK_PRESET(trigger(user(saveAs,127)));
    CHECK_PRESET(view.writes==2&&view.exists(127)&&v->pc==127&&[[v nameForSlot:127] isEqualToString:@"夜雨"]);
    CHECK_PRESET([[v labelForSlot:127] isEqualToString:@"PC 127  夜雨"]);
    draw(@"PC127.png");
    CHECK_PRESET(rename());CHECK_PRESET([v->initialName isEqualToString:@"夜雨"]&&!v->destructive);
    CHECK_PRESET(saveCurrent());CHECK_PRESET(v->destructive&&[v->acceptTitle isEqualToString:@"覆盖 PC 127"]);
    CHECK_PRESET(trigger(user(m,0))&&view.p.cc[69]==82&&view.p.order==live::orderFor(0));
    draw(@"Named.png");
    CHECK_PRESET(saveCurrent()); // occupied and cancelled
    CHECK_PRESET(v->destructive&&[v->acceptTitle isEqualToString:@"覆盖 PC 0"]&&view.writes==2);
    CHECK_PRESET([v->initialName isEqualToString:@"清晨 🎸"]);
    [v issue:69 value:51];v->typedText=@"新名字";CHECK_PRESET(saveCurrent());
    CHECK_PRESET(view.writes==3&&[[v nameForSlot:0] isEqualToString:@"新名字"]);
    [v act:prev];CHECK_PRESET(v->pc==127&&view.p.cc[69]==37);
    [v act:next];CHECK_PRESET(v->pc==0&&view.p.cc[69]==51);
    CHECK_PRESET([v renameSlot:0 name:@"   "]&&[[v labelForSlot:0] containsString:@"未命名"]);
    v->lockedBank=true;CHECK_PRESET(![v renameSlot:0 name:@"禁止写入"]);
    v->lockedBank=false;
    // A recall can displace the Store result within the same callback.
    rack.beforeStart();v->running=true;
    auto process=[&](){
        float in[64]={},l[64],r[64];
        live::Rack::process(&rack,in,in,l,r,64);rack.poll();[v checkMessages];
    };
    auto store=[&](int target,NSString* name){
        return [v saveSlot:target name:name revision:view.recallRevision];
    };
    CHECK_PRESET(store(3,@"春风")&&!store(4,@"重复")&&v->pendingSave);
    CHECK_PRESET(![v nameForSlot:3].length&&!view.exists(3));
    [v issue:live::Recall value:127];process();process();
    CHECK_PRESET(!v->pendingSave&&v->pc==127&&view.exists(3)&&[[v nameForSlot:3] isEqualToString:@"春风"]);
    CHECK_PRESET([[v nameForSlot:127] isEqualToString:@"夜雨"]);
    // A queued recall before Store must not save another program to this slot.
    [v issue:live::Recall value:0];CHECK_PRESET(store(3,@"不应写入"));process();
    CHECK_PRESET(!v->pendingSave&&view.saveError==3&&[[v nameForSlot:3] isEqualToString:@"春风"]);
    [v issue:80 value:127];CHECK_PRESET(store(4,@"失败"));[v issue:live::Recall value:127];process();
    CHECK_PRESET(!v->pendingSave&&view.saveError==1&&!view.exists(4)&&![v nameForSlot:4].length);
    while(rack.post({live::Channel,0},true)){}
    CHECK_PRESET(!store(4,@"队列满")&&!v->pendingSave);
    v->running=false;rack.afterStop();[v checkMessages];
    rack.beforeStart();v->running=true;
    CHECK_PRESET(store(20,@"停机保存"));
    v->running=false;rack.afterStop();[v checkMessages];
    CHECK_PRESET(!v->pendingSave&&view.exists(20)&&[[v nameForSlot:20] isEqualToString:@"停机保存"]);
    CHECK_PRESET(!v->library.busy()&&!v->waiting&&!v->timer&&!v.window);
    // Use four enabled modules as a test fixture. No built-in presets.
    for(int i=0;i<4;i++)[v issue:16+i value:0];
    [v issue:live::OrderChange value:23];draw(nil);
    auto group=[v atPoint:NSMakePoint(732,106)];
    auto dual=[v atPoint:NSMakePoint(861,652)];
    auto master=[v atPoint:NSMakePoint(1008,632)];
    auto active=[&](){
        unsigned bits=0;
        for(int i=0;i<4;i++)if(view.p.enabled(i))bits|=1u<<i;
        return bits;
    };
    CHECK_PRESET(group.kind==Aux&&dual.id==live::Dual&&master.kind==Bye);
    auto fits=[](NSString* title,const Hit& h,CGFloat margins){
        auto font=[NSFont systemFontOfSize:12 weight:NSFontWeightBold];
        return ceil([title sizeWithAttributes:@{NSFontAttributeName:font}].width)<=h.rect.size.width-margins;
    };
    auto labelMatches=[&](NSString* text){
        return [keepActionTitle(view.p) isEqualToString:text]&&fits(text,dual,6);
    };
    auto midiHit=[v atPoint:NSMakePoint(608,104)];
    CHECK_PRESET(midiHit.kind==MidiPanel&&fits(@"MIDI ●",midiHit,34));
    CHECK_PRESET(!NSIntersectsRect(midiHit.rect,group.rect)&&fits(keepMenuTitle,group,34));
    CHECK_PRESET([keepMenuTitle isEqualToString:@"选择保留模块"]);
    NSMenu* modules=[v menuForHit:group];
    CHECK_PRESET(modules.numberOfItems==6);
    for(int i=0;i<4;i++){
        NSMenuItem* row=[modules itemAtIndex:i];
        CHECK_PRESET([row.title containsString:moduleDescriptions[i]]&&[row.title containsString:names[i]]);
        CHECK_PRESET((row.state==NSControlStateValueOn)==(i<2));
    }
    CHECK_PRESET(view.p.dualMask==3&&active()==15&&view.p.master());
    CHECK_PRESET(labelMatches(@"只留所选"));
    draw(nil);
    [v act:dual];CHECK_PRESET(active()==3&&view.p.master());
    CHECK_PRESET(labelMatches(@"恢复原状"));
    CHECK_PRESET([[[v menuForHit:group] itemAtIndex:5].title containsString:@"恢复原状"]);
    draw(nil);
    CHECK_PRESET(trigger([[v menuForHit:group] itemAtIndex:2])&&active()==7);
    [v act:dual];CHECK_PRESET(active()==15&&view.p.dualBits==0);
    [v act:dual];CHECK_PRESET(active()==7);
    CHECK_PRESET(trigger([[v menuForHit:group] itemAtIndex:2])&&active()==3);
    [v act:master];CHECK_PRESET(!view.p.master()&&active()==3&&labelMatches(@"开启效果"));
    draw(nil); // The master hit now sends the opposite CC91 value.
    [v act:[v atPoint:NSMakePoint(1008,632)]];CHECK_PRESET(view.p.master()&&active()==3);
    [v act:dual];CHECK_PRESET(active()==15&&labelMatches(@"只留所选"));
    auto change=[&](int i){return trigger([[v menuForHit:group] itemAtIndex:i]);};
    CHECK_PRESET(change(1)&&view.p.dualMask==1&&active()==15);
    [v issue:106 value:0];[v act:dual];CHECK_PRESET(active()==1);
    [v act:dual];CHECK_PRESET(active()==7);
    CHECK_PRESET(change(0)&&view.p.dualMask==0&&labelMatches(@"关闭效果"));
    [v act:dual];CHECK_PRESET(!view.p.master()&&labelMatches(@"开启效果"));
    [v act:dual];CHECK_PRESET(view.p.master()&&active()==7);
    CHECK_PRESET(change(0)&&change(1)&&change(2)&&change(3)&&view.p.dualMask==0);
    CHECK_PRESET(view.p.order==live::orderFor(23)&&labelMatches(@"关闭效果"));
    // Re-selecting the current interface must not route output back to 1/2.
    v->devices={{1,"Test",4,4,48000,128},{2,"Test B",2,2,44100,512}};
    v->device=0;v->inL=2;v->inR=3;v->outL=2;
    NSMenu* deviceMenu=[v menuForHit:{NSZeroRect,DeviceList,0,0}];
    CHECK_PRESET(trigger([deviceMenu itemAtIndex:0])&&v->inL==2&&v->inR==3&&v->outL==2);
    CHECK_PRESET(trigger([deviceMenu itemAtIndex:1])&&v->device==1&&!v->inL&&v->inR==-1&&!v->outL);
    [v act:{NSZeroRect,Tap,0,0}];CHECK_PRESET(v->tClick>0);
    [v stop];CHECK_PRESET(v->tClick==0);
    rack.beforeStart();v->running=true;
    [v choosePC:0];[v choosePC:1];process();
    CHECK_PRESET(v->pc==1&&!view.exists(1)&&!v->pendingSelection);
    const bool wasOn=view.p.master(),wasTrails=view.p.trails,wasEnabled=view.p.enabled(0);
    const int wasRoute=view.route;
    for(int i=0;i<2;i++){
        [v act:master];[v act:{NSZeroRect,Trails,0,0}];
        [v act:{NSZeroRect,Power,0,0}];[v act:{NSZeroRect,Route,83,0}];
    }
    process();
    CHECK_PRESET(view.p.master()==wasOn&&view.p.trails==wasTrails&&view.p.enabled(0)==wasEnabled&&view.route==wasRoute);
    v->clockTicks=0;rack.input.store(11000);rack.output.store(0);rack.overload.store(1);
    [v updateUI];CHECK_PRESET(v->clip>0&&v->clipIn>0&&v->clipOut==0);
    v->clipIn=0;rack.input.store(0);rack.output.store(10000);rack.overload.store(1);
    [v updateUI];CHECK_PRESET(v->clip>0&&v->clipIn==0&&v->clipOut>0);
    [v status:@"已开始监听"];[v stop];
    CHECK_PRESET(!v->running&&!v->message.length&&!v->clip&&!v->clipIn&&!v->clipOut);
    std::puts("PASS live_group=1 same_device=1 stop_tap=1 rapid_switches=4 independent_meters=2 offline");
    std::puts("PASS chinese_names=4 menu_labels=4 switch_labels=4 fit=1 offline");
    std::puts("PASS meters=2 route_menu=0 group=1 dual=1 master=1 manual_off=1 offline");
    std::puts("PASS builtins=0 browse=128 saveTargets=128 rename=1 cancel=1 overwrite=1 copy=1 stale=1 coalesced=1 failed=1 queue=1 stop=1 offline");
#undef CHECK_PRESET
    return true;
}
