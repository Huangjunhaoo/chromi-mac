#import <Cocoa/Cocoa.h>
#import <sys/file.h>
#import <sys/stat.h>
#import <fcntl.h>
#import <unistd.h>
#include <cerrno>
#import <AVFoundation/AVFoundation.h>
#include "core/bank.hpp"
#include "duplex.hpp"
#include "rack.hpp"
#include "SharedPresets.hpp"
#include "Face.inc"
#include "BlockDrag.inc"
#include <cstdio>
#include <cstdlib>
using namespace face;

@interface Panel:NSView<NSWindowDelegate>{
@public
    live::Rack rack;
    live::Midi midi;
    live::Duplex driver;
    std::vector<live::Device> devices;
    std::vector<Hit> hits;
    int device,inL,inR,outL,pc,clockTicks;
    chroma::Bank::Names programNames;
    SharedPresets library;
    bool pendingSave,editing,running,waiting,wantMidi,lockedBank,testMode;
    unsigned seen,cycles,dropCount,runID;
    double nextLibraryCheck;
    double tMessage,tClick,lastCycle;
    float peakIn,peakOut,clip,clipIn,clipOut;
    NSString *message,*pendingDetail;
    bool writeFailed;
    unsigned pendingSelection,nextSelection;
    NSTimer* timer;
    Hit drag;
    BlockDrag moving;
    chroma::Order drawnOrder;
    int pendingOrder;
    unsigned pendingRevision;
    double originY;
    double originValue,lastWheel;
    int wheelCode,wheelValue;
    unsigned dragRevision,wheelRevision;
}
-(NSString*)nameForSlot:(int)target;
-(NSString*)labelForSlot:(int)target;
-(BOOL)renameSlot:(int)target name:(NSString*)raw;
-(void)finishBank;
-(void)refreshLibrary:(BOOL)force;
-(void)checkMessages;
-(void)activate;
-(void)closeSession;
-(void)act:(Hit)hit;
-(void)issue:(int)code value:(int)value;
-(void)status:(NSString*)text;
-(void)restart;
-(void)stop;
-(void)render;
-(void)cancelMove;
-(void)trackMove:(NSPoint)point;
-(void)endMove:(NSPoint)point;
@end

