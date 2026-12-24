// AUv2 host-side Cocoa view test. No installed plugin or device required.
#import <Cocoa/Cocoa.h>
#import <AudioToolbox/AUCocoaUIView.h>
#import <objc/runtime.h>
#include "LocalLoad.hpp"
#include "../Protocol.hpp"
#include "../../Standalone/Face.inc"
#include <memory>
#define CHECK(...) do{if(!(__VA_ARGS__)){std::fprintf(stderr,"panel test failed at %d: %s\n",__LINE__,#__VA_ARGS__);std::exit(1);}}while(0)
@protocol PanelProbe
-(face::Hit)atPoint:(NSPoint)point;
-(NSMenu*)menuForHit:(face::Hit)hit;
-(BOOL)refresh;
-(void)render;
-(NSModalResponse)presentNameDialog:(NSAlert*)dialog;
-(BOOL)saveSlot:(int)slot name:(NSString*)name revision:(unsigned)revision;
-(BOOL)renameSlot:(int)slot name:(NSString*)name;
-(NSString*)labelForSlot:(int)slot;
@end
static void run(NSString* path,NSString* output){
    AudioComponent component=loadLocal(path);
    AudioUnit unit=nullptr;
    CHECK(!AudioComponentInstanceNew(component,&unit)&&unit);
    CHECK(!AudioUnitInitialize(unit));
    @autoreleasepool{
        AudioUnitCocoaViewInfo info{};
        UInt32 bytes=sizeof info;
        CHECK(!AudioUnitGetProperty(unit,kAudioUnitProperty_CocoaUI,0,0,&info,&bytes));
        CHECK(bytes==sizeof info&&info.mCocoaAUViewBundleLocation&&info.mCocoaAUViewClass[0]);
        NSURL* url=CFBridgingRelease(info.mCocoaAUViewBundleLocation);
        NSString* className=CFBridgingRelease(info.mCocoaAUViewClass[0]);
        CHECK([className isEqualToString:@"CSStudyViewFactory"]);
        NSBundle* bundle=[NSBundle bundleWithURL:url];
        CHECK(bundle&&[bundle load]);
        Class cls=[bundle classNamed:className];
        CHECK(cls&&[cls conformsToProtocol:@protocol(AUCocoaUIBase)]);
        id<AUCocoaUIBase> factory=[[cls alloc]init];
        CHECK(factory.interfaceVersion==0);
        const NSSize preferred=NSMakeSize(1040,624);
        NSView<PanelProbe>* p=(NSView<PanelProbe>*)[factory uiViewForAudioUnit:unit withSize:preferred];
        CHECK(p&&[p refresh]&&[NSStringFromClass(p.class) isEqualToString:@"CSStudyPanel"]);
        const NSSize native=NSMakeSize(face::W,686.4);
        // AppKit computes logical bounds by inverting a fractional scale.
        auto designBounds=[&](NSSize size){
            return std::abs(size.width-native.width)<1e-6 && std::abs(size.height-native.height)<1e-6;
        };
        const NSSize screen=NSScreen.mainScreen.visibleFrame.size;
        const NSSize initial=p.frame.size;
        CHECK(initial.width>0&&initial.height>0);
        CHECK(initial.width<=preferred.width && initial.height<=preferred.height);
        std::fprintf(stderr,"logical bounds %.17g x %.17g\n",double(p.bounds.size.width),double(p.bounds.size.height));
        CHECK(designBounds(p.bounds.size));
        CHECK(std::abs(initial.width/initial.height-native.width/native.height)<1e-5);
        if(screen.width>=preferred.width+32 && screen.height>=preferred.height+100)
            CHECK(NSEqualSizes(initial,preferred));
        else if(screen.width>32 && screen.height>100){
            CHECK(initial.width<=screen.width-32+.01 && initial.height<=screen.height-100+.01);
            CHECK(std::abs(initial.width+32-screen.width)<.01 || std::abs(initial.height+100-screen.height)<.01);
        }
        for(NSSize hint:{NSZeroSize,NSMakeSize(400,300),NSMakeSize(830,528),NSMakeSize(1920,1080)}){
            NSView* other=[factory uiViewForAudioUnit:unit withSize:hint];
            CHECK(other&&other!=p&&NSEqualSizes(other.frame.size,initial));
            CHECK(designBounds(other.bounds.size));
        }
        std::printf("AU view %.1f x %.1f pt, visible desktop %.1f x %.1f pt, 5 size hints checked\n",
                    initial.width,initial.height,screen.width,screen.height);
        NSWindow* host=[[NSWindow alloc]initWithContentRect:NSMakeRect(0,0,initial.width,initial.height)
               styleMask:NSWindowStyleMaskBorderless backing:NSBackingStoreBuffered defer:YES];
        host.releasedWhenClosed=NO;host.contentView=p;
        CHECK(!host.isVisible&&![p acceptsFirstResponder]);
        CHECK(NSEqualSizes(p.frame.size,initial) && designBounds(p.bounds.size));
        auto snapshot=[&](){
            study::Snapshot s{};UInt32 n=sizeof s;
            CHECK(!AudioUnitGetProperty(unit,study::kPanel,0,0,&s,&n)&&n==sizeof s&&s.midi);
            return s;
        };
        auto paint=[&](NSString* name){
            @autoreleasepool{
                const NSSize size=p.frame.size;
                NSImage* image=[[NSImage alloc]initWithSize:size];
                [image lockFocusFlipped:YES];
                NSAffineTransform* transform=[NSAffineTransform transform];
                [transform scaleXBy:size.width/native.width yBy:size.height/native.height];
                [transform concat];
                [p render];
                [image unlockFocus];
                if(name){
                    auto rep=[[NSBitmapImageRep alloc]initWithData:image.TIFFRepresentation];
                    NSData* png=[rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
                    CHECK(png.length>1000&&[png writeToFile:[output stringByAppendingPathComponent:name] atomically:YES]);
                }
            }
        };
        auto mouse=[&](NSEventType type,double x,double y){
            NSPoint pt=[p convertPoint:NSMakePoint(x,y) toView:nil];
            NSEvent* e=[NSEvent mouseEventWithType:type location:pt modifierFlags:0
                timestamp:1 windowNumber:0 context:nil eventNumber:1 clickCount:1 pressure:1];
            if(type==NSEventTypeLeftMouseDown)[p mouseDown:e];
            else if(type==NSEventTypeLeftMouseDragged)[p mouseDragged:e];
            else [p mouseUp:e];
        };
        auto drag=[&](int x,int y,int x2,int y2){
            mouse(NSEventTypeLeftMouseDown,x,y);mouse(NSEventTypeLeftMouseDragged,x2,y2);
            mouse(NSEventTypeLeftMouseUp,x2,y2);
        };
        auto click=[&](int x,int y){mouse(NSEventTypeLeftMouseDown,x,y);mouse(NSEventTypeLeftMouseUp,x,y);};
        paint(@"Chromi.png");
        const auto base=snapshot();
        auto menuAt=[&](int x,int y=105){return [p menuForHit:[p atPoint:NSMakePoint(x,y)]];};
        NSMenu* pcMenu=menuAt(890);
        NSMenu* saveMenu=menuAt(1090);
        CHECK(pcMenu.numberOfItems>=9 && ![pcMenu itemWithTitle:@"另存为…"]);
        CHECK(!base.libraryUnavailable && [[pcMenu itemAtIndex:0].title containsString:@"全局预设库"]);
        CHECK(![pcMenu itemWithTitle:@"旧工程音色"]);
        for(int pc=0;pc<128;pc++){
            auto group=[pcMenu itemAtIndex:1+pc/16].submenu;
            CHECK(group.numberOfItems==16);
            CHECK([[[group itemAtIndex:pc%16] title] isEqualToString:[p labelForSlot:pc]]);
        }
        CHECK(saveMenu.numberOfItems==2);
        CHECK([[saveMenu itemAtIndex:0].title isEqualToString:@"保存当前"]);
        CHECK([[saveMenu itemAtIndex:1].title isEqualToString:@"另存为…"]);
        CHECK(base.view.focus<0 && ![saveMenu itemAtIndex:0].enabled && [saveMenu itemAtIndex:1].enabled);
        constexpr int midiX=842,keepX=976,syncX=1086,headerY=38;
        for(int x:{330,625,780,906,1045})CHECK(![p atPoint:NSMakePoint(x,headerY)].kind);
        for(int x:{599,625,737,780})CHECK(![p atPoint:NSMakePoint(x,105)].kind);
        for(int x:{785,midiX,899})CHECK([p atPoint:NSMakePoint(x,headerY)].kind==face::MidiPanel);
        CHECK([p atPoint:NSMakePoint(keepX,headerY)].kind==face::Aux);
        CHECK([p atPoint:NSMakePoint(syncX,headerY)].kind);
        auto checkEdges=[&]{
            // The original controls and brand help retain their exact bounds.
            for(int x:{44,106})CHECK([p atPoint:NSMakePoint(x,headerY)].kind==face::Info);
            for(int x:{227,494,761})CHECK(![p atPoint:NSMakePoint(x,headerY)].kind);
            auto tap=[p atPoint:NSMakePoint(65,667)];
            auto power=[p atPoint:NSMakePoint(1030,667)];
            CHECK(tap.kind==face::Tap&&NSEqualRects(tap.rect,NSMakeRect(23,638,116,31)));
            CHECK(power.kind==face::Bye&&NSEqualRects(power.rect,NSMakeRect(935,585,186,84)));
            CHECK(NSContainsRect(p.bounds,tap.rect)&&NSContainsRect(p.bounds,power.rect));
            CHECK(!NSPointInRect(NSMakePoint(1092,705),p.bounds));
            for(int x:{28,494,936,1092})CHECK(![p atPoint:NSMakePoint(x,705)].kind);
        };
        checkEdges();
        CHECK([p atPoint:NSMakePoint(1040,105)].kind==face::NextPC);
        CHECK([p atPoint:NSMakePoint(870,616)].kind==face::Trails);
        CHECK(base.view.p.trails);
        click(870,616);CHECK(!snapshot().view.p.trails);
        paint(@"Chromi-trails-off.png");
        click(870,616);CHECK(snapshot().view.p.trails);
        auto dispatch=[&](NSMenuItem* item){
            CHECK(item.enabled&&item.target==p&&[NSApp sendAction:item.action to:item.target from:item]);
        };
        auto channelMenu=[&](int selected){
            CHECK(snapshot().view.channel==selected);
            NSMenu* menu=menuAt(midiX,headerY);
            CHECK(menu.numberOfItems==17);
            for(int i=0;i<=16;++i){
                NSMenuItem* row=[menu itemAtIndex:i];
                NSString* title=i?[NSString stringWithFormat:@"CH %d",i]:@"全部通道";
                CHECK(row.enabled && !row.submenu && [row.title isEqualToString:title]);
                CHECK(row.state==(i==selected?NSControlStateValueOn:NSControlStateValueOff));
            }
            return menu;
        };
        for(int i=1;i<=16;++i)dispatch([channelMenu(i-1) itemAtIndex:i]);
        channelMenu(16);
        CHECK(!base.follow);
        click(syncX,headerY);
        CHECK(snapshot().follow && snapshot().view.channel==16);
        paint(@"Chromi-SYNC.png");
        click(syncX,headerY);CHECK(snapshot().follow==base.follow);
        dispatch([channelMenu(16) itemAtIndex:0]);
        channelMenu(0);
        auto keepMenu=menuAt(keepX,headerY);
        CHECK(keepMenu.numberOfItems>=4);
        for(int i=0;i<4;++i)
            CHECK(([keepMenu itemAtIndex:i].state==NSControlStateValueOn)==bool(base.view.p.dualMask&(1u<<i)));
        dispatch([keepMenu itemAtIndex:0]);
        CHECK(snapshot().view.p.dualMask==(base.view.p.dualMask^1u));
        auto updated=menuAt(keepX,headerY);
        CHECK([updated itemAtIndex:0].state!=[keepMenu itemAtIndex:0].state);
        dispatch([updated itemAtIndex:0]);
        CHECK(snapshot().view.p.dualMask==base.view.p.dualMask && snapshot().view.p.dualBits==base.view.p.dualBits);
        click(998,625);CHECK(snapshot().view.p.master()!=base.view.p.master());click(998,625);
        click(237,168);CHECK(snapshot().view.p.enabled(0)!=base.view.p.enabled(0));
        click(98,265);CHECK(snapshot().view.p.effect(0)==2);
        drag(93,396,93,376);CHECK(snapshot().view.p.cc[64]==base.view.p.cc[64]+17);
        paint(nil);drag(90,168,940,168);const auto reordered=snapshot();
        CHECK(reordered.view.p.order==chroma::Order{1,2,3,0});
        paint(nil);drag(90,168,920,20);CHECK(snapshot().view.p.order==reordered.view.p.order);
        CHECK([p saveSlot:127 name:@"夜雨" revision:reordered.view.recallRevision]);
        CHECK([p renameSlot:127 name:@"日落"]);
        CHECK([[p labelForSlot:127]isEqualToString:@"PC 127  日落"]);
        CHECK(snapshot().view.exists(127)&&snapshot().view.focus==127&&snapshot().isGlobal(127));
        CHECK(![menuAt(890) itemWithTitle:@"旧工程音色"]);
        click(1035,104);CHECK(snapshot().view.focus==0);
        CHECK([menuAt(1090) itemAtIndex:0].enabled);
        click(818,104);CHECK(snapshot().view.focus==127);
        paint(@"Chromi-PC127.png");
        checkEdges(); // The transient recall notice has no hit target.
        CHECK([menuAt(890) itemWithTitle:@"改名…"].enabled);

        // Exercise the production menu targets and actual AppKit dialog fields.
        // Replace just the blocking modal presentation in this test process.
        Method method=class_getInstanceMethod(p.class,@selector(presentNameDialog:));
        CHECK(method);
        auto operateItem=[&](NSMenuItem* item,int count,NSModalResponse (^answer)(NSAlert*,int)){
            __block int seen=0;
            IMP probe=imp_implementationWithBlock(^NSModalResponse(id,NSAlert* dialog){
                CHECK(seen<count && dialog.buttons.count==2);
                return answer(dialog,seen++);
            });
            IMP original=method_setImplementation(method,probe);
            dispatch(item);
            CHECK(method_setImplementation(method,original)==probe);
            CHECK(imp_removeBlock(probe) && seen==count);
        };
        auto operate=[&](NSInteger index,int count,NSModalResponse (^answer)(NSAlert*,int)){
            operateItem([menuAt(1090) itemAtIndex:index],count,answer);
        };
        auto parameter=[&](UInt32 key,int value){
            CHECK(!AudioUnitSetParameter(unit,key,kAudioUnitScope_Global,0,value,0));
            CHECK([p refresh]);
        };
        auto destination=[](NSAlert* dialog,int source,int next,NSString* name,int target,NSString* newName){
            CHECK([dialog.informativeText containsString:@"全局"]);
            NSTextField* field=(NSTextField*)[dialog.accessoryView viewWithTag:601];
            NSPopUpButton* list=(NSPopUpButton*)[dialog.accessoryView viewWithTag:602];
            CHECK(field && [field.stringValue isEqualToString:name]);
            CHECK(list && list.selectedItem.tag==next);
            for(int i=0;i<128;++i){
                NSMenuItem* slot=[list.menu itemWithTag:i];
                CHECK(slot && slot.enabled==(i!=source));
            }
            CHECK([list selectItemWithTag:target]);
            field.stringValue=newName;
        };
        auto captureForm=^(NSAlert* dialog){
            [dialog layout];
            NSView* body=dialog.window.contentView;
            [body layoutSubtreeIfNeeded];
            NSView* form=dialog.accessoryView;
            CHECK(form && NSContainsRect(body.bounds,form.frame));
            auto rep=[body bitmapImageRepForCachingDisplayInRect:body.bounds];
            [body cacheDisplayInRect:body.bounds toBitmapImageRep:rep];
            // An offscreen window has no compositor behind its transparent content.
            NSImage* preview=[[NSImage alloc]initWithSize:body.bounds.size];
            [preview lockFocus];
            [NSColor.windowBackgroundColor setFill]; NSRectFill(body.bounds);
            [rep drawInRect:body.bounds fromRect:NSZeroRect operation:NSCompositingOperationSourceOver fraction:1.0 respectFlipped:NO hints:nil];
            [preview unlockFocus];
            auto composite=[[NSBitmapImageRep alloc]initWithData:preview.TIFFRepresentation];
            NSData* png=[composite representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
            CHECK(png.length>1000 && [png writeToFile:[output stringByAppendingPathComponent:@"Chromi-SaveAs.png"] atomically:YES]);
        };
        const int sourceValue=snapshot().view.p.cc[69];
        const int edit=sourceValue==95?96:95;
        parameter(69,edit);
        const unsigned writes=snapshot().view.writes;
        operate(1,1,^NSModalResponse(NSAlert* dialog,int){
            destination(dialog,127,0,@"日落",0,@"取消");
            return NSAlertSecondButtonReturn;
        });
        CHECK(snapshot().view.focus==127 && !snapshot().view.exists(0));
        CHECK(snapshot().view.p.cc[69]==edit && snapshot().view.writes==writes);
        operate(1,1,^NSModalResponse(NSAlert* dialog,int){
            captureForm(dialog);
            destination(dialog,127,0,@"日落",0,@"副本");
            return NSAlertFirstButtonReturn;
        });
        CHECK(snapshot().view.focus==0 && snapshot().view.exists(0) && snapshot().view.writes==writes+1);
        CHECK([[p labelForSlot:0] isEqualToString:@"PC 0  副本"]);
        click(818,104);CHECK(snapshot().view.focus==127 && snapshot().view.p.cc[69]==sourceValue);
        CHECK([[p labelForSlot:127] isEqualToString:@"PC 127  日落"]);
        click(1035,104);CHECK(snapshot().view.focus==0 && snapshot().view.p.cc[69]==edit);
        operate(1,2,^NSModalResponse(NSAlert* dialog,int step){
            if(!step)destination(dialog,0,1,@"副本",127,@"不可覆盖");
            else CHECK(!dialog.accessoryView && dialog.buttons[1].hasDestructiveAction &&
                       [dialog.informativeText containsString:@"所有工程"]);
            return NSAlertFirstButtonReturn;
        });
        CHECK(snapshot().view.focus==0 && snapshot().view.writes==writes+1);
        CHECK([[p labelForSlot:127] isEqualToString:@"PC 127  日落"]);
        operate(1,1,^NSModalResponse(NSAlert* dialog,int){
            destination(dialog,0,1,@"副本",1,@"已切换");
            parameter(study::kProgram,127);
            return NSAlertFirstButtonReturn;
        });
        CHECK(snapshot().view.focus==127 && !snapshot().view.exists(1));
        CHECK(snapshot().view.writes==writes+1 && snapshot().view.p.cc[69]==sourceValue);
        parameter(69,edit);
        operate(0,1,^NSModalResponse(NSAlert* dialog,int){
            CHECK(!dialog.accessoryView && dialog.buttons[1].hasDestructiveAction);
            CHECK([dialog.informativeText containsString:@"所有工程"]);
            return NSAlertSecondButtonReturn;
        });
        CHECK(snapshot().view.focus==127 && snapshot().view.writes==writes+2);
        CHECK([[p labelForSlot:127] isEqualToString:@"PC 127  日落"]);
        click(1035,104);click(818,104);
        CHECK(snapshot().view.focus==127 && snapshot().view.p.cc[69]==edit);
        parameter(69,sourceValue);
        operate(1,2,^NSModalResponse(NSAlert* dialog,int step){
            if(!step){
                destination(dialog,127,1,@"日落",0,@"已覆盖");
                return NSAlertFirstButtonReturn;
            }
            CHECK(!dialog.accessoryView && dialog.buttons[1].hasDestructiveAction);
            return NSAlertSecondButtonReturn;
        });
        CHECK(snapshot().view.focus==0 && snapshot().view.writes==writes+3);
        CHECK([[p labelForSlot:0] isEqualToString:@"PC 0  已覆盖"]);
        click(818,104);CHECK(snapshot().view.focus==127 && snapshot().view.p.cc[69]==edit);
        [p setFrameSize:NSMakeSize(858,514.8)];paint(nil);
        CHECK(NSEqualSizes(p.frame.size,NSMakeSize(858,514.8)) && designBounds(p.bounds.size));
        checkEdges();
        click(syncX,headerY);CHECK(snapshot().follow);
        click(syncX,headerY);CHECK(snapshot().follow==base.follow);
        click(1035,104);CHECK(snapshot().view.focus==0 && snapshot().view.p.cc[69]==sourceValue);
        click(1035,104);CHECK(snapshot().view.focus==1 && !snapshot().view.exists(1));
        operate(0,1,^NSModalResponse(NSAlert* dialog,int){
            NSTextField* field=(NSTextField*)[dialog.accessoryView viewWithTag:601];
            CHECK(field && ![dialog.accessoryView viewWithTag:602]);
            field.stringValue=@"新位置";
            return NSAlertFirstButtonReturn;
        });
        CHECK(snapshot().view.focus==1 && snapshot().view.writes==writes+4);
        CHECK([[p labelForSlot:1] isEqualToString:@"PC 1  新位置"]);
        // An old project supplies one unused PC and one collision. Keep the
        // latter accessible without letting Save Current overwrite the global.
        {
            auto old=std::make_unique<chroma::Session>();
            CHECK(old->prepare(48000,live::firstPatch()));
            CHECK(old->setCC(69,37)&&old->store(127)&&old->setCC(69,48)&&old->store(2));
            chroma::Bank::Names names{};names[2]="Local";names[127]="Legacy";
            const auto encoded=chroma::Bank::encodeNamed(*old,names);
            CHECK(!encoded.empty());
            NSData* bank=[NSData dataWithBytes:encoded.data() length:encoded.size()];
            CFDataRef data=(__bridge CFDataRef)bank;
            CHECK(!AudioUnitSetProperty(unit,study::kBankData,0,0,&data,sizeof data)&&[p refresh]);
        }
        const auto merged=snapshot();
        CHECK(merged.isGlobal(127)&&merged.isLegacy(127)&&merged.isLegacy(2)&&!merged.isGlobal(2));
        CHECK([[p labelForSlot:2] containsString:@"工程"]&&[[p labelForSlot:2] containsString:@"Local"]);
        CHECK([[p labelForSlot:127] isEqualToString:@"PC 127  日落"]);
        NSMenu* mergedMenu=menuAt(890);
        NSMenu* oldMenu=[mergedMenu itemWithTitle:@"旧工程音色"].submenu;
        CHECK(oldMenu.numberOfItems==1);
        dispatch([oldMenu itemWithTitle:@"PC 127"]);
        CHECK(snapshot().view.focus==-1&&snapshot().view.p.cc[69]==37);
        CHECK(![menuAt(1090) itemAtIndex:0].enabled);
        operate(1,1,^NSModalResponse(NSAlert* dialog,int){
            destination(dialog,-1,3,@"",3,@"旧音色副本");
            return NSAlertFirstButtonReturn;
        });
        CHECK(snapshot().view.focus==3&&snapshot().isGlobal(3)&&snapshot().view.p.cc[69]==37);
        auto choose=[&](int pc){
            auto group=[menuAt(890) itemAtIndex:1+pc/16].submenu;
            dispatch([group itemAtIndex:pc%16]);
        };
        choose(127);CHECK(snapshot().view.focus==127&&snapshot().view.p.cc[69]==edit);
        choose(2);CHECK(snapshot().view.focus==2&&snapshot().view.p.cc[69]==48);
        operateItem([menuAt(890) itemWithTitle:@"改名…"],1,^NSModalResponse(NSAlert* dialog,int){
            CHECK([dialog.informativeText containsString:@"所有工程"]);
            NSTextField* field=(NSTextField*)[dialog.accessoryView viewWithTag:601];
            CHECK(field&&[field.stringValue isEqualToString:@"Local"]);
            field.stringValue=@"共享音色";
            return NSAlertFirstButtonReturn;
        });
        CHECK(snapshot().isGlobal(2)&&[[p labelForSlot:2] isEqualToString:@"PC 2  共享音色"]);
        choose(3);CHECK(snapshot().view.p.cc[69]==37);
        for(int i=4;i<127;i++)
            CHECK([p saveSlot:i name:@"占用" revision:snapshot().view.recallRevision]);
        const auto full=snapshot().view;
        CHECK(full.focus==126);
        operate(1,1,^NSModalResponse(NSAlert* dialog,int){
            NSPopUpButton* list=(NSPopUpButton*)[dialog.accessoryView viewWithTag:602];
            CHECK(list && !list.selectedItem && ![list.menu itemWithTag:126].enabled);
            return NSAlertFirstButtonReturn;
        });
        CHECK(snapshot().view.writes==full.writes && snapshot().view.focus==126);
        operate(1,2,^NSModalResponse(NSAlert* dialog,int step){
            if(!step){
                NSPopUpButton* list=(NSPopUpButton*)[dialog.accessoryView viewWithTag:602];
                CHECK([list selectItemWithTag:127]);
            }else CHECK(dialog.buttons[1].hasDestructiveAction);
            return NSAlertFirstButtonReturn;
        });
        CHECK(snapshot().view.writes==full.writes && snapshot().view.focus==126);
        CHECK([[p labelForSlot:127] isEqualToString:@"PC 127  日落"]);
        host.contentView=nil;[host close];
    }
    CHECK(!AudioUnitUninitialize(unit));
    CHECK(!AudioComponentInstanceDispose(unit));
    std::printf("PASS Cocoa aumf UI factory, cropped AU, brand help, no footer, meter panel, header MIDI CH/keep menu/SYNC, trails toggle, bypass, power, effect, knob, routing, cancel, flat MIDI channel menu (All and 1-16) with exclusive selection, 128 PC browse/save targets, PC 127 save/name/wrap, Save Current, Save As, source retention, cancellation, global overwrite guard, legacy recall and copy, project rename, concurrent Program change, full bank protection, resize\n");
}
int main(int argc,const char** argv){
    @autoreleasepool{
        CHECK(argc==3);[NSApplication sharedApplication];
        run([NSString stringWithUTF8String:argv[1]],[NSString stringWithUTF8String:argv[2]]);
    }
}
