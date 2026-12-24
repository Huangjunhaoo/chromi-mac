#pragma once
#include "common.hpp"

namespace chroma {

// R483. Floating point approximations, independent of any firmware binary.
// Knobs are already smoothed. All detector gains are linked across channels.
class Character {
    static float clean(float v) {
        return std::isfinite(v) && std::fabs(v)>1.e-22f ? v : 0.f;
    }
    static Frame tidy(Frame v) { return {clean(v.l),clean(v.r)}; }
    static float unit(float v) { return clamp(clean(v),0.f,1.f); }
    static Frame limit(Frame v,float b) {
        return {clamp(clean(v.l),-b,b),clamp(clean(v.r),-b,b)};
    }
    static Frame fade(Frame x,Frame y,float w) { return x+(y-x)*w; }
    static Frame lp(Frame x,Frame& z,float k) {
        z=tidy(z+(x-z)*k);
        return z;
    }
    static float cubic(float x) {
        x=clamp(x,-1.f,1.f);
        return x*(1.f-x*x*(1.f/3.f));
    }
    static Frame sat(Frame x,float bias=0.f) {
        const float dc=cubic(bias);
        return {cubic(x.l+bias)-dc,cubic(x.r+bias)-dc};
    }
    static float follow(float x,float& state,float up,float down) {
        state=clean(state+(x-state)*(x>state?up:down));
        return state;
    }
    template<int N>
    static float table(const float (&v)[N],float x) {
        const float a=unit(x)*float(N-1);
        const int i=std::min(N-2,int(a));
        return lerp(v[i],v[i+1],a-float(i));
    }

    struct Memory {
        float power=0,peak=0,slow=0,gate=0,rise=0;
        float sweet=-1;
        bool open=false;
        int silence=0,cursor=0;
        Frame tilt{},split{},front{},inter{},tone{},dc{},regen{};
        Frame reson[8]{},dry[16]{},bass[16]{};
    };
    struct Halfband {
        Frame up[16]{},even[16]{},odd[16]{};
    };
    Memory state[5]{};
    Halfband history{};
    float tap[7]{};
    float fs=48000,tiltK=0,splitK=0,blockDC=0,interK=0,brightK=0;
    float atk=0,rel=0,pkAtk=0,pkRel=0,slowK=0,gateUp=0,gateDown=0,sweetK=0;

    float pole(float hz) const { return -std::expm1(-2.f*pi*hz/fs); }
    float ms(float t) const { return -std::expm1(-1000.f/(fs*t)); }

    // 27-tap symmetric halfband, Blackman window. Zero taps omitted.
    // At 2x the center tap is the odd phase, with a six-frame offset.
    Frame poly(const Frame* z,int p) const {
        Frame y{};
        for(int i=0;i<7;++i)
            y=y+(z[(p+16-i)&15]+z[(p+3+i)&15])*tap[i];
        return y;
    }
    static Frame tilt(Frame x,Memory& s,float coefficient,float t,float strength) {
        Frame lo=lp(x,s.tilt,coefficient);
        const float a=(2.f*t-1.f)*strength;
        return lo*(1.f-.64f*a)+(x-lo)*(1.f+a);
    }
    Frame sweeten(Frame x,Memory& s,float a,float t,float sens,float env) const {
        if(s.sweet<0) s.sweet=a;
        a=follow(a,s.sweet,sweetK,sweetK);
        Frame y=tilt(x,s,tiltK,t,.48f);
        Frame band=y;
        for(int i=0;i<4;++i) band=lp(band,s.reson[i],brightK);
        for(int i=4;i<8;++i) band=band-lp(band,s.reson[i],interK);
        int p=s.cursor;
        Frame delayed=s.dry[(p+14)&15];
        s.dry[p]=y;
        s.cursor=(p+1)&15;
        Frame sum=delayed+band*(a*(.15f+.60f*t));
        float drive=std::exp2(2.1f*(sens-.5f));
        float squish=1.f/std::sqrt(1.f+env*drive*(1.1f+6.5f*a));
        float pre=(.94f+1.65f*a)*std::sqrt(drive);
        Frame wet=sat(sum*(pre*squish))*((1.f+.72f*a)/pre);
        Frame rounded=lp(wet,s.tone,pole(16500.f-a*unit(env)*4800.f));
        return fade(delayed,rounded,unit(a*16.f));
    }

