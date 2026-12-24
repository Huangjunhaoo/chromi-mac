// Cocoa editor for Chromi. Only the Audio Unit owns DSP and project data.
#import <Cocoa/Cocoa.h>
#import <AudioToolbox/AUCocoaUIView.h>
#import <AudioToolbox/AudioUnitUtilities.h>
#include "Protocol.hpp"
#include "../Standalone/Face.inc"
#include "../Standalone/BlockDrag.inc"
using namespace face;
namespace {
// End just below the control row. At 10/11 scale this gives a 1040 × 624 AU.
constexpr double panelHeight=686.4;
enum Extra {Follow=500, SaveAs};
struct MenuAction { Hit hit; study::Command original; };
int parameterID(int code,int value){
    if((code>=16&&code<=19)||(code>=64&&code<=79)||code==83||code==84||code==91||
       (code>=103&&code<=106)||code==live::Trails||code==live::Speed||code==live::OrderChange||
       code==live::Channel||code==live::Mask||code==study::kFollow)return code;
    switch(code){
        case live::FlipModule:return 103+value;
        case live::FlipMaster:return 91;
        case live::FlipCapture:return 83;
        case live::FlipTrails:return live::Trails;
        case live::FlipKeep:return live::Mask;
        case live::SelectSlot:case live::Recall:case live::Store:return study::kProgram;
        case 93:return live::Speed;
    }
    return -1;
}
void gesture(AudioUnit unit,int code,bool on){
    if(!unit||code<0)return;
    AudioUnitEvent evt{};
    evt.mEventType=on?kAudioUnitEvent_BeginParameterChangeGesture:kAudioUnitEvent_EndParameterChangeGesture;
    evt.mArgument.mParameter={unit,UInt32(code),kAudioUnitScope_Global,0};
    AUEventListenerNotify(nullptr,nullptr,&evt);
}
void notify(AudioUnit unit,UInt32 code){
    AudioUnitParameter param{unit,code,kAudioUnitScope_Global,0};
    AUParameterListenerNotify(nullptr,nullptr,&param);
}
}
@interface CSStudyPanel:NSView {
    AudioUnit unit;
    study::Snapshot rack;
    std::vector<Hit> hits;
    int pc,wheelCode,wheelValue,dragParameter;
    double tMessage,lastWheel,originY,originValue;
    float peakIn,peakOut,clipIn,clipOut;
    unsigned dragRevision,wheelRevision;
    NSString* message;
    NSTimer* timer;
    Hit drag;
    BlockDrag moving;
    chroma::Order drawnOrder;
}
-(instancetype)initWithUnit:(AudioUnit)au frame:(NSRect)r;
-(void)cancelMove;
-(void)finishDrag;
-(BOOL)refresh;
-(void)status:(NSString*)text;
-(void)act:(Hit)hit;
-(void)popup:(Hit)hit;
-(NSString*)labelForSlot:(int)target;
@end
@implementation CSStudyPanel
-(instancetype)initWithUnit:(AudioUnit)au frame:(NSRect)r{
    if((self=[super initWithFrame:r])){
        unit=au;pc=wheelCode=dragParameter=-1;
        [self setBoundsSize:NSMakeSize(W,panelHeight)];
        if(![self refresh])return nil;
    }
    return self;
}
-(void)finishDrag{
    int prior=dragParameter;dragParameter=-1;drag={};
    gesture(unit,prior,false);
}
-(void)dealloc{
    [timer invalidate];
    [NSNotificationCenter.defaultCenter removeObserver:self];
}
-(void)viewWillMoveToWindow:(NSWindow*)host{
    [self cancelMove];[self finishDrag];
    [timer invalidate];timer=nil;
    [NSNotificationCenter.defaultCenter removeObserver:self name:NSWindowDidResignKeyNotification object:nil];
    [super viewWillMoveToWindow:host];
}
-(void)viewDidMoveToWindow{
    [super viewDidMoveToWindow];
    if(!self.window||timer||!unit)return;
    [NSNotificationCenter.defaultCenter addObserver:self selector:@selector(resign:)
        name:NSWindowDidResignKeyNotification object:self.window];
    __weak CSStudyPanel* weak=self;
    timer=[NSTimer timerWithTimeInterval:1./30 repeats:YES block:^(NSTimer* t){
        CSStudyPanel* panel=weak;
        if(!panel){[t invalidate];return;}
        if(panel.window.isVisible&&!panel.isHiddenOrHasHiddenAncestor)[panel refresh];
    }];
    [NSRunLoop.mainRunLoop addTimer:timer forMode:NSRunLoopCommonModes];
    [self refresh];
}
-(void)resign:(NSNotification*)note{(void)note;[self cancelMove];[self finishDrag];}
-(BOOL)isFlipped{return YES;}
-(void)setFrameSize:(NSSize)size{
    if(!NSEqualSizes(self.frame.size,size)){[self cancelMove];if(unit)[self finishDrag];}
    [super setFrameSize:size];[self setBoundsSize:NSMakeSize(W,panelHeight)];
}
-(BOOL)refresh{
    if(!unit)return NO;
    study::Snapshot next{};
    UInt32 n=sizeof next;
    if(AudioUnitGetProperty(unit,study::kPanel,kAudioUnitScope_Global,0,&next,&n)!=noErr||n!=sizeof next)return NO;
    const bool replaced=rack.epoch!=next.epoch;
    const bool changed=rack.view.changes!=next.view.changes;
    // Hosts may suspend processing without sending any final silent buffers.
    const bool freshMeters=next.renderSerial!=rack.renderSerial;
    if(moving.armed()&&(replaced||!moving.current(next.view)))[self cancelMove];
    if(drag.kind&&(replaced||dragRevision!=next.view.recallRevision))[self finishDrag];
    if(replaced)wheelCode=-1;
    rack=next;
    pc=rack.view.focus;
    const double now=NSProcessInfo.processInfo.systemUptime;
    if(now>tMessage)message=nil;
    if(changed&&rack.view.error==2)[self status:[NSString stringWithFormat:@"%@ 没有预设",slot(rack.view.missing)]];
    else if(changed&&rack.view.recalled>=0&&pc>=0)[self status:[@"已载入  " stringByAppendingString:[self labelForSlot:pc]]];
    const float in=freshMeters?rack.peakIn:0.f,out=freshMeters?rack.peakOut:0.f;
    peakIn=std::max(peakIn*.82f,in);peakOut=std::max(peakOut*.82f,out);
    clipIn=in>=1.f?1.5f:std::max(0.f,clipIn-.0333f);
    clipOut=out>=1.f?1.5f:std::max(0.f,clipOut-.0333f);
    self.needsDisplay=YES;
    return YES;
}
-(BOOL)post:(live::Event)event name:(NSString*)name{
    if(!unit)return NO;
    study::Command cmd{};cmd.event=event;
    if(event.cc==live::Store||event.cc==study::kRename||event.cc==study::kRecallLegacy)cmd.guard(rack);
    if(name&&![name getCString:cmd.name maxLength:sizeof cmd.name encoding:NSUTF8StringEncoding]){
        [self status:@"预设名称无效，请缩短后重试。"];return NO;
    }
    const int pid=parameterID(event.cc,event.value);
    const bool once=pid>=0&&pid!=dragParameter;
    if(once)gesture(unit,pid,true);
    OSStatus result=AudioUnitSetProperty(unit,study::kCommand,kAudioUnitScope_Global,0,&cmd,sizeof cmd);
    if(!result){
        if(pid>=0)notify(unit,UInt32(pid));
        if(pid<0||pid==study::kProgram||(event.cc>=16&&event.cc<=19)||event.cc==live::FlipKeep)
            notify(unit,kAUParameterListener_AnyParameter);
    }
    if(once)gesture(unit,pid,false);
    const BOOL current=[self refresh];
    const bool writing=event.cc==live::Store||event.cc==study::kRename;
    if(writing&&current&&rack.libraryUnavailable){
        [self status:@"全局预设库不可用，无法确认保存。请检查预设文件和访问权限。"];
        return NO;
    }
    if(result){
        if(event.ifRecallRevision&&event.ifRecallRevision!=rack.view.recallRevision)
            [self status:@"已切换音色，本次操作已取消。"];
        else if(event.ifOrderRevision&&event.ifOrderRevision!=rack.view.orderRevision)
            [self status:@"模块顺序已变化，请重新拖动。"];
        else if(writing)
            [self status:@"全局预设未更新，请重新选择编号后再试。"];
        else [self status:@"插件未接受本次操作，请稍后重试。"];
        return NO;
    }
    if(!current)[self status:@"插件已接收操作，等待同步界面。"];
    return current;
}
-(void)issue:(int)code value:(int)v revision:(unsigned)revision{
    [self post:{code,v,0,0,revision} name:nil];
}
-(void)issue:(int)code value:(int)v{[self issue:code value:v revision:0];}
-(void)resetCursorRects{
    [super resetCursorRects];
    if(moving.lifted)[self addCursorRect:self.bounds cursor:NSCursor.closedHandCursor];
    else for(int slot=0;slot<4;++slot)[self addCursorRect:gripRect(slot) cursor:NSCursor.openHandCursor];
}
-(void)registerHit:(NSRect)area type:(int)kind key:(int)code value:(int)v{
    hits.push_back({area,kind,code,v});
}
-(void)render{
    hits.clear();
    const auto& s=rack.view;
    const auto& p=s.p;
    auto add=[&](NSRect r,int type,int key=0,int val=0){[self registerHit:r type:type key:key value:val];};
    auto button=[&](NSRect r,NSString* title,int kind,int key,int val,Color bg,Color fg,double size=12.,bool menu=false){
        plate(r,bg,6);double pad=menu?11:3;
        txt(title,R(r.origin.x+pad,r.origin.y,r.size.width-pad-(menu?23:3),r.size.height),size,fg,2,menu?-1:0);
        if(menu)txt(@"⌄",R(NSMaxX(r)-25,r.origin.y-2,20,r.size.height),13,fg,2);
        add(r,kind,key,val);
    };
    auto label=[&](double x,double y,double w,NSString* t,Color fg=dim){txt(t,R(x,y,w,16),10.5,fg,2,-1,.8);};
    auto knob=[&](double x,double y,int cc,NSString* title,Color color,bool back=false){
        dial(x,y,p.cc[cc],title,color,back);
        add(R(x-49,y-34,98,84),Knob,cc);
    };
    plate(R(0,0,W,panelHeight),paper);
    plate(R(0,0,W,77),coal);
    mark(24,23,40);
    txt(@"Chromi",R(78,9,135,33),27,light,2,-1,.4);
    txt(@"AU   /   1.7.1",R(79,39,142,20),11,dim,2,-1,.5);
    add(R(20,10,186,56),Info);
    const bool clip=clipIn>0||clipOut>0;
    NSString* notice=clip?@"检测到削顶，请降低输入或模块电平":message;
    if(notice.length)txt(notice,R(226,23,536,31),12,clip?0xffab8a:light,1);
    NSString* channel=s.channel?[NSString stringWithFormat:@"MIDI CH %d",s.channel]:@"MIDI CH 全部";
    button(R(783,23,118,31),channel,MidiPanel,0,0,green,ink,12,true);
    button(R(911,23,129,31),keepMenuTitle,Aux,0,0,p.dualBits?hues[1]:light,ink,12,true);
    button(R(1050,23,71,31),@"SYNC",Follow,0,0,rack.follow?green:rim,rack.follow?ink:light,12);
    plate(R(0,77,W,58),0xe2dfd2);
    auto level=[](int x,NSString* title,float peak,float over){
        constexpr int width=363;
        txt(title,R(x,84,110,16),10.5,ink,2,-1,.8);
        NSString* dB=peak>1e-6f?[NSString stringWithFormat:@"%.1f dB",20*std::log10(peak)]:@"— dB";
        txt(dB,R(x+width-127,84,127,16),11,ink,3,1);
        meter(R(x,108,width,10),peak,over>0);
    };
    level(23,@"IN   ·   输入",peakIn,clipIn);level(410,@"OUT   ·   输出",peakOut,clipOut);
    line(789,89,789,121,0xbebbb1);
    const bool preview=moving.preview();
    const auto order=preview?moving.proposal():p.order;
    drawnOrder=order;
    button(R(805,90,28,32),@"‹",PrevPC,0,0,light,ink,18);
    button(R(836,90,180,32),[self labelForSlot:pc],Presets,0,0,pc<0?green:light,ink,12,true);
    button(R(1019,90,28,32),@"›",NextPC,0,0,light,ink,18);
    button(R(1054,90,67,32),@"保存…",Write,0,0,ink,light,13);
    auto drawBlock=[&](int slotIndex,bool raised){
        const double x=blockLeft(slotIndex);
        const int i=order[slotIndex];
        const bool active=p.enabled(i);
        Color accent=hues[i];
        if(raised){
            [NSGraphicsContext saveGraphicsState];
            auto tr=[NSAffineTransform transform];[tr translateXBy:moving.left()-x yBy:-6];[tr concat];
            [NSGraphicsContext saveGraphicsState];
            auto shadow=[NSShadow new];
            shadow.shadowColor=col(coal,.30);shadow.shadowBlurRadius=14;
            shadow.shadowOffset=NSMakeSize(0,-7);[shadow set];
            plate(R(x,148,264,400),light,10);
            [NSGraphicsContext restoreGraphicsState];
        }else plate(R(x,150,264,400),0xc8c6b9,10);
        plate(R(x,148,264,400),light,10);
        plate(R(x,148,264,43),accent,10);plate(R(x,176,264,15),accent);
        grip(x);
        txt(num(slotIndex+1),R(x+24,155,19,28),12,ink,3);
        txt(names[i],R(x+48,154,141,30),16,ink,2,-1,.5);
        plate(R(x+192,158,60,22),active?ink:light,11);
        disc(x+(active?240:204),169,6.6,active?accent:sub);
        txt(active?@"ON":@"OFF",R(x+(active?197:211),158,37,22),10,active?light:ink,2);
        add(gripRect(slotIndex),Move,i,slotIndex);
        add(R(x+185,148,79,43),Power,i);
        for(int k=0;k<5;k++){
            int y=198+k*29;
            bool sel=p.effect(i)==k;
            NSRect item=R(x+10,y,244,27);
            if(sel)plate(item,active?coal:0xe7e5d9,5);
            disc(x+25,y+13.5,3.7,sel?accent:0xd3d2c6);
            txt(sounds[i][k],R(x+42,y,171,27),12.5,sel&&active?light:ink,sel?2:1,-1,.6);
            txt([NSString stringWithFormat:@"0%d",k+1],R(x+210,y,32,27),10.5,sel&&active?accent:sub,3,1);
            add(item,Send,16+i,22*k);
        }
        line(x+15,351,x+249,351,0xdad8c9);
        if(i!=3){
            knob(x+70,396,64+i*2,i==0?@"TILT":i==1?@"RATE":@"TIME",accent);
            knob(x+194,396,65+i*2,@"AMOUNT",accent);
            knob(x+70,487,72+i*2,i==0?@"SENS":@"DRIFT",accent);
            knob(x+194,487,73+i*2,i==2?@"WET LEVEL":@"LEVEL",accent);
        }else{
            knob(x+70,396,71,@"AMOUNT",accent);knob(x+194,396,79,@"LEVEL",accent);
            txt(@"FILTER STYLE",R(x+10,459,244,22),10.5,sub,2,0,1.2);
            for(int k=0;k<3;k++)button(R(x+21+k*75,490,72,32),(@[@"LPF",@"TILT",@"HPF"])[k],Filter,84,k*44,p.style()==k?accent:0xeceade,ink);
        }
        if(raised)[NSGraphicsContext restoreGraphicsState];
    };
    for(int position=0;position<4;++position){
        if(preview && position==moving.to)landing(position,hues[order[position]]);
        else drawBlock(position,false);
        if(position!=3){
            const double x=blockLeft(position)+271;
            line(x-2,166,x+1,169,sub,1.6,.8);
            line(x+1,169,x-2,172,sub,1.6,.8);
        }
    }
    if(preview)drawBlock(moving.to,true);
    plate(R(0,565,W,panelHeight-565),coal);
    auto blackButton=[&](int x,int y,int w,NSString* text,int kind,int key,int val,bool on=false){
        button(R(x,y,w,31),text,kind,key,val,on?green:rim,on?ink:light);
    };
    label(24,580,124,@"TEMPO");
    txt(p.bpm>0?[NSString stringWithFormat:@"%.1f",p.bpm]:@"FREE",R(22,597,109,35),25,green,3,-1);
    add(R(21,577,125,57),Clock);
    blackButton(23,638,116,@"TAP",Tap,0,0);
    line(157,582,157,665,rim);
    label(176,580,165,@"GESTURE  /  手势");
    blackButton(175,601,74,@"录制",Gesture,80,127,s.gesture==2);
    blackButton(254,601,74,@"循环",Gesture,80,0,s.gesture==1);
    blackButton(175,638,153,@"清除手势",Gesture,81,0);
    line(348,582,348,665,rim);
    label(367,580,173,@"CAPTURE  /  录放");
    blackButton(366,601,79,@"录制",Loop,82,127,s.loop==2);
    blackButton(450,601,79,@"播放",Loop,82,70,s.loop==1);
    blackButton(366,638,79,@"清除",Loop,82,0);
    blackButton(450,638,79,s.route?@"PRE":@"POST",Route,83,s.route?0:127);
    line(552,582,552,665,rim);
    knob(621,619,70,@"MIX",green,true);knob(735,619,78,@"FX LEVEL",green,true);
    line(802,582,802,665,rim);
    label(824,579,95,@"BYPASS");
    blackButton(823,601,93,@"TRAILS",Trails,0,0,p.trails);
    blackButton(823,638,93,keepActionTitle(p),Send,live::Dual,0,p.master()&&p.dualBits);
    button(R(935,585,186,84),p.master()?@"FX   ON":@"BYPASS",Bye,91,p.master()?0:127,p.master()?green:0xe3ae99,ink,19);
}
-(void)drawRect:(NSRect)dirtyRect{(void)dirtyRect;[self render];}