@implementation Panel
-(instancetype)initWithFrame:(NSRect)rect{
    if((self=[super initWithFrame:rect])){
        [self setBoundsSize:NSMakeSize(W,H)];
        pc=-1;device=-1;inR=-1;wheelCode=-1;pendingOrder=-1;
        rack.prepare(48000,live::firstPatch());
        message=@"";
    }
    return self;
}
-(BOOL)isFlipped{return YES;}
-(BOOL)acceptsFirstResponder{return YES;}
-(void)setFrameSize:(NSSize)size{
    if(moving.armed()&&!NSEqualSizes(self.frame.size,size))[self cancelMove];
    [super setFrameSize:size];[self setBoundsSize:NSMakeSize(W,H)];
}
-(void)windowDidResignKey:(NSNotification*)note{
    (void)note;[self cancelMove];drag={};
}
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
    const bool ready=device>=0&&device<(int)devices.size();
    const live::Device* dev=ready?&devices[device]:nullptr;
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
    plate(R(0,0,W,H),paper);
    plate(R(0,0,W,77),coal);
    mark(24,23,40);
    txt(@"Chromi",R(78,9,135,33),27,light,2,-1,.4);
    txt(@"STANDALONE  1.7.1",R(79,39,140,20),10,dim,2,-1,.35);
    add(R(20,10,186,56),Info);
    label(226,9,242,@"AUDIO DEVICE   ·   声卡");
    button(R(226,30,262,34),ready?str(dev->name):@"请选择双向声卡",DeviceList,0,0,rim,light,13,true);
    button(R(493,30,34,34),@"↻",Reload,0,0,rim,light,18);
    label(540,9,131,@"INPUT   ·   输入");
    button(R(540,30,132,34),inR<0?[NSString stringWithFormat:@"Mono  %d",inL+1]:[NSString stringWithFormat:@"L/R  %d–%d",inL+1,inR+1],Source,0,0,rim,light,12,true);
    label(685,9,135,@"OUTPUT   ·   输出");
    button(R(685,30,125,34),[NSString stringWithFormat:@"Out  %d–%d",outL+1,outL+2],Dest,0,0,rim,light,12,true);
    label(826,9,124,@"FORMAT");
    txt(dev?[NSString stringWithFormat:@"%g kHz",dev->rate/1000.]:@"—",R(826,28,110,20),14,light,2,-1);
    txt(dev?[NSString stringWithFormat:@"%u frames",dev->frames]:@"未选择设备",R(826,47,110,17),11,dim,1,-1);
    button(R(943,16,178,48),running?@"■   停止监听":(waiting?@"等待麦克风授权":@"▶   开始监听"),Play,0,0,running?0xf19f84:green,ink,15);
    plate(R(0,77,W,58),0xe2dfd2);
    constexpr int meterWidth=250;
    auto adjust=[&](int x,int type,int value,NSString* title,float peak){
        label(x,84,65,title,ink);
        txt(value<=-60?@"MUTE":[NSString stringWithFormat:@"%+d dB",value],R(x+meterWidth-84,84,84,17),11,ink,3,1);
        meter(R(x,108,meterWidth,10),peak,(type==InPad?clipIn:clipOut)>0);
        add(R(x-4,80,meterWidth+8,48),type);
    };
    adjust(23,InPad,s.trim,@"IN",peakIn);adjust(297,OutPad,s.listen,@"MON",peakOut);
    line(564,89,564,121,0xbebbb1);
    if(moving.armed()&&!moving.current(s))[self cancelMove];
    if(!running||s.orderRevision!=pendingRevision)pendingOrder=-1;
    const bool preview=moving.preview();
    const auto order=preview?moving.proposal():pendingOrder>=0?live::orderFor(pendingOrder):p.order;
    drawnOrder=order;
    button(R(582,90,86,32),wantMidi?@"MIDI ●":@"MIDI",MidiPanel,0,0,wantMidi?green:light,ink,12,true);
    button(R(678,90,117,32),keepMenuTitle,Aux,0,0,p.dualBits?hues[1]:light,ink,12,true);
    button(R(805,90,28,32),@"‹",PrevPC,0,0,light,ink,18);
    button(R(836,90,179,32),[self labelForSlot:pc],Presets,0,0,pc<0?green:light,ink,12,true);
    button(R(1018,90,28,32),@"›",NextPC,0,0,light,ink,18);
    button(R(1052,90,69,32),pendingSave?@"保存中":@"保存…",Write,0,0,ink,light);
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
    plate(R(0,565,W,161),coal);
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
    line(22,686,W-22,686,rim);
    disc(28,706,4,running?green:0x8e9894);
    NSString* tip=running?@"监听中   ·   空格切换效果总开关，Esc 停止监听":@"未监听   ·   先调低声卡音量，选好通道后开始监听";
    if(message.length)tip=message;
    if(moving.lifted){
        tip=preview?[NSString stringWithFormat:@"%@   ·   松开移到第 %d 位，拖出模块区取消",names[order[moving.to]],moving.to+1]
                   :@"松开取消换序，拖回模块区继续";
    }
    if(clip>0)tip=@"检测到削顶，请降低 IN 或模块电平";
    txt(tip,R(42,692,752,27),12,clip>0?0xffab8a:light,1,-1);
    txt(@"拖动色条换序   ·   双击旋钮复位   /   使用说明  ?",R(809,692,310,27),11,dim,1,1);
    add(R(812,688,312,36),Info);
}
-(void)drawRect:(NSRect)dirtyRect{(void)dirtyRect;[self render];}