    static float swellMs(float x) {
        // Approximate scan anchors, indexed by CC number, without quantizing automation.
        constexpr float code[]={0,2,8,16,32,48,64,80,96,112,127};
        constexpr float time[]={199,253,374,487,564,635,704,1054,1373,1751,2549};
        const float n=x*127.f;
        int i=0;
        while(i<9 && n>code[i+1]) ++i;
        return lerp(time[i],time[i+1],(n-code[i])/(code[i+1]-code[i]));
    }
    Frame swell(Frame x,Memory& s,float raw,float t,float sens,float env) const {
        const float scale=sens<.45f?1.f-sens/.9f:sens>.65f?.5f-(sens-.65f)*(.25f/.35f):.5f;
        const float threshold=scale*clamp(.026f+.14f*s.slow,.026f,.087f);
        follow(env,s.slow,slowK,slowK);
        if(!s.open && s.peak>threshold) {
            s.open=true;
            s.silence=0;
        }
        if(s.open) {
            if(s.peak>threshold*.48f) s.silence=0;
            else if(++s.silence>int(fs*(.010f+.055f*raw))) {
                s.open=false;
                s.silence=0;
            }
        }
        // A held note reaches 99% at the specified attack time.
        const float time=swellMs(raw);
        const float rate=ms((s.open?time:36.f+.17f*time)/4.60517f);
        const float gain=follow(s.open?1.f:0.f,s.rise,rate,rate);
        const float mix=unit(raw*7.1f);
        Frame y=tilt(x,s,tiltK,t,.66f);
        float depth=gain*(.55f+.45f*gain);
        // One factor before and one after a gentle, gain-compensated curve.
        Frame wet=sat(y*(.78f*gain))*(1.28205f*(.55f+.45f*gain));
        return fade(y,fade(y*depth,wet,.35f),mix);
    }

    static Frame pair(Frame x,Memory& s,float k,float g1,float g2,float bias,
                      float feedback,float edge) {
        Frame a=sat(x*g1-s.regen*feedback,bias);
        Frame residual=a-lp(a,s.inter,k);
        Frame y=sat(fade(a,residual,edge)*g2,-.55f*bias);
        s.regen=tidy(y);
        return y;
    }

