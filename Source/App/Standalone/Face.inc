// Instrument panel, coordinates in logical points. Rendered by AppKit.
namespace face {
constexpr double W=1144,H=726;
using Color=unsigned;
constexpr Color paper=0xf2eddf,light=0xfffcf1,ink=0x242828,sub=0x676a60,coal=0x202625;
constexpr Color hues[]={0xe97f54,0xc5cb61,0x74bcc5,0xb3a1d0};
constexpr Color green=0xbce787, dim=0xabb2aa, rim=0x464f4d;
NSString* const names[]={@"CHARACTER",@"MOVEMENT",@"DIFFUSION",@"TEXTURE"};
NSString* const keepMenuTitle=@"选择保留模块";
NSString* const moduleDescriptions[]={@"失真与动态",@"调制与移调",@"延迟与混响",@"音色质感"};
NSString* keepActionTitle(const chroma::Patch& p){
    // Show the next action. A disabled master or empty group uses the FX switch.
    if(!p.master())return @"开启效果";
    if(p.dualBits)return @"恢复原状";
    return p.dualMask&&p.dualMask!=15?@"只留所选":@"关闭效果";
}
NSString* const sounds[][5]={
 {@"DRIVE",@"SWEETEN",@"FUZZ",@"HOWL",@"SWELL"},
 {@"DOUBLER",@"VIBRATO",@"PHASER",@"TREMOLO",@"PITCH"},
 {@"CASCADE",@"REELS",@"SPACE",@"COLLAGE",@"REVERSE"},
 {@"FILTER",@"SQUASH",@"CASSETTE",@"BROKEN",@"INTERFERENCE"}};
enum Action {Send=1,Knob,DeviceList,Source,Dest,Play,Reload,Presets,Write,Rename,Move,Clock,Trails,Aux,MidiPanel,
    InPad,OutPad,Gesture,Loop,Route,Bye,Tap,Filter,Power,PrevPC,NextPC,Info};
struct Hit {NSRect rect; int kind,id,val;};
NSColor* col(Color c,float opacity=1){
    return [NSColor colorWithSRGBRed:((c>>16)&255)/255. green:((c>>8)&255)/255. blue:(c&255)/255. alpha:opacity];
}
NSRect R(double x,double y,double w,double h){return NSMakeRect(x,y,w,h);}
void plate(NSRect r,Color c,double radius=0,float opacity=1){
    [col(c,opacity) setFill];
    [[NSBezierPath bezierPathWithRoundedRect:r xRadius:radius yRadius:radius] fill];
}
void disc(double x,double y,double r,Color c,float opacity=1){
    [col(c,opacity)setFill];
    [[NSBezierPath bezierPathWithOvalInRect:R(x-r,y-r,2*r,2*r)]fill];
}
void line(double x,double y,double X,double Y,Color c,double size=1,float opacity=1){
    auto p=[NSBezierPath bezierPath];
    [p moveToPoint:NSMakePoint(x,y)];[p lineToPoint:NSMakePoint(X,Y)];
    p.lineWidth=size;p.lineCapStyle=NSLineCapStyleRound;
    [col(c,opacity)setStroke];[p stroke];
}
NSString* str(const std::string& x){return [NSString stringWithUTF8String:x.c_str()]?:@"—";}
NSString* num(int value){return [NSString stringWithFormat:@"%d",value];}
NSString* slot(int i){
    if(i<0||i>=chroma::programCount)return @"选择 PC 预设";
    return [NSString stringWithFormat:@"PC %d",i];
}
void txt(NSString* t,NSRect r,double size,Color c,int weight=1,int align=0,float space=0){
    NSFont* f=weight==3?[NSFont monospacedDigitSystemFontOfSize:size weight:NSFontWeightSemibold]:
        [NSFont systemFontOfSize:size weight:weight==2?NSFontWeightBold:(weight==1?NSFontWeightMedium:NSFontWeightRegular)];
    auto p=[NSMutableParagraphStyle new];
    p.alignment=align<0?NSTextAlignmentLeft:align>0?NSTextAlignmentRight:NSTextAlignmentCenter;
    p.lineBreakMode=NSLineBreakByTruncatingTail;
    auto a=@{NSFontAttributeName:f, NSForegroundColorAttributeName:col(c),NSParagraphStyleAttributeName:p,NSKernAttributeName:@(space)};
    CGFloat h=ceil([t sizeWithAttributes:a].height);
    [t drawInRect:R(r.origin.x,r.origin.y+round((r.size.height-h)/2),r.size.width,h+2) withAttributes:a];
}
void mark(double x,double y,double s){
    for(int i=0;i<4;i++){
        auto p=[NSBezierPath bezierPath];
        [p moveToPoint:NSMakePoint(x+s*(.14+.218*i),y)];
        [p relativeLineToPoint:NSMakePoint(s*.177,0)];
        [p relativeLineToPoint:NSMakePoint(-s*.14,s*.79)];
        [p relativeLineToPoint:NSMakePoint(-s*.177,0)];
        [p closePath];[col(hues[i])setFill];[p fill];
    }
}
void meter(NSRect r,float peak,bool alert){
    double d=peak>0?20*std::log10(peak):-90;
    for(int j=0;j<22;j++){
        bool on=d>=-54.+j*2.5;
        Color c=j>=20?0xff694c:j>=17?0xe2c358:0xb7df82;
        double w=r.size.width/22;
        plate(R(r.origin.x+j*w,r.origin.y,w-1.5,r.size.height),on|| (alert&&j==21)?c:0x474f4c,1);
    }
}
void dial(double x,double y,int n,NSString* title,Color c,bool dark){
    const double rad=24., arc=4.71238898038, angle=2.35619449+arc*n/127.;
    const Color text=dark?light:ink;
    for(int i=0;i<=20;i++){
        double a=2.35619449+arc*i/20.,z=i%5==0?33:31;
        line(x+28*cos(a),y+28*sin(a),x+z*cos(a),y+z*sin(a),text,i%5==0?1.6:1,i%5==0?.92:.42);
    }
    disc(x,y+3,rad+1,0x080808,.30);
    disc(x,y+1,rad+1,0x101413);
    disc(x,y-1,rad,dark?0xece9d8:0x313735);
    disc(x,y-1,rad-1.5,dark?0xfffcf2:0x232725);
    disc(x,y-1,rad-5,dark?0xedeadf:0x2f3331);
    line(x+12*cos(angle),y-1+12*sin(angle),x+21*cos(angle),y-1+21*sin(angle),dark?ink:c,3.8);
    txt(num(n),R(x-19,y-9,38,16),10.5,dark?ink:light,3);
    txt(title,R(x-64,y+30,128,17),10.5,text,2,0,.6);
}
NSImage* emblem(){
    auto image=[[NSImage alloc] initWithSize:NSMakeSize(1024,1024)];
    [image lockFocusFlipped:YES];
    plate(R(76,76,872,872),0x141b1a,202);
    plate(R(83,83,858,850),0x313a37,193);
    plate(R(98,98,828,820),coal,181);
    // Center the exact four stripes from the panel on the macOS tile.
    constexpr double size=615;
    mark((1024-.971*size)/2,(1024-.79*size)/2,size);
    [image unlockFocus];return image;
}
} // namespace face
