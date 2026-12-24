// Offline only. Real AppKit mouse events delivered directly to an unshown
// panel. No event tap, device manager, bank URL, MIDI port or audio device.
static bool routeChecks(NSString* folder){
    NSWindow* host=[[NSWindow alloc]initWithContentRect:R(0,0,W,H)
        styleMask:NSWindowStyleMaskBorderless backing:NSBackingStoreBuffered defer:YES];
    host.releasedWhenClosed=NO;
    Panel* v=[[Panel alloc]initWithFrame:R(0,0,W,H)];v->testMode=true;
    host.contentView=v;
    auto& rack=v->rack;
    auto& patch=rack.view.p;
#define CHECK_ROUTE(expr) do {if(!(expr)){std::fprintf(stderr,"route check failed line %d: %s\n",__LINE__,#expr);return false;}}while(0)
    auto render=[&](NSString* filename){
        @autoreleasepool {
            NSImage* image=[[NSImage alloc]initWithSize:NSMakeSize(W,H)];
            [image lockFocusFlipped:YES];[v render];[image unlockFocus];
            if(filename){
                auto bitmap=[[NSBitmapImageRep alloc]initWithData:image.TIFFRepresentation];
                writeBitmap(bitmap,[folder stringByAppendingPathComponent:filename]);
            }
        }
    };
    auto mouse=[&](NSEventType type,double x,double y){
        NSPoint p=[v convertPoint:NSMakePoint(x,y) toView:nil];
        NSEvent* e=[NSEvent mouseEventWithType:type location:p modifierFlags:0
            timestamp:1 windowNumber:0 context:nil eventNumber:1 clickCount:1 pressure:1];
        if(type==NSEventTypeLeftMouseDown)[v mouseDown:e];
        else if(type==NSEventTypeLeftMouseDragged)[v mouseDragged:e];
        else [v mouseUp:e];
    };
    auto down=[&](double x,double y){mouse(NSEventTypeLeftMouseDown,x,y);};
    auto drag=[&](double x,double y){mouse(NSEventTypeLeftMouseDragged,x,y);};
    auto up=[&](double x,double y){mouse(NSEventTypeLeftMouseUp,x,y);};
    auto tap=[&](double x,double y){down(x,y);up(x,y);};
    auto hit=[&](double x,double y){return [v atPoint:NSMakePoint(x,y)];};
    auto adjust=[&](int n){[v issue:live::OrderChange value:n];};
    const chroma::Order start{0,1,2,3},alternate{0,3,1,2};
    render(nil);
    // The former routing menu has no stale hit target. The two widened
    // controls retain independent vertical drags, including the old menu area.
    CHECK_ROUTE(v->hits.size()==74); // Rename moved into the PC menu.
    CHECK_ROUTE(hit(23,106).kind==InPad&&hit(272,106).kind==InPad);
    CHECK_ROUTE(hit(297,106).kind==OutPad&&hit(546,106).kind==OutPad);
    for(int px=368;px<570;px++){
        const int k=hit(px,104).kind;
        CHECK_ROUTE(k==OutPad||k==0);
    }
    CHECK_ROUTE(hit(564,105).kind==0&&hit(592,105).kind==MidiPanel);
    CHECK_ROUTE(hit(739,105).kind==Aux&&hit(862,654).id==live::Dual);
    down(254,106);drag(254,86);up(254,86);
    CHECK_ROUTE(rack.view.trim>0&&rack.view.listen==-12);
    down(472,106);drag(472,126);up(472,126);
    CHECK_ROUTE(rack.view.listen<-12&&rack.view.trim>0);
    [v issue:live::Input value:0];[v issue:live::Listen value:-12];
    const auto initial=patch.cc;
    down(blockLeft(3)+90,168);drag(blockLeft(1)+162,208);
    CHECK_ROUTE(v->moving.preview() && patch.order==start);
    render(@"Drag.png");
    CHECK_ROUTE(v->drawnOrder==alternate);
    up(blockLeft(1)+162,208);
    render(@"Order.png");
    CHECK_ROUTE(patch.order==alternate && patch.cc==initial);
    [v issue:live::Store value:43];adjust(0);[v issue:live::Recall value:43];
    CHECK_ROUTE(patch.order==alternate && patch.cc==initial);
    int drops=0,bindings=0;
    for(int n=0;n<24;++n){
        @autoreleasepool {
            const auto base=live::orderFor(n);
            CHECK_ROUTE(live::orderIndex(base)==n);
            adjust(n);render(nil);
            CHECK_ROUTE(v->drawnOrder==base);
            for(int from=0;from<4;++from){
                const int i=base[from];const double x=blockLeft(from);
                CHECK_ROUTE(hit(x+80,169).kind==Move && hit(x+80,169).id==i);
                CHECK_ROUTE(hit(x+221,169).kind==Power && hit(x+221,169).id==i);
                for(int k=0;k<5;++k){
                    Hit cell=hit(x+73,210+29*k);
                    CHECK_ROUTE(cell.kind==Send && cell.id==16+i && cell.val==22*k);
                }
                CHECK_ROUTE(hit(x+70,396).id==(i==3?71:64+2*i));
                CHECK_ROUTE(hit(x+194,396).id==(i==3?79:65+2*i));
                if(i==3){
                    for(int k=0;k<3;++k){
                        auto h=hit(x+60+75*k,505);
                        CHECK_ROUTE(h.kind==Filter && h.id==84 && h.val==44*k);
                    }
                }else{
                    CHECK_ROUTE(hit(x+70,487).id==72+2*i && hit(x+194,487).id==73+2*i);
                }
                ++bindings;
                for(int to=0;to<4;++to){
                    adjust(n);
                    auto revision=rack.view.orderRevision;
                    auto expected=base;
                    for(int j=from;j!=to;){
                        const int next=j+(j<to?1:-1);std::swap(expected[j],expected[next]);j=next;
                    }
                    down(x+15,169);
                    CHECK_ROUTE(v->moving.armed() && !v->moving.lifted);
                    drag(blockLeft(3-from)+40,270);
                    drag(blockLeft(to)+130,370);
                    CHECK_ROUTE(patch.order==base && patch.cc==initial && v->moving.proposal()==expected);
                    up(blockLeft(to)+130,370);
                    CHECK_ROUTE(patch.order==expected && patch.cc==initial && !v->moving.armed());
                    CHECK_ROUTE(rack.view.orderRevision==revision+unsigned(from!=to));
                    ++drops;
                }
            }
        }
    }
    // A switch and a knob must address the module at its new position.
    adjust(live::orderIndex(alternate));render(nil);
    const double x=blockLeft(1);
    const auto flags=patch.cc;
    tap(x+217,169);CHECK_ROUTE(patch.cc[106]!=flags[106]);
    tap(x+82,169);CHECK_ROUTE(patch.cc==flags);
    tap(x+15,169);CHECK_ROUTE(patch.cc==flags);
    tap(x+90,210+29*3);CHECK_ROUTE(patch.effect(3)==3 && patch.enabled(3));
    tap(x+210,505);CHECK_ROUTE(patch.style()==2);
    down(x+70,396);drag(x+70,368);up(x+70,368);
    CHECK_ROUTE(patch.cc[71]>flags[71] && patch.cc[66]==flags[66] && patch.order==alternate);
    [v issue:live::Recall value:43];
    CHECK_ROUTE(patch.cc==initial);
    adjust(0);render(nil);
    // Cancel on release outside, loss of focus, resize, Esc, or a preset.
    auto begin=[&](){down(948,169);drag(422,184);};
    begin();drag(422,620);up(422,620);CHECK_ROUTE(patch.order==start);
    begin();[v windowDidResignKey:[NSNotification notificationWithName:NSWindowDidResignKeyNotification object:host]];up(422,184);CHECK_ROUTE(patch.order==start);
    begin();[v setFrameSize:NSMakeSize(W*.66,H*.66)];up(422,184);CHECK_ROUTE(patch.order==start);
    for(double ratio:{.66,1.,1.3}){
        [v setFrameSize:NSMakeSize(W*ratio,H*ratio)];
        render(nil);begin();CHECK_ROUTE(v->moving.preview());
        up(422,184);CHECK_ROUTE(patch.order==alternate);
        adjust(0);
    }
    [v setFrameSize:NSMakeSize(W,H)];render(nil);
    begin();
    [v keyDown:[NSEvent keyEventWithType:NSEventTypeKeyDown location:NSZeroPoint modifierFlags:0
        timestamp:1 windowNumber:0 context:nil characters:@"\033" charactersIgnoringModifiers:@"\033"
        isARepeat:NO keyCode:53]];
    up(422,184);CHECK_ROUTE(patch.order==start && !v->moving.armed());
    begin();[v issue:live::Recall value:43];up(64,170);
    CHECK_ROUTE(patch.order==alternate && patch.cc==initial);
    // Simulate callback boundaries without starting an audio driver.
    adjust(0);render(nil);rack.beforeStart();v->running=true;
    auto process=[&](){
        float in[64]={},l[64],r[64];
        live::Rack::process(&rack,in,in,l,r,64);rack.poll();[v checkMessages];
    };
    begin();process();CHECK_ROUTE(patch.order==start);
    up(422,184);render(nil);
    CHECK_ROUTE(v->drawnOrder==alternate && patch.order==start);
    process();CHECK_ROUTE(patch.order==alternate && v->pendingOrder<0);
    adjust(0);process();render(nil);
    // A recall already enqueued before the drop wins even if the UI has
    // not yet received a new snapshot at mouse-up.
    begin();[v issue:live::Recall value:43];up(80,169);process();
    CHECK_ROUTE(patch.order==alternate && v->pendingOrder<0);
    render(nil);begin();
    int filled=0;while(rack.post({live::Channel,0},true))++filled;
    up(80,169);
    CHECK_ROUTE(filled>0 && v->pendingOrder<0 && !v->moving.armed());
    v->running=false;rack.afterStop();
    CHECK_ROUTE(patch.order==alternate && !host.visible && !v->timer && !v->library.busy());
    host.contentView=nil;
    std::printf("PASS permutations=24 drags=%d bindings=%d sizes=3 preset=1 stale=1 queue=1 offline\n",drops,bindings);
#undef CHECK_ROUTE
    return true;
}