    // R484 HOWL. The control to resonance uses Tilt's target only when
    // Amount's resonance key changes. The four poles keep following Tilt.
    struct Howl {
        struct Stage {
            Frame mag[2]{},hp[2]{},previous{};
        } pass[2];
        Frame low[2]{},lpEnd[2]{},hpEnd[2]{};
        float a=-1,t=-1,sens=-1,coef=0,target=0,feedback=0,split=0;
        float depth=0,gainA=0,gainB=0,fb=0,makeup=0,threshold=0;
        float preHP=0,preHPTarget=0,lo=0,hi=0,hiTarget=0,glide=0;
        // Detector and the modulation window run on a 48 kHz reference clock.
        double detectorSum=0,detectorTime=0,driveClock=0;
        float detector=0,mod=0,sm1=0,sm2=0,env=0,follower=.001309f;
        float winStart=0,winDelta=0,offset=0,bias=0,feedbackGoal=0;
        float drive[2]{},requested[2]{};
        int fill=0,winPos=400;
        int key=-1;
    } howl;
    float howlRamp[400]{};
    void makeHowlWindow(){
        // Analytic rising half of an 800-point Kaiser window, beta 15.
        auto bessel=[](double x){
            double sum=1.,term=1.;
            for(int j=1;j<=31;++j){term*=x/(4.*j*j);sum+=term;}
            return sum;
        };
        const double norm=bessel(225.);
        for(int i=0;i<400;++i)
            howlRamp[i]=float(bessel((900./(799.*799.))*i*(799.-i))/norm);
    }
    // A continuous fit of the primary-control scan in CC units. Both
    // physical axes pass through it before their different endpoint trims.
    // SENS is a secondary record and must bypass this curve.
    static float howlScan(float input) {
        struct Bend { float at,offset; };
        constexpr Bend bends[]={
            {0,0},{1,2.425f},{2,4.59f},{5,6.524f},{6,6.955f},
            {12,6.312f},{13,6.227f},{19,6.349f},{42,2.54f},{48,2.54f},{57,.043f},
            {64,-.396f},{71,-1.255f},{80,-3.58f},{87,-4.303f},{95,-6.288f},
            {100,-5.162f},{107,-5.133f},{114,-6.3f},{122,-8.388f},
            {123,-7.9f},{124,-2.357f},{127,0}
        };
        const float x=unit(input)*127.f;
        int lo=0,hi=int(sizeof(bends)/sizeof(bends[0]))-1;
        while(hi-lo>1){
            int mid=(lo+hi)/2;
            if(bends[mid].at>x)hi=mid;else lo=mid;
        }
        const auto a=bends[lo],b=bends[hi];
        const float correction=lerp(a.offset,b.offset,(x-a.at)/(b.at-a.at));
        return unit((x+correction)/127.f);
    }
    static float howlBias(float sens) {
        const float u=unit(1.05f*sens-.025f);
        if(u<.4f)return -.125f+.0390625f*unit(u*8.f);
        if(u>.6f)return  .125f-.0390625f*unit((u-.6f)*8.f);
        return 0.f;
    }
    static float howlGain(float d,float bias){
        // Gear 2. The low branch is independent of sensitivity.
        const float exponent=d<.125f?8.f*d:
             1.f+unit((d-.125f)*1.15f)*(4.f+16.f*bias);
        // 08095666: an integer shift followed by a linear fractional
        // multiplier. Adjacent ranges meet continuously at each octave.
        const int shift=int(exponent);
        return float(1<<shift)*(1.f+(exponent-shift));
    }
    void updateHowlMeter(Frame in){
        auto& h=howl;
        // No look-ahead. Meter a full 16-pair block before publishing it.
        // Each host sample occupies an exact fraction of the reference block.
        // 7 is the 1.1 input alignment, not a measured converter gain.
        const double x=unit(std::max(std::abs(in.l),std::abs(in.r))*7.f);
        double width=48000./fs;
        while(width>0.){
            const double taken=std::min(1.-h.detectorTime,width);
            h.detectorTime+=taken;h.detectorSum+=x*x*taken;
            width-=taken;
            if(h.detectorTime<1.-1.e-12)break;
            h.detectorTime=0.;
            if(++h.fill==16){
                const float rms=unit(float(std::sqrt(h.detectorSum/16.)*1.42));
                h.fill=0;h.detectorSum=0;
                h.sm1=clean(h.sm1+.11f*(rms-h.sm1));
                h.sm2=clean(h.sm2+.11f*(h.sm1-h.sm2));
                const float norm=h.sm2<352.f/2147483648.f?0.f:unit(h.sm2/h.threshold);
                auto step=[](float& z,float t,float attack,float release){
                    const bool rise=z<t;
                    z=t+(z-t)*(rise?attack:release);
                    if(!rise && z<107.f/2147483648.f)z=0.f;
                };
                step(h.env,norm,.735f,.95f);
                step(h.detector,h.env,1841888000.f/2147483648.f,2066632192.f/2147483648.f);
                h.follower=howlRate(.001309f+.13221f*h.detector);
                h.fb+=.006f*(h.feedbackGoal-h.fb);
                if(std::abs(h.feedbackGoal-h.fb)<.006f)h.fb=h.feedbackGoal;
            }
            if(h.winPos==400){
                h.winPos=h.mod==h.detector?384:0;
                h.winStart=h.mod;h.winDelta=h.detector-h.mod;
                if(std::abs(h.winDelta)<447392.f/2147483648.f){
                    h.winStart=h.detector;h.winDelta=0;
                }
            }
            h.mod=h.winStart+h.winDelta*howlRamp[h.winPos++];
        }
    }
    void updateHowlDrive(){
        auto& h=howl;
        h.driveClock+=48000./fs;
        while(h.driveClock>=9.){
            h.driveClock-=9.;
            if(h.drive[0]==h.requested[0] && h.drive[1]==h.requested[1] && h.bias==h.offset)continue;
            for(int i=0;i<2;i++){
                float& d=h.drive[i];
                d+=.002f*(h.requested[i]-d);
                if(std::abs(h.requested[i]-d)<.002f)d=h.requested[i];
            }
            // Host-only small ramp when a SENS plateau boundary is crossed.
            h.bias+=clamp(h.offset-h.bias,-.004f,.004f);
            h.gainA=howlGain(h.drive[0],h.bias);
            h.gainB=howlGain(h.drive[1],h.bias);
        }
    }
    static Frame cascade(Frame x,Frame (&state2)[2],float k) {
        return lp(lp(x,state2[0],k),state2[1],k);
    }
    float howlRate(float c) const {
        // Preserve the decay of a single 48 kHz state at other rates.
        if(c<=0.f || c>=1.f || fs==48000.f)return c;
        return -std::expm1(std::log1p(-c)*(48000.f/fs));
    }
    void howlControls(float a,float t,float sens) {
        Howl& h=howl;
        if(h.a==a && h.t==t && h.sens==sens)return;
        const bool first=h.a<0;
        // 11A07868..78E0: the coefficient lookup discards five bits.
        // Quantize the two control coordinates on the 6 x 256 grid.
        const auto index=[](float value){
            return value<.005f?0:value>.995f?1536:1+int(1536.f*value);
        };
        const int code=index(a);
        const float position=float(code)/1536.f;
        const float angle=float(index(t))/1536.f;
        constexpr float bins[]={11,25,37,43,50,57,62};
        constexpr float reson[]={0,.13f,.22f,.54f,.54f,.54f,.54f};
        constexpr float polarity[]={.7f,.44f,-.43f,-.43f,-.43f,.23f,.44f};
        const int i=std::min(5,index(t)>>8);
        auto pole48=[](float n){return 2.f*std::sin((32.f*pi/48000.f)*n);};
        float c=lerp(pole48(bins[i]),pole48(bins[i+1]),angle*6.f-i);
        h.target=howlRate(c);
        if(first)h.coef=h.target;
        const float u=table(reson,position);
        // Plateau: floor(W*(1-1/Q-f))+floor(W*f) = W-ceil(W/Q+frac(W*f)).
        // Use the residual byte as a key. Last row reads W unconditionally.
        int key=code;
        if(code>=768 && code!=1536) {
            const int r=(82*(code&255))&255;
            key=768+int(r<=117);
        }
        if(h.key!=key){
            h.key=key;
            h.feedback=.5f*(u+u/(1.f-c));
        }
        if(first || h.a!=a){
            constexpr float driveA[]={0,.19f,.29f,.38f,.59f,.80f,.93f};
            constexpr float driveB[]={0,.16f,.29f,.29f,.29f,.29f,.29f};
            constexpr float loop[]={0,.07f,.13f,.13f,.09f,.09f,.05f};
            constexpr float level[]={.7182f,.4021f,.3708f,.3708f,.3708f,.3708f,.3708f};
            constexpr float shape[]={1.f,1.f,.67748f,.67748f,.61803f,.61803f,.61803f};
            constexpr float det[]={1,1,.8f,.8f,.64f,.60f,.55f};
            h.feedbackGoal=table(loop,position);
            if(first)h.fb=h.feedbackGoal;
            h.makeup=table(level,position)*.93f;
            h.lo=howlRate(table(shape,position));
            h.threshold=table(det,position);
            // Column 6 reaches 134 Hz at the first knot. Both passes
            // share the same 32 Hz bin. Retain a tiny DC bleed at bin 0.
            const int preBin=int((134.f/32.f)*unit(6.f*position));
            h.preHPTarget=howlRate(std::max(.001f,pole48(float(preBin))));
            if(first)h.preHP=h.preHPTarget;
            const float hz=std::min(249.f,20.f+230.f*unit(3.f*a));
            // A tiny minimum keeps old DC from freezing during the low-end fade.
            h.hiTarget=howlRate(2.f*std::sin((32.f*pi/48000.f)*std::max(1,int(hz/32.f))));
            if(first)h.hi=h.hiTarget;
            h.requested[0]=table(driveA,position);
            h.requested[1]=table(driveB,position);
        }
        h.offset=howlBias(sens);
        if(first){
            h.bias=h.offset;
            h.gainA=howlGain(h.drive[0]=h.requested[0],h.bias);
            h.gainB=howlGain(h.drive[1]=h.requested[1],h.bias);
        }
        h.depth=unit(3.f*position)*table(polarity,angle);
        h.a=a;h.t=t;h.sens=sens;
    }
    static Frame howlStage(Frame x,Howl::Stage& s,float gain,float depth,
                           float follower,float hp,float fb) {
        // Magnitude is kept per side so that an unconnected lane is silent.
        Frame m=cascade({std::fabs(x.l),std::fabs(x.r)},s.mag,follower);
        Frame biased=x-m*depth;
        Frame residue=biased-cascade(biased,s.hp,hp);
        s.previous=tidy(sat(residue*gain+s.previous*fb));
        return s.previous;
    }
    Frame howlFront(Frame x,Memory& s) {
        auto& z=s.reson;
        const float c=follow(howl.target,howl.coef,howl.glide,howl.glide);
        // 11A08272..8364: feedback sees the previous pair. The remaining
        // three poles each see the fresh result of the preceding pole.
        const Frame feedback=limit((z[0]-z[1])*2.f,1.f)*howl.feedback;
        z[0]=limit(z[0]+limit(limit(x-z[0],1.f)+feedback,1.f)*c,1.f);
        for(int i=1;i<4;++i)z[i]=limit(z[i]+limit(z[i-1]-z[i],1.f)*c,1.f);
        return limit((z[3]-z[2])*8.f,1.f);
    }
    Frame howlTick(Frame x,Memory& s,float a,float t,float sens) {
        howlControls(a,t,sens);
        Howl& h=howl;
        const int p=s.cursor;
        Frame delayed=s.dry[(p+3)&15],bass=s.bass[(p+3)&15];
        const Frame bottom=cascade(x,h.low,h.split);
        s.dry[p]=x;s.bass[p]=bottom;
        history.up[p]=howlFront(x-bottom,s);
        if(h.preHP!=h.preHPTarget){
            follow(h.preHPTarget,h.preHP,h.glide,h.glide);
            if(std::fabs(h.preHPTarget-h.preHP)<1.e-6f)h.preHP=h.preHPTarget;
        }
        const float mod=h.mod;
        const float depth=2.f*mod*mod*h.depth;
        const float fb=h.fb*(.25f+.5f*mod);
        auto two=[&](Frame input){
            updateHowlDrive();
            Frame y=howlStage(input,h.pass[0],h.gainA,depth,h.follower,h.preHP,fb);
            return howlStage(y,h.pass[1],h.gainB,depth,h.follower,h.preHP,fb);
        };
        history.even[p]=two(poly(history.up,p));
        history.odd[p]=two(history.up[(p+10)&15]);
        updateHowlMeter(x);
        Frame wet=(poly(history.even,p)+history.odd[(p+9)&15])*.5f;
        wet=cascade(wet,h.lpEnd,h.lo);
        const float high=follow(h.hiTarget,h.hi,h.glide,h.glide);
        wet=wet-cascade(wet,h.hpEnd,high);
        s.cursor=(p+1)&15;
        return fade(delayed,wet*h.makeup+bass*.87f,unit(a*8.f));
    }