-(void)status:(NSString*)text{
    message=text;tMessage=NSProcessInfo.processInfo.systemUptime+3;
    self.needsDisplay=YES;
}
-(NSString*)nameForSlot:(int)target{
    if(target<0||target>=chroma::programCount)return @"";
    const char* data=rack.names[target];
    return [[NSString alloc]initWithBytes:data length:strnlen(data,sizeof rack.names[target]) encoding:NSUTF8StringEncoding]?:@"";
}
-(NSString*)labelForSlot:(int)target{
    if(target<0||target>=chroma::programCount)return slot(target);
    NSString* name=[self nameForSlot:target];
    if(!name.length)name=rack.view.exists(target)?@"未命名":@"空";
    if(rack.view.exists(target)&&!rack.isGlobal(target))
        return [NSString stringWithFormat:@"%@  「工程」%@",slot(target),name];
    return [NSString stringWithFormat:@"%@  %@",slot(target),name];
}
-(BOOL)canEditSlot:(int)target renameOnly:(BOOL)renameOnly{
    if(target<0||target>=chroma::programCount||(renameOnly&&!rack.view.exists(target))){
        [self status:@"请先保存音色，或选择一个已存的预设再改名"];return NO;
    }
    return YES;
}
-(NSString*)cleanName:(NSString*)raw{
    if(!raw)return nil;
    NSString* name=[raw stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
    if(![name canBeConvertedToEncoding:NSUTF8StringEncoding]||
       [name lengthOfBytesUsingEncoding:NSUTF8StringEncoding]>chroma::Bank::maxNameBytes){
        [self status:@"名称太长，请缩短后重试"];return nil;
    }
    for(NSUInteger i=0;i<name.length;i++){
        unichar c=[name characterAtIndex:i];
        if(c<32||(c>=127&&c<=159)||c==0x2028||c==0x2029){
            [self status:@"请使用单行名称"];return nil;
        }
    }
    return name;
}
-(BOOL)renameSlot:(int)target name:(NSString*)raw{
    if(![self canEditSlot:target renameOnly:YES])return NO;
    NSString* name=[self cleanName:raw];
    if(!name||![self post:{study::kRename,target} name:name])return NO;
    [self status:[@"全局预设已改名  " stringByAppendingString:[self labelForSlot:target]]];return YES;
}
-(BOOL)saveSlot:(int)target name:(NSString*)raw revision:(unsigned)revision{
    if(![self canEditSlot:target renameOnly:NO])return NO;
    NSString* name=[self cleanName:raw];
    if(!name)return NO;
    if(rack.view.gesture==2){[self status:@"请先结束手势录制，再保存预设"];return NO;}
    if(rack.view.recallRevision!=revision){[self status:@"已切换音色，本次未保存"];return NO;}
    if(![self post:{live::Store,target,0,0,revision} name:name])return NO;
    [self status:[@"已保存到全局预设库  " stringByAppendingString:[self labelForSlot:target]]];
    return YES;
}
-(NSModalResponse)presentNameDialog:(NSAlert*)dialog{
    return [dialog runModal];
}
-(BOOL)stillEditing:(const study::Command&)original{
    if(![self refresh]||original.expectedEpoch!=rack.epoch||
       original.expectedEditRevision!=rack.editRevision){
        [self status:@"预设已发生变化，本次操作已取消。"];return NO;
    }
    if(original.expectedFocus!=rack.view.focus||
       original.expectedRecall!=rack.view.recallRevision){
        [self status:@"已切换 PC，本次操作已取消。"];return NO;
    }
    return YES;
}
-(BOOL)confirmReplace:(int)target current:(BOOL)current{
    NSAlert* warning=[NSAlert new];
    warning.messageText=[NSString stringWithFormat:@"覆盖「%@」？",[self labelForSlot:target]];
    NSString* detail=current?@"保留名称，写入当前音色。":@"替换目标音色和名称，保留原预设。";
    warning.informativeText=[detail stringByAppendingString:@"所有工程下次调用这个 PC 编号时，都会载入新音色。"];
    [warning addButtonWithTitle:@"取消"];
    NSButton* replace=[warning addButtonWithTitle:[@"覆盖 " stringByAppendingString:slot(target)]];
    replace.hasDestructiveAction=YES;
    return [self presentNameDialog:warning]==NSAlertSecondButtonReturn;
}
-(int)copyDestination{
    // An explicitly selected empty slot is already a useful destination.
    if(pc>=0&&pc<chroma::programCount&&!rack.view.exists(pc))return pc;
    for(int offset=1;offset<=chroma::programCount;++offset){
        int i=(pc+offset)%chroma::programCount;
        if(!rack.view.exists(i))return i;
    }
    return -1;
}
-(void)editPreset:(int)action{
    const bool rename=action==Rename,copy=action==SaveAs;
    const int source=pc;
    if(rack.libraryUnavailable){[self status:@"全局预设库不可用，请检查预设文件和访问权限。"];return;}
    if(!copy&&![self canEditSlot:source renameOnly:rename])return;
    if(!rename&&rack.view.gesture==2){[self status:@"请先结束手势录制，再保存预设"];return;}
    study::Command original{};
    original.guard(rack);
    NSString* initial=[self nameForSlot:source];
    if(action==Write&&rack.view.exists(source)){
        if([self confirmReplace:source current:YES]&&[self stillEditing:original])
            [self saveSlot:source name:initial revision:original.expectedRecall];
        return;
    }
    NSAlert* dialog=[NSAlert new];
    dialog.messageText=copy?@"另存为":(rename?[@"改名 · " stringByAppendingString:slot(source)]:
                                               [@"保存到 " stringByAppendingString:slot(source)]);
    NSView* form=[[NSView alloc]initWithFrame:R(0,0,350,copy?78:38)];
    auto label=[&](NSString* title,CGFloat y){
        NSTextField* text=[NSTextField labelWithString:title];
        text.frame=R(0,y,68,21);[form addSubview:text];
    };
    NSPopUpButton* list=nil;
    if(copy){
        const int first=[self copyDestination];
        dialog.informativeText=first<0?@"当前没有空编号，请选择目标编号。":
            (rack.view.exists(source)?[NSString stringWithFormat:@"将当前音色存入全局预设库，保留「%@」。",[self labelForSlot:source]]:
                                      @"选择全局预设编号并输入名称，所有工程都能调用。");
        label(@"保存到",48);
        list=[[NSPopUpButton alloc]initWithFrame:R(66,43,284,28) pullsDown:NO];
        list.tag=602;list.autoenablesItems=NO;list.menu.autoenablesItems=NO;
        for(int i=0;i<chroma::programCount;i++){
            const bool current=i==source&&rack.view.exists(i);
            NSString* title=[self labelForSlot:i];
            if(current)title=[title stringByAppendingString:@"（当前）"];
            [list addItemWithTitle:title];
            list.lastItem.tag=i;list.lastItem.enabled=!current;
        }
        if(first>=0)[list selectItemWithTag:first];
        else [list selectItemAtIndex:-1];
        [form addSubview:list];
    }else if(rename){
        dialog.informativeText=rack.isGlobal(source)?@"所有工程都会显示新名称，已保存的音色不变。":
            @"将已保存的工程音色和新名称存入全局预设库，所有工程都能调用。";
    }else dialog.informativeText=@"将当前音色存入全局预设库，所有工程都能调用。";
    label(@"预设名",9);
    NSTextField* field=[[NSTextField alloc]initWithFrame:R(69,7,278,24)];
    field.tag=601;field.placeholderString=@"留空显示「未命名」";
    field.usesSingleLineMode=YES;field.lineBreakMode=NSLineBreakByClipping;
    field.stringValue=initial;[form addSubview:field];
    dialog.accessoryView=form;
    [dialog addButtonWithTitle:rename?@"确定":@"保存"];
    [dialog addButtonWithTitle:@"取消"];
    dialog.window.initialFirstResponder=field;
    if([self presentNameDialog:dialog]!=NSAlertFirstButtonReturn||![self stillEditing:original])return;
    if(rename){[self renameSlot:source name:field.stringValue];return;}
    if(copy&&!list.selectedItem){[self status:@"未选择目标编号，本次未保存。"];return;}
    const int target=copy?int(list.selectedItem.tag):source;
    if(target<0||target>=chroma::programCount)return;
    if(copy&&target==source&&rack.view.exists(source)){
        [self status:@"另存为请选择其他 PC 编号。"];return;
    }
    NSString* name=[self cleanName:field.stringValue];if(!name)return;
    if(rack.view.exists(target)&&
       (![self confirmReplace:target current:NO]||![self stillEditing:original]))return;
    [self saveSlot:target name:name revision:original.expectedRecall];
}
-(void)choosePC:(int)i{
    if(i<0||i>=chroma::programCount)return;
    if([self post:{live::SelectSlot,i} name:nil]&&!rack.view.exists(i)){
        if(rack.libraryUnavailable)[self status:@"全局预设库不可用，无法载入这个编号。"];
        else [self status:[NSString stringWithFormat:@"%@ 为空。点「保存…」可存入当前音色。",slot(i)]];
    }
}
-(void)stepPreset:(int)step{
    if(pc<0)[self choosePC:step>0?0:chroma::programCount-1];
    else [self choosePC:(pc+step+chroma::programCount)%chroma::programCount];
}
-(void)selectAction:(NSMenuItem*)sender{
    MenuAction action{};
    [sender.representedObject getValue:&action size:sizeof action];
    const auto& h=action.hit;
    switch(h.kind){
        case Presets:[self choosePC:h.val];break;
        case Send:
            if(h.id!=study::kRecallLegacy)[self issue:h.id value:h.val];
            else if([self stillEditing:action.original]&&[self post:{h.id,h.val} name:nil])
                [self status:[NSString stringWithFormat:@"已载入旧工程音色 %@。请用「保存…」里的「另存为…」存到空位。",slot(h.val)]];
            break;
        case Rename:case Write:case SaveAs:
            if([self stillEditing:action.original])[self editPreset:h.kind];
            break;
        default:[self issue:h.id value:h.val];break;
    }
    self.needsDisplay=YES;
}
-(NSMenu*)menuForHit:(Hit)hit{
    NSMenu* menu=[NSMenu new];menu.autoenablesItems=NO;
    auto insert=[&](NSMenu* target,NSString* title,int k,int idCode,int v,bool selected){
        NSMenuItem* row=[[NSMenuItem alloc]initWithTitle:title action:@selector(selectAction:) keyEquivalent:@""];
        row.target=self;row.state=selected?NSControlStateValueOn:NSControlStateValueOff;
        MenuAction action{{NSZeroRect,k,idCode,v},{}};
        if(k==Rename||k==Write||k==SaveAs||(k==Send&&idCode==study::kRecallLegacy))action.original.guard(rack);
        row.representedObject=[NSValue valueWithBytes:&action objCType:@encode(MenuAction)];
        [target addItem:row];
    };
    auto item=[&](NSString* title,int k,int key,int val,bool selected=false){insert(menu,title,k,key,val,selected);};
    auto subMenu=[&](NSString* title){
        NSMenuItem* row=[[NSMenuItem alloc]initWithTitle:title action:nil keyEquivalent:@""];
        NSMenu* m=[NSMenu new];row.submenu=m;[menu addItem:row];return m;
    };
    const auto& s=rack.view;
    switch(hit.kind){
        case Write:
            item(@"保存当前",Write,0,pc);
            [menu itemAtIndex:0].enabled=!rack.libraryUnavailable&&pc>=0&&pc<chroma::programCount;
            item(@"另存为…",SaveAs,0,pc);
            [menu itemAtIndex:1].enabled=!rack.libraryUnavailable;
            if(rack.libraryUnavailable)[self status:@"全局预设库不可用，请检查预设文件和访问权限。"];
            break;
        case Presets:{
            NSString* title=rack.libraryUnavailable?@"全局预设库不可用":@"全局预设库  ·  PC 0–127";
            NSMenuItem* heading=[[NSMenuItem alloc]initWithTitle:title action:nil keyEquivalent:@""];
            heading.enabled=NO;[menu addItem:heading];
            constexpr int groupSize=16;
            for(int first=0;first<chroma::programCount;first+=groupSize){
                const int end=std::min(first+groupSize,chroma::programCount);
                NSMenu* group=subMenu([NSString stringWithFormat:@"PC %d–%d",first,end-1]);
                for(int j=first;j<end;j++)
                    insert(group,[self labelForSlot:j],Presets,0,j,j==pc);
            }
            NSMenu* legacy=nil;
            for(int i=0;i<chroma::programCount;++i)if(rack.isGlobal(i)&&rack.isLegacy(i)){
                if(!legacy)legacy=subMenu(@"旧工程音色");
                insert(legacy,slot(i),Send,study::kRecallLegacy,i,false);
            }
            if(s.exists(pc)){
                [menu addItem:NSMenuItem.separatorItem];
                item(@"改名…",Rename,0,pc);
                menu.itemArray.lastObject.enabled=!rack.libraryUnavailable;
            }
            break;
        }
        case MidiPanel:
            item(@"全部通道",Send,live::Channel,0,s.channel==0);
            for(int i=1;i<=16;i++)
                item([NSString stringWithFormat:@"CH %d",i],Send,live::Channel,i,s.channel==i);
            break;
        case Aux:{
            for(int i=0;i<4;i++){
                NSString* title=[NSString stringWithFormat:@"%@    %@",moduleDescriptions[i],names[i]];
                item(title,Send,live::FlipKeep,i,s.p.dualMask&(1u<<i));
            }
            [menu addItem:NSMenuItem.separatorItem];
            NSString* hint=!s.p.master()?@"点「开启效果」后再使用所选模块":
                s.p.dualBits?@"修改立即生效，点「恢复原状」退出":
                s.p.dualMask?@"点「只留所选」可暂时关闭未勾选的模块":
                             @"勾选要保留的模块，选满四个会清空选择";
            NSMenuItem* note=[[NSMenuItem alloc]initWithTitle:hint action:nil keyEquivalent:@""];
            note.enabled=NO;[menu addItem:note];
            break;
        }
        case Clock:
            item(@"自由速度",Send,live::Speed,0,s.p.bpm==0);
            for(int bpm:{40,50,60,70,75,80,85,90,96,100,105,110,115,120,125,128,130,135,140,150,160,180,200,240})item([num(bpm) stringByAppendingString:@" BPM"],Send,live::Speed,bpm,std::abs(s.p.bpm-bpm)<.05);
            break;
    }
    return menu;
}
-(void)popup:(Hit)hit{
    NSMenu* menu=[self menuForHit:hit];
    if(menu.numberOfItems)[menu popUpMenuPositioningItem:nil atLocation:NSMakePoint(NSMinX(hit.rect),NSMaxY(hit.rect)) inView:self];
}

-(void)act:(Hit)h{
    if(rack.follow&&(h.kind==Clock||h.kind==Tap)){
        [self status:@"关闭 SYNC 后再手动设置速度"];return;
    }
    switch(h.kind){
        case Follow:[self issue:study::kFollow value:!rack.follow];break;
        case PrevPC:[self stepPreset:-1];break;
        case NextPC:[self stepPreset:1];break;
        case Power:[self issue:live::FlipModule value:h.id];break;
        case Trails:[self issue:live::FlipTrails value:0];break;
        case Route:[self issue:live::FlipCapture value:0];break;
        case Bye:[self issue:live::FlipMaster value:0];break;
        case Gesture:case Loop:case Filter:case Send:[self issue:h.id value:h.val];break;
        case Write:[self popup:h];break;
        case Tap:[self issue:93 value:127];break;
        case Info:{
            NSAlert* a=[NSAlert new];a.messageText=@"Chromi   /   Chicken Chukka";
            a.informativeText=@"拖动色条改变效果顺序，拖出模块区松手取消。点击模块名称或右侧开关切换效果。上下拖动或滚动旋钮，按 ⇧ 微调，双击复位。\n\n"
                @"「只留所选」暂时关闭未勾选模块，「恢复原状」保留手动关闭的模块。SYNC 亮起时跟随宿主速度，关闭后可手动点拍。TRAILS 亮起时保留旁路尾音。\n\n"
                @"这台 Mac 上同一用户的所有工程共享 PC 0–127。点「保存…」选择「保存当前」或「另存为…」，点预设名称可改名。覆盖和改名会影响所有工程。当前设置随工程保存，录放音频不写入工程。\n\n"
                @"标有「工程」的音色仅在当前工程中可用，保存或改名后即可共享。编号冲突时，PC 优先载入全局音色。要保留旧版，请从「旧工程音色」中载入，再另存到空位。\n\n"
                @"在 Live 中，将 MIDI 轨的 MIDI To 指向插有 Chromi 的音轨，再选 Chromi 实例。在 MIDI CH 选择全部通道或指定通道。也可通过 Program (PC) 参数按编号切换。";
            [a runModal];break;
        }
        default:[self popup:h];break;
    }
}
-(Hit)atPoint:(NSPoint)pt{
    for(const auto& h:hits)if(NSPointInRect(pt,h.rect))return h;
    return {};
}
-(void)cancelMove{
    if(!moving.armed())return;
    moving={};
    [self.window invalidateCursorRectsForView:self];
    self.needsDisplay=YES;
}
-(void)trackMove:(NSPoint)pt{
    if(!moving.armed())return;
    if(!moving.current(rack.view)){[self cancelMove];return;}
    const bool wasLifted=moving.lifted;
    moving.track(pt);
    if(moving.lifted){
        if(!wasLifted)[self.window invalidateCursorRectsForView:self];
        if(self.window)[NSCursor.closedHandCursor set];
        self.needsDisplay=YES;
    }
}
-(void)endMove:(NSPoint)pt{
    [self refresh];
    [self trackMove:pt];
    if(!moving.armed())return;
    const BlockDrag move=moving;
    [self cancelMove];
    const int id=move.base[move.from];
    if(!move.lifted){
        // A click on the six dots never changes bypass. Keep the legacy
        // title click, only on release inside the original title.
        if(move.start.x>=blockLeft(move.from)+24 && NSPointInRect(pt,gripRect(move.from)))
            [self act:{NSZeroRect,Power,id,0}];
        return;
    }
    if(!move.preview()||move.to==move.from)return;
    const int index=live::orderIndex(move.proposal());
    if(index<0)return;
    [self post:{live::OrderChange,index,move.revision} name:nil];
}
-(void)mouseDown:(NSEvent*)e{
    [self cancelMove];[self finishDrag];wheelCode=-1;
    if(![self refresh]){[self status:@"插件状态暂时不可用，请稍后重试。"];return;}
    [self displayIfNeeded];
    NSPoint pt=[self convertPoint:e.locationInWindow fromView:nil];Hit h=[self atPoint:pt];
    if(!h.kind)return;
    if(h.kind==Move){
        [self refresh];
        if(drawnOrder!=rack.view.p.order){self.needsDisplay=YES;return;}
        moving.begin(rack.view,h.val,pt);self.needsDisplay=YES;
        return;
    }
    if(h.kind==Knob){
        if(e.clickCount==2){[self issue:h.id value:live::firstPatch().cc[h.id]];return;}
        drag=h;originY=pt.y;dragRevision=rack.view.recallRevision;
        originValue=rack.view.p.cc[h.id];
        dragParameter=h.id;gesture(unit,dragParameter,true);
        return;
    }
    [self act:h];
}
-(void)mouseDragged:(NSEvent*)e{
    if(moving.armed()){
        [self trackMove:[self convertPoint:e.locationInWindow fromView:nil]];
        return;
    }
    if(!drag.kind)return;
    double y=[self convertPoint:e.locationInWindow fromView:nil].y;
    double dy=originY-y;originY=y;
    double speed=.85;
    if(e.modifierFlags&NSEventModifierFlagShift)speed*=.22;
    originValue=std::clamp(originValue+dy*speed,0.,127.);
    [self issue:drag.id value:int(std::lround(originValue)) revision:dragRevision];
}
-(void)mouseUp:(NSEvent*)e{
    if(moving.armed())[self endMove:[self convertPoint:e.locationInWindow fromView:nil]];
    [self finishDrag];
}
-(void)scrollWheel:(NSEvent*)e{
    if(moving.armed())return;
    [self displayIfNeeded];
    auto h=[self atPoint:[self convertPoint:e.locationInWindow fromView:nil]];
    if(e.scrollingDeltaY==0)return;
    int change=e.scrollingDeltaY>0?1:-1;
    int code,value,lo,hi;
    if(h.kind==Knob){code=h.id;value=rack.view.p.cc[h.id];lo=0;hi=127;}
    else if(h.kind==Clock&&!rack.follow){code=live::Speed;value=int(rack.view.p.bpm?rack.view.p.bpm:120);lo=20;hi=400;}
    else return;
    const unsigned revision=h.kind==Knob||h.kind==Clock?rack.view.recallRevision:0;
    if(code!=wheelCode||revision!=wheelRevision||e.timestamp-lastWheel>.15)wheelValue=value;
    wheelRevision=revision;
    wheelCode=code;lastWheel=e.timestamp;wheelValue=std::clamp(wheelValue+change,lo,hi);
    [self issue:code value:wheelValue revision:revision];
}
@end

@interface CSStudyViewFactory:NSObject<AUCocoaUIBase>
@end
@implementation CSStudyViewFactory
-(unsigned)interfaceVersion{return 0;}
-(NSString*)description{return @"Chromi";}
-(NSView*)uiViewForAudioUnit:(AudioUnit)unit withSize:(NSSize)preferred{
    if(!unit)return nil;
    // Keep the original design coordinates and leave room for host chrome.
    (void)preferred;
    constexpr double preferredScale=10.0/11.0;
    const NSSize visible=NSScreen.mainScreen.visibleFrame.size;
    const double scale=visible.width>32 && visible.height>100
        ? std::min({preferredScale,(visible.width-32)/W,(visible.height-100)/panelHeight}) : preferredScale;
    return [[CSStudyPanel alloc]initWithUnit:unit frame:R(0,0,W*scale,panelHeight*scale)];
}
@end