-(void)status:(NSString*)text{
    message=text;tMessage=NSProcessInfo.processInfo.systemUptime+5;
    self.needsDisplay=YES;
}
#include "BankDisk.inc"
-(void)refresh{
    if(testMode||running||waiting)return;
    unsigned oldID=device<0?0:devices[device].id;
    devices=live::Duplex::list();device=-1;
    for(int i=0;i<int(devices.size());i++)if(devices[i].id==oldID)device=i;
    if(device>=0&&(inL>=devices[device].inputs||inR>=devices[device].inputs||outL+1>=devices[device].outputs))
        device=-1; // Changed layout requires an explicit device choice before monitoring.
    if(device<0){inL=outL=0;inR=-1;}
    if(devices.empty())[self status:@"未找到同时有输入和立体声输出的设备。连接 USB 声卡后点 ↻。"];
    else if(device<0)[self status:@"请点声卡菜单选择设备，默认监听关闭"];
    self.needsDisplay=YES;
}
-(void)checkMessages{
    const auto& s=rack.view;
    if(moving.armed()&&!moving.current(s))[self cancelMove];
    if(drag.kind==Knob&&dragRevision!=s.recallRevision)drag={};
    if(!running||s.orderRevision!=pendingRevision)pendingOrder=-1;
    const bool wasSaving=pendingSave;
    [self finishBank];
    const bool finished=wasSaving&&!pendingSave;
    const bool changed=seen!=s.changes;
    if(!changed&&!finished)return;
    seen=s.changes;
    if(pendingSelection&&s.selectionAck==pendingSelection)pendingSelection=0;
    const bool selected=!pendingSelection;
    if(selected&&s.focus>=0)pc=s.focus;
    // Passive updates leave the sounding patch and focus unchanged.
    NSString* detail=nil;
    const int failure=s.error;
    if(failure==1)detail=@"请先结束手势录制，本次未保存";
    else if(failure==2)detail=[NSString stringWithFormat:@"%@ 没有预设",slot(s.missing)];
    else if(failure==3)detail=@"已切换音色，本次未保存";
    else if(selected&&s.recalled>=0)
        detail=[@"已载入  " stringByAppendingString:[self labelForSlot:pc]];
    else if(selected&&pc>=0&&!s.exists(pc))
        detail=[NSString stringWithFormat:@"%@ 为空。点「保存」给当前音色命名。",slot(pc)];
    if(finished){
        NSString* extra=changed&&detail?detail:pendingDetail;
        if(extra)[self status:[NSString stringWithFormat:@"%@  ·  %@",message,extra]];
        pendingDetail=nil;
    }else if(detail){
        if(pendingSave)pendingDetail=detail;
        [self status:detail];
    }
}
-(void)issue:(int)code value:(int)v revision:(unsigned)revision{
    if(!rack.post({code,v,0,0,revision},running)){[self status:@"控制队列已满，请稍后重试"];return;}
    if(!running)[self checkMessages];
    self.needsDisplay=YES;
}
-(void)issue:(int)code value:(int)v{
    [self issue:code value:v revision:0];
}
-(void)activate{
    [self refresh];[self loadBank];
    __weak Panel* weakSelf=self;
    timer=[NSTimer timerWithTimeInterval:1./30 repeats:YES block:^(NSTimer* t){
        (void)t;Panel* p=weakSelf;if(p)[p updateUI];
    }];
    [NSRunLoop.mainRunLoop addTimer:timer forMode:NSRunLoopCommonModes];
}
-(void)updateUI{
    double now=NSProcessInfo.processInfo.systemUptime;
    if(message.length&&now>tMessage){message=@"";self.needsDisplay=YES;}
    if(running){rack.poll();[self checkMessages];}
    if(now>=nextLibraryCheck){
        nextLibraryCheck=now+(lockedBank?1.5:.3);
        [self refreshLibrary:NO];
    }
    if(!running)return;
    const unsigned frames=driver.callbackFrames();
    if(frames&&device>=0&&device<int(devices.size()))devices[device].frames=frames;
    const unsigned rawIn=rack.input.exchange(0),rawOut=rack.output.exchange(0);
    peakIn=std::max(.82f*peakIn,rawIn/10000.f);
    peakOut=std::max(.82f*peakOut,rawOut/10000.f);
    clipIn=rawIn>=10000?1.5f:std::max(0.f,clipIn-.0333f);
    clipOut=rawOut>=10000?1.5f:std::max(0.f,clipOut-.0333f);
    clip=rack.overload.exchange(0)?1.5f:std::max(0.f,clip-.0333f);
    unsigned current=rack.cycles.load();
    if(current!=cycles){cycles=current;lastCycle=now;}
    if(++clockTicks%6==0){
        if(!driver.healthy()||now-lastCycle>1.7){
            [self stop];[self refresh];[self status:@"设备已变化或停止响应。请确认声卡和采样率后重新启动。"];
        }else if(wantMidi&&midi.dropped()!=dropCount){
            dropCount=midi.dropped();[self status:@"MIDI 消息过密，有部分事件未送达"];
        }
    }
    self.needsDisplay=YES;
}
-(void)stop{
    [self cancelMove];pendingOrder=-1;tClick=0;
    if(!running)return;
    running=false;message=@"";
    driver.stop();
    midi.stop();
    rack.afterStop();[self checkMessages];
    peakIn=peakOut=clip=clipIn=clipOut=0;self.needsDisplay=YES;
}
-(void)closeSession{
    [timer invalidate];timer=nil;
    waiting=false;[self stop];
}
-(BOOL)windowShouldClose:(NSWindow*)w{
    (void)w;[NSApp terminate:nil];return NO;
}
-(BOOL)allowExit{
    waiting=false;[self stop];
    if(writeFailed){
        NSAlert* alert=[NSAlert new];
        alert.messageText=@"上次保存未完成";
        alert.informativeText=@"全局库未被覆盖。返回后可选择其他编号另存当前音色。";
        [alert addButtonWithTitle:@"返回"];[alert addButtonWithTitle:@"仍然退出"];
        if([alert runModal]!=NSAlertSecondButtonReturn)return NO;
    }
    return !library.busy();
}
-(void)restart{
    if(testMode||running||device<0)return;
    auto current=devices[device];auto found=live::Duplex::list();
    auto it=std::find_if(found.begin(),found.end(),[&](auto& d){return d.id==current.id;});
    if(it==found.end() || it->rate!=current.rate || it->inputs!=current.inputs || it->outputs!=current.outputs){
        [self refresh];[self status:@"声卡状态已变化，重新选择通道后再启动"];return;
    }
    current=*it;devices[device]=current;
    if(!std::isfinite(current.rate)||current.rate<44100 || current.rate>96000){[self status:@"请在声卡面板选择 44.1 至 96 kHz"];return;}
    if(rack.sampleRate()!=float(current.rate)&&!rack.changeRate(float(current.rate))){
        [self status:@"采样率切换失败，未启动监听"];return;
    }
    std::string error;
    if(wantMidi&&!midi.start(error)){[self status:str(error)];return;}
    rack.midi=wantMidi?&midi:nullptr;
    rack.beforeStart();dropCount=midi.dropped();cycles=0;
    if(!driver.start(current.id,inL,inR,outL,outL+1,live::Rack::process,&rack,error,current.rate)){
        midi.stop();rack.afterStop();[self status:str(error)];return;
    }
    ++runID;tClick=0;running=true;lastCycle=NSProcessInfo.processInfo.systemUptime;
    [self status:@"已开始监听。IN 调输入，MON 调监听音量，Esc 停止。"];
}
-(void)awaitFade:(unsigned)epoch until:(double)deadline{
    if(epoch!=runID||!running)return;
    if(rack.quiet.load(std::memory_order_acquire)||NSProcessInfo.processInfo.systemUptime>=deadline){
        [self stop];return;
    }
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW,5*NSEC_PER_MSEC),dispatch_get_main_queue(),^{
        [self awaitFade:epoch until:deadline];
    });
}
-(void)playPressed{
    if(testMode||waiting)return;
    if(running){
        unsigned idNow=runID;
        if(!rack.post({live::Silence,0},true)){[self stop];return;}
        [self awaitFade:idNow until:NSProcessInfo.processInfo.systemUptime+.25];
        return;
    }
    if(device<0){[self status:@"先选一台带输入和立体声输出的声卡"];return;}
    auto auth=[AVCaptureDevice authorizationStatusForMediaType:AVMediaTypeAudio];
    if(auth==AVAuthorizationStatusAuthorized){[self restart];return;}
    if(auth==AVAuthorizationStatusNotDetermined){
        waiting=true;self.needsDisplay=YES;
        [AVCaptureDevice requestAccessForMediaType:AVMediaTypeAudio completionHandler:^(BOOL granted){
            dispatch_async(dispatch_get_main_queue(),^{
                if(!self->waiting)return;
                self->waiting=false;self.needsDisplay=YES;
                if(granted)[self restart];else [self status:@"未获麦克风权限。请在系统设置的隐私与安全性中允许 Chromi。"];
            });
        }];return;
    }
    [self status:@"请在系统设置 › 隐私与安全性 › 麦克风中允许 Chromi"];
}
#include "PresetEditor.inc"
-(void)selectAction:(NSMenuItem*)sender{
    Hit h{};[sender.representedObject getValue:&h size:sizeof h];
    if(h.kind==Write||h.kind==Rename){
        if(running){rack.poll();[self checkMessages];}
        if((h.id==0&&h.val!=pc)||(h.id==1&&h.val==pc&&rack.view.exists(pc))){
            [self status:@"请确认当前编号，另存为时请选择其他位置。"];return;
        }
    }
    switch(h.kind){
        case DeviceList:
            if(h.val>=0&&h.val<int(devices.size())&&device!=h.val){
                device=h.val;inL=outL=0;inR=-1;
            }
            break;
        case Source:inL=h.val;inR=h.id==1?inL+1:-1;break;
        case Dest:outL=h.val;break;
        case Presets:[self choosePC:h.val];break;
        case Rename:[self editSlot:h.val renameOnly:YES];break;
        case Write:[self editSlot:h.val renameOnly:NO];break;
        case MidiPanel:wantMidi=!wantMidi;break;
        default:[self issue:h.id value:h.val];break;
    }
    self.needsDisplay=YES;
}
-(NSMenu*)menuForHit:(Hit)hit{
    NSMenu* menu=[NSMenu new];menu.autoenablesItems=NO;
    auto insert=[&](NSMenu* target,NSString* title,int k,int idCode,int v,bool selected){
        NSMenuItem* row=[[NSMenuItem alloc]initWithTitle:title action:@selector(selectAction:) keyEquivalent:@""];
        row.target=self;row.state=selected?NSControlStateValueOn:NSControlStateValueOff;
        Hit h{NSZeroRect,k,idCode,v};
        row.representedObject=[NSValue valueWithBytes:&h objCType:@encode(Hit)];
        [target addItem:row];
    };
    auto item=[&](NSString* title,int k,int key,int val,bool selected=false){insert(menu,title,k,key,val,selected);};
    auto subMenu=[&](NSString* title){
        NSMenuItem* row=[[NSMenuItem alloc]initWithTitle:title action:nil keyEquivalent:@""];
        NSMenu* m=[NSMenu new];row.submenu=m;[menu addItem:row];return m;
    };
    const auto& s=rack.view;
    switch(hit.kind){
        case DeviceList:
            [self refresh];for(int i=0;i<(int)devices.size();i++)item(str(devices[i].name),DeviceList,0,i,device==i);break;
        case Source:
            if(device<0){[self status:@"请先选择声卡"];return nil;}
            for(int i=0;i<devices[device].inputs;i++)item([NSString stringWithFormat:@"Mono  %d",i+1],Source,0,i,inL==i&&inR<0);
            [menu addItem:NSMenuItem.separatorItem];
            for(int i=0;i+1<devices[device].inputs;i++)item([NSString stringWithFormat:@"Stereo  %d–%d",i+1,i+2],Source,1,i,inL==i&&inR>=0);break;
        case Dest:
            if(device<0){[self status:@"请先选择声卡"];return nil;}
            for(int i=0;i+1<devices[device].outputs;i++)item([NSString stringWithFormat:@"Out  %d–%d",i+1,i+2],Dest,0,i,outL==i);break;
        case Presets:
        case Write:{
            if(hit.kind==Write&&!hit.id){
                item(@"保存当前",Write,0,pc);
                [menu itemAtIndex:0].enabled=!lockedBank&&!library.busy()&&pc>=0&&pc<chroma::programCount;
                NSMenuItem* copy=[[NSMenuItem alloc]initWithTitle:@"另存为…" action:nil keyEquivalent:@""];
                copy.submenu=[self menuForHit:{NSZeroRect,Write,1,0}];
                copy.enabled=!lockedBank&&!library.busy();
                [menu addItem:copy];break;
            }
            auto heading=[&](NSString* title){
                NSMenuItem* row=[[NSMenuItem alloc]initWithTitle:title action:nil keyEquivalent:@""];
                row.enabled=NO;[menu addItem:row];
            };
            const bool browse=hit.kind==Presets;
            heading(browse?@"全局预设  ·  PC 0–127":@"选择保存位置  ·  PC 0–127");
            constexpr int groupSize=16;
            for(int first=0;first<chroma::programCount;first+=groupSize){
                const int end=std::min(first+groupSize,chroma::programCount);
                NSMenu* group=subMenu([NSString stringWithFormat:@"PC %d–%d",first,end-1]);
                for(int j=first;j<end;j++){
                    insert(group,[self labelForSlot:j],hit.kind,hit.id,j,j==pc);
                    if(!browse&&j==pc&&s.exists(j))[group itemAtIndex:j-first].enabled=NO;
                }
            }
            if(browse&&!lockedBank&&s.exists(pc)){
                [menu addItem:NSMenuItem.separatorItem];
                item([@"给当前预设改名…  " stringByAppendingString:slot(pc)],Rename,0,pc);
            }
            break;
        }
        case MidiPanel:{
            if(!running)item(@"监听时开启 MIDI 接收端 Chromi",MidiPanel,0,0,wantMidi);
            NSMenu* channels=subMenu(@"接收通道");
            for(int i=0;i<=16;i++)insert(channels,i?num(i):@"全部",Send,live::Channel,i,i==s.channel);
            NSMenu* pedal=subMenu(@"表情踏板 CC11");
            insert(pedal,@"未绑定",Send,live::Expression,-1,s.mapping<0);
            NSArray* labels=@[@"Tilt",@"Character Amount",@"Rate",@"Movement Amount",@"Time",@"Diffusion Amount",@"Mix",@"Texture Amount"];
            for(int i=0;i<8;i++)insert(pedal,labels[i],Send,live::Expression,64+i,s.mapping==64+i);
            break;
        }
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
    double now=NSProcessInfo.processInfo.systemUptime;
    if(h.kind==Source||h.kind==DeviceList||h.kind==Dest||h.kind==Reload){
        if(running||waiting){[self status:@"请先停止监听，再切换声卡或通道"];return;}
    }
    switch(h.kind){
        case Play:[self playPressed];break;
        case Reload:[self refresh];break;
        case PrevPC:[self stepPreset:-1];break;
        case NextPC:[self stepPreset:1];break;
        case Power:[self issue:live::FlipModule value:h.id];break;
        case Trails:[self issue:live::FlipTrails value:0];break;
        case Gesture:case Loop:
            if(!running && !testMode && h.val!=0){[self status:@"请先开始监听，再录制或播放"];break;}
            [self issue:h.id value:h.val];break;
        case Route:[self issue:live::FlipCapture value:0];break;
        case Bye:[self issue:live::FlipMaster value:0];break;
        case Filter:case Send:[self issue:h.id value:h.val];break;
        case Rename:[self editSlot:pc renameOnly:YES];break;
        case Write:
            if(lockedBank){[self status:@"预设库读取失败，已暂停保存和改名"];break;}
            if(library.busy()){[self status:@"正在同步预设，请稍候"];break;}
            [self popup:h];
            break;
        case Tap:
            if(running)[self issue:93 value:127];
            else if(tClick>0&&now-tClick<=3){
                [self issue:live::Speed value:std::clamp(int(std::lround(60/(now-tClick))),20,400)];tClick=0;
            }else{tClick=now;[self status:@"按节拍再点一次 TAP"];}
            break;
        case Info:{
            NSAlert* a=[NSAlert new];a.messageText=@"Chromi   /   1.7.1";
            a.informativeText=@"独立近似实现  ·  20 个效果  ·  尚未与实机比对\n\n选同一声卡的输入和输出。吉他单路用 Mono。先调低音量，关闭声卡直通监听，再点开始监听。IN / MON 可上下拖动。\n\n拖动彩色标题栏把整个模块插到新位置，松手按从左到右的顺序处理。拖出模块区松手可取消。点模块名称或右侧开关切换开关。拖动旋钮，按 ⇧ 微调，双击复位。空格切换效果总开关，Esc 立即停止。点拍速数值选速度。\n\n在「选择保留模块」里勾选想留下的模块，点右下方的「只留所选」，未勾选的模块就会暂时关闭。这时修改勾选立即生效。再点「恢复原状」就能回到之前的开关状态。原本关着的模块仍然关闭。\n\n点「保存…」选择「保存当前」或「另存为…」。点预设名称可载入或改名，‹ › 切换 PC 0–127。改名不改变已保存的音色。\n\n启用 MIDI 后，监听期间向 Chromi 端口发送同号 PC 即可调用已存预设。若控制器按 1–128 编号，请选画面编号加一。预设和名称与同一用户的 Chromi AU 共享，保存或改名会更新所有工程的全局库。当前音色不会自动切换。预设不含录音。\n\nREELS、COLLAGE 和 CASCADE 接近满反馈时可能持续回响。先调低 MON，需要时按 Esc 停止。";
            [a runModal];break;
        }
        default:[self popup:h];break;
    }
    self.needsDisplay=YES;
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
        if(!testMode && self.window)[NSCursor.closedHandCursor set];
        self.needsDisplay=YES;
    }
}
-(void)endMove:(NSPoint)pt{
    if(running){rack.poll();[self checkMessages];}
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
    if(!rack.post({live::OrderChange,index,move.revision},running)){
        [self status:@"控制队列已满，未更改路由"];return;
    }
    if(running){pendingRevision=move.revision;pendingOrder=index;}
    else [self checkMessages];
    self.needsDisplay=YES;
}
-(void)mouseDown:(NSEvent*)e{
    [self cancelMove];drag={};wheelCode=-1;[self.window makeFirstResponder:self];
    if(!testMode)[self displayIfNeeded];
    NSPoint pt=[self convertPoint:e.locationInWindow fromView:nil];Hit h=[self atPoint:pt];
    if(!h.kind)return;
    if(h.kind==Move){
        if(running){rack.poll();[self checkMessages];}
        if(drawnOrder!=rack.view.p.order||pendingOrder>=0){self.needsDisplay=YES;return;}
        moving.begin(rack.view,h.val,pt);self.needsDisplay=YES;
        return;
    }
    if(h.kind==InPad||h.kind==OutPad||h.kind==Knob){
        if(h.kind!=Knob)h.id=h.kind==InPad?live::Input:live::Listen;
        if(e.clickCount==2){
            int v=h.kind==Knob?live::firstPatch().cc[h.id]:h.kind==InPad?0:-12;
            [self issue:h.id value:v];drag={};return;
        }
        drag=h;originY=pt.y;dragRevision=h.kind==Knob?rack.view.recallRevision:0;
        originValue=h.kind==Knob?rack.view.p.cc[h.id]:h.kind==InPad?rack.view.trim:rack.view.listen;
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
    double speed=drag.kind==Knob?.85:.32;
    if(e.modifierFlags&NSEventModifierFlagShift)speed*=.22;
    originValue=std::clamp(originValue+dy*speed,drag.kind==Knob?0.:(drag.kind==InPad?-24.:-60.),
        drag.kind==Knob?127.:(drag.kind==InPad?18.:0.));
    [self issue:drag.id value:int(std::lround(originValue)) revision:dragRevision];
}
-(void)mouseUp:(NSEvent*)e{
    if(moving.armed())[self endMove:[self convertPoint:e.locationInWindow fromView:nil]];
    drag={};
}
-(void)scrollWheel:(NSEvent*)e{
    if(moving.armed())return;
    if(!testMode)[self displayIfNeeded];
    auto h=[self atPoint:[self convertPoint:e.locationInWindow fromView:nil]];
    if(e.scrollingDeltaY==0)return;
    int change=e.scrollingDeltaY>0?1:-1;
    int code,value,lo,hi;
    if(h.kind==Knob){code=h.id;value=rack.view.p.cc[h.id];lo=0;hi=127;}
    else if(h.kind==InPad){code=live::Input;value=rack.view.trim;lo=-24;hi=18;}
    else if(h.kind==OutPad){code=live::Listen;value=rack.view.listen;lo=-60;hi=0;}
    else if(h.kind==Clock){code=live::Speed;value=int(rack.view.p.bpm?rack.view.p.bpm:120);lo=20;hi=400;}
    else return;
    const unsigned revision=h.kind==Knob||h.kind==Clock?rack.view.recallRevision:0;
    if(code!=wheelCode||revision!=wheelRevision||e.timestamp-lastWheel>.15)wheelValue=value;
    wheelRevision=revision;
    wheelCode=code;lastWheel=e.timestamp;wheelValue=std::clamp(wheelValue+change,lo,hi);
    [self issue:code value:wheelValue revision:revision];
}
-(void)keyDown:(NSEvent*)e{
    if(e.isARepeat)return;
    if(e.keyCode==53){waiting=false;drag={};[self stop];self.needsDisplay=YES;}
    else if(e.keyCode==49)[self issue:live::FlipMaster value:0];
    else if(e.keyCode==17)[self act:{NSZeroRect,Tap,0,0}];
    else [super keyDown:e];
}
@end

@interface Application:NSObject<NSApplicationDelegate>
@property(strong) NSWindow* window;
@property(strong) Panel* panel;
@end
@implementation Application
-(void)applicationDidFinishLaunching:(NSNotification*)n{
    (void)n;
    NSMenu* bar=[NSMenu new];NSMenuItem* top=[NSMenuItem new];[bar addItem:top];
    NSMenu* menu=[NSMenu new];
    [menu addItemWithTitle:@"隐藏 Chromi" action:@selector(hide:) keyEquivalent:@"h"];
    [menu addItemWithTitle:@"退出 Chromi" action:@selector(terminate:) keyEquivalent:@"q"];
    top.submenu=menu;
    NSMenuItem* edit=[NSMenuItem new];[bar addItem:edit];
    NSMenu* commands=[[NSMenu alloc]initWithTitle:@"编辑"];
    [commands addItemWithTitle:@"剪切" action:@selector(cut:) keyEquivalent:@"x"];
    [commands addItemWithTitle:@"复制" action:@selector(copy:) keyEquivalent:@"c"];
    [commands addItemWithTitle:@"粘贴" action:@selector(paste:) keyEquivalent:@"v"];
    [commands addItemWithTitle:@"全选" action:@selector(selectAll:) keyEquivalent:@"a"];
    edit.submenu=commands;NSApp.mainMenu=bar;
    NSRect avail=NSScreen.mainScreen.visibleFrame;
    double ratio=std::min({1.,(avail.size.width-14)/W,(avail.size.height-42)/H});
    NSRect r=R(0,0,W*ratio,H*ratio);
    self.window=[[NSWindow alloc]initWithContentRect:r styleMask:NSWindowStyleMaskTitled|NSWindowStyleMaskClosable|NSWindowStyleMaskMiniaturizable|NSWindowStyleMaskResizable backing:NSBackingStoreBuffered defer:NO];
    self.window.releasedWhenClosed=NO;
    self.window.title=@"Chromi";
    self.window.contentAspectRatio=NSMakeSize(W,H);
    self.window.contentMinSize=NSMakeSize(W*.66,H*.66);
    self.panel=[[Panel alloc]initWithFrame:r];self.window.contentView=self.panel;
    self.window.delegate=self.panel;[self.window center];
    [self.window makeKeyAndOrderFront:nil];[self.window makeFirstResponder:self.panel];
    [NSApp activateIgnoringOtherApps:YES];
    [self.panel activate];
}
-(NSApplicationTerminateReply)applicationShouldTerminate:(NSApplication*)app{(void)app;return [self.panel allowExit]?NSTerminateNow:NSTerminateCancel;}
-(void)applicationWillTerminate:(NSNotification*)n{(void)n;[self.panel closeSession];}
@end
static void writeBitmap(NSBitmapImageRep* img,NSString* name){
    NSData* data=[img representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
    if(![data writeToFile:name atomically:YES])std::abort();
}
#include "RouteChecks.inc"
#include "PresetChecks.inc"
static int check(NSString* folder){
    Panel* v=[[Panel alloc]initWithFrame:R(0,0,W,H)];v->testMode=true;
    NSImage* icon=emblem();
    auto rep=[[NSBitmapImageRep alloc]initWithData:icon.TIFFRepresentation];
    writeBitmap(rep,[folder stringByAppendingPathComponent:@"Emblem.png"]);
    NSImage* pic=[[NSImage alloc]initWithSize:NSMakeSize(W,H)];
    [pic lockFocusFlipped:YES];[v render];[pic unlockFocus];
    auto bmp=[[NSBitmapImageRep alloc]initWithData:pic.TIFFRepresentation];
    writeBitmap(bmp,[folder stringByAppendingPathComponent:@"Panel.png"]);
    int choices=0,dials=0;
    for(auto h:v->hits){
        if(!NSContainsRect(R(0,0,W,H),h.rect))return 3;
        if(h.kind==Send&&h.id>=16&&h.id<=19){
            [v act:h];if(v->rack.view.p.effect(h.id-16)!=h.val/22)return 4;
            ++choices;
        }else if(h.kind==Knob){[v issue:h.id value:20];if(v->rack.view.p.cc[h.id]!=20)return 5;++dials;}
        else if(h.kind==Power){
            auto& p=v->rack.view.p;bool prev=p.enabled(h.id);[v act:h];
            if(p.enabled(h.id)==prev)return 6;
        }
    }
    if(choices!=20||dials!=16||v->running||v->waiting)return 7;
    [v issue:live::Store value:47];[v issue:69 value:90];[v issue:live::Recall value:47];
    if(v->rack.view.p.cc[69]!=20||!v->rack.view.exists(47))return 8;
    if(!routeChecks(folder))return 9;
    if(!presetChecks(folder))return 10;
    std::printf("PASS choices=%d dials=%d hits=%zu offline\n",choices,dials,v->hits.size());
    return 0;
}
int main(int argc,const char* argv[]){
    @autoreleasepool{
        [NSApplication sharedApplication];
        if(argc==3&&std::string(argv[1])=="--panel-test")return check(str(argv[2]));
        Application* app=[Application new];[NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
        NSApp.delegate=app;[NSApp run];return 0;
    }
}