    Frame grit(int fx,Frame x,Memory& s,float a,float t,float sens,float env) {
        const bool drive=fx==0;
        const float color=2.f*t-1.f;
        const float hot=std::exp2((sens-.5f)*2.6f);
        const float e=unit(env*hot*3.f);
        const float attack=unit((s.peak-env)*hot*5.f);
        Frame low=lp(x,s.split,splitK);
        Frame y=tilt(x-low,s,tiltK,t,drive?.56f:.78f);
        int p=s.cursor;
        Frame delayed=s.dry[(p+3)&15],bass=s.bass[(p+3)&15];
        s.dry[p]=x;
        s.bass[p]=low;
        float g1,g2,bias,fb,gain,cut,edge,blend;
        if(drive) {
            constexpr float first[]={0,.17f,.213f,.247f,.441f};
            constexpr float second[]={0,.179f,.229f,.276f,.354f};
            y=lp(y,s.front,pole(6300.f+8800.f*t));
            g1=(1.f+17.f*table(first,a))*hot/std::sqrt(1.f+1.7f*e);
            g2=1.f+4.4f*table(second,a);
            bias=a*(.105f+.058f*color-.05f*e);
            fb=.028f*a;
            gain=(.96f-.43f*std::sqrt(a))/std::sqrt(hot);
            cut=lerp(3800.f,11300.f,t)-1100.f*a;
            edge=.57f;
            blend=unit(32.f*a);
        } else {
            float threshold=lerp(.003f,.013f,t)/(hot*(1.f+1.4f*a));
            const float opening=unit((s.peak-threshold*.38f)/(1.15f*threshold));
            const float gate=follow(opening,s.gate,gateUp,gateDown);
            float grit=unit((t-.53f)*2.13f);
            const float driveShape=unit(1.5f*a-.22f);
            y=lp(y,s.front,pole(2550.f+10000.f*unit(2.f*t)));
            g1=hot*(1.2f+34.f*a*a+8.f*a)*(1.f+.8f*attack*grit);
            g2=1.f+driveShape*(2.3f+3.8f*t);
            bias=driveShape*(.18f*color+grit*(.36f-.64f*e));
            fb=.10f*driveShape;
            gain=(.56f-.20f*a)*gate;
            cut=lerp(2500.f,9200.f,t);
            edge=.51f+.45f*t;
            blend=unit(a*8.f);
        }
        // Shared FIR sample memory, private ring position and bass per effect.
        history.up[p]=y;
        history.even[p]=pair(poly(history.up,p),s,interK,g1,g2,bias,fb,edge);
        history.odd[p]=pair(history.up[(p+10)&15],s,interK,g1,g2,bias,fb,edge);
        Frame wet=(poly(history.even,p)+history.odd[(p+9)&15])*.5f;
        wet=lp(wet,s.tone,pole(cut));
        wet=wet-lp(wet,s.dc,blockDC);
        s.cursor=(p+1)&15;
        return fade(delayed,wet*gain+bass*(drive?1.f:.87f),blend);
    }
public:
    Character() { prepare(48000.f); }
    void prepare(float sampleRate) {
        fs=std::isfinite(sampleRate)&&sampleRate>=8000.f&&sampleRate<=384000.f?sampleRate:48000.f;
        makeHowlWindow();
        tiltK=pole(780.f);
        splitK=pole(64.f);
        blockDC=pole(24.f);
        interK=pole(140.f);
        brightK=pole(6700.f);
        atk=ms(4.5f); rel=ms(55.f);
        pkAtk=ms(.45f); pkRel=ms(13.f);
        slowK=ms(800.f);gateUp=ms(.65f);gateDown=ms(18.f);
        sweetK=ms(8.f/.69314718f);
        float norm=0;
        for(int i=0;i<7;++i) {
            const float d=float(2*i-13);
            float w=.42f+.5f*std::cos(pi*d/13.f)+.08f*std::cos(2.f*pi*d/13.f);
            tap[i]=std::sin(.5f*pi*d)*w/(pi*d);
            norm+=2.f*tap[i];
        }
        for(float& h:tap) h/=norm;
        reset();
    }
    void reset() {
        for(Memory& s:state) s=Memory{};
        history=Halfband{};
        howl=Howl{};
        howl.glide=ms(3.f); howl.split=howlRate(2.f*std::sin(64.f*pi/48000.f));
        howl.follower=howlRate(.001309f);
    }
    Frame tick(int effect,Frame input,const Knobs& k) {
        Frame x=limit(input,8.f);
        if(effect<0 || effect>4) return x;
        Memory& s=state[effect];
        const float raw=unit(k.amount),sens=unit(k.alt);
        if(effect==3){
            const float amount=unit(1.05f*howlScan(raw)-.025f);
            const float tilt=unit(1.025f*howlScan(k.primary)-.0125f);
            return limit(howlTick(x,s,amount,tilt,sens),2.f);
        }
        const float t=unit(1.025f*unit(k.primary)-.0125f),a=unit(1.05f*raw-.025f);
        const float power=.5f*float(double(x.l)*x.l+double(x.r)*x.r);
        const float env=std::sqrt(follow(power,s.power,atk,rel));
        follow(std::max(std::fabs(x.l),std::fabs(x.r)),s.peak,pkAtk,pkRel);
        Frame out;
        if(effect==1) out=sweeten(x,s,a,t,sens,env);
        else if(effect==4) out=swell(x,s,raw,t,sens,env);
        else out=grit(effect,x,s,a,t,sens,env);
        return limit(out,2.f);
    }
};
} // namespace chroma
