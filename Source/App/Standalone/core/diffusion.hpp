#pragma once
#include "common.hpp"
#include "time_color.hpp"

namespace chroma {

// Float approximation, one stereo sample pair at a time. Prepare off the audio thread.
class Diffusion {
    static float clean(float x) { return std::abs(x)<1.e-25f?0.f:x; }
    static Frame clean(Frame x) { return {clean(x.l),clean(x.r)}; }
    struct Pole {
        Frame z{};
        Frame lp(Frame x, float a) {
            z = clean(z + (x - z) * a);
            return z;
        }
        Frame hp(Frame x, float a) { return x - lp(x, a); }
    };
    struct PairDelay {
        Delay l, r;
        void prepare(int n) { l.prepare(n); r.prepare(n); }
        void reset() { l.reset(); r.reset(); }
        void push(Frame x) { l.push(x.l); r.push(x.r); }
        Frame read(float a, float b) const { return {l.read(a), r.read(b)}; }
    };
    struct Loop {
        PairDelay ring;
        Frame distance{}, tone{}, lower{}, fractional{}, memory{};
        static float phaseWeight(float frames) {
            const float fraction=frames-std::floor(frames);
            return (1.f-fraction)/(1.f+fraction);
        }
        void prepare(int n, float scale) {
            const float left=n*scale,right=(n+23)*scale;
            distance={std::round(left),std::round(right)};
            lower={std::floor(left),std::floor(right)};
            fractional={phaseWeight(left),phaseWeight(right)};
            ring.prepare(int(distance.r)+2);
        }
        Frame read() const { return ring.read(distance.l, distance.r); }
        // Preserve the original nearest-sample arrival. Only the recirculating
        // signal gets a fractional delay, with unity magnitude at all frequencies.
        static float align(float x,float weight,float& z) {
            if(weight==1.f)return x;
            const float y=z+weight*x;
            z=clean(x-weight*y);
            return y;
        }
        Frame feedbackRead(Frame first) {
            if(fractional.l==1.f && fractional.r==1.f)return first;
            const float l=lower.l==distance.l?first.l:ring.l.read(lower.l);
            const float r=lower.r==distance.r?first.r:ring.r.read(lower.r);
            return {align(l,fractional.l,memory.l),align(r,fractional.r,memory.r)};
        }
        void reset() { ring.reset(); tone={}; memory={}; }
    };
    struct Echo {
        Pole lp1, lp2, hp, dc;
        float phase=0.f, flutter=0.f;
    };
    struct Segment {
        int origin=0, length=0, count=0, repeat=0;
        double pos=0.0;
        bool fast=false,half=false;
        timecolor::SliceTone tone;
        Pole lp[2], hp[2];
    };
    struct Head {
        int origin=0, age=0, length=0;
        double pos=0.0;
        float speed=1.f;
        Pole first, second;
    };

    float sr=48000.f, scale=1.f;
    int current=-1;
    std::vector<Frame> history;
    int write=0, recorded=0, valid=0;
    PairDelay shortEcho[2], roomMod, backwardsMod;
    Echo echoes[2];
    Frame oldTime{}, newTime{};
    float cross=1.f;
    Loop room[15];
    // SPACE: keep the time-dependent input and return filters independent.
    static float roomBound(float x){return clamp(x,-1.f,1.f);}
    static Frame roomBound(Frame x){return {roomBound(x.l),roomBound(x.r)};}
    struct RoomBand {
        Frame z[4]{};
        static Frame lag(Frame& state, Frame x, float a) {
            state=clean(roomBound(state+roomBound(x-state)*a));
            return state;
        }
        Frame tick(Frame x,float hi,float lo) {
            const Frame low=lag(z[1],lag(z[0],x,hi),hi);
            return lag(z[3],lag(z[2],roomBound(x-low),lo),lo);
        }
    } roomIn,roomOut;
    struct RoomModel {
        // Coordinates in the nonuniform TIME cells. Small curve fits replace
        // the original fixed-point control vectors, not the control clock.
        enum {feedback,input,damping,early,late,inHP,inLP,outHP,outLP,count};
        using Coeff=std::array<float,count>;
        Coeff goal{},now{};
        int cell=-1, controlIn=0, serviceIn=512;
        float inertia=1.f, minDepth=0.f;
        // Independent reference clock for the two drift envelopes and the
        // parent wet gain. The host ring remains at the physical sample rate.
        double hostCountdown=0., rate=0., depth=0.;
        int64_t phase=0;
        int step=2147484;
        bool rising=true, warm=false;
        float driftRate=0,driftDepth=0,lag48=0,lagBefore=0;
        timecolor::Envelope depthEnv,blendEnv,wetEnv;
        // Closed form for the exponential pole family and its backward fraction.
        static float poleFor(float a,float ratio) {
            const float idx=std::min(65279.f,std::floor(a*65280.f))/256.f;
            const int n=int(idx);
            const float k=std::exp2(float(n)*(8.f/255.f)-8.f)*
                          (1.f-(idx-n)*.021510f);
            // Match the curvature of the power response vs. physical Hz.
            // For a one-pole smoother this fixes (1-k)/k^2 divided by Fs^2.
            if(ratio==1.f)return k;
            return 2.f/(1.f+std::sqrt(1.f+4.f*(1.f-k)*ratio*ratio/(k*k)));
        }
        void time(float t,float ratio) {
            const int n=t<.005f?0:std::min(95,1+int(100*t));
            if(n!=cell) {
                const float a=unit(.14230f*n), b=unit(.04f*(n-8));
                const float c=unit(.05f*(n-33)), d=unit(.03f*(n-53)), e=unit(.1f*(n-85));
                const float m=n>=85?1.f:d;
                const float snap=n>=8?1.f:a;
                goal[feedback]=.64f+.13f*snap+.07f*b+.09f*c+.03f*m+.02f*e;
                goal[input]=1.f-.1f*m;
                goal[damping]=.24f+.10f*snap+.06f*c-.12f*m+.1f*e;
                // T2 weights the PREVIOUS state in each comb. Preserve its
                // decay per second, without changing the loop's DC gain.
                if(ratio!=1.f)goal[damping]=std::pow(goal[damping],1.f/ratio);
                goal[early]=n>=33?0.f:.083f*(6.f-5.f*snap-b);
                goal[late]=.83f*(.25f+.75f*snap-.1f*c)-.042f*m-.055f*e;
                goal[inHP]=poleFor(.17f+.05f*snap-.08f*c+.04f*m+.02f*e,ratio);
                goal[inLP]=poleFor(.98f-.10f*c-.03f*m,ratio);
                goal[outHP]=poleFor(.4f+.04f*snap+.06f*b-.11f*c+.11f*m+.02f*e,ratio);
                goal[outLP]=poleFor(1.f-.05f*e,ratio);
                minDepth=.06f*m;
                if(cell<0) {now=goal; inertia=1.f-std::exp(-1.f/(192.f*ratio));}
                cell=n;
            }
            for(int i=0;i<count;++i) {
                const float diff=goal[i]-now[i];
                now[i]=std::abs(diff)<1.e-5f?goal[i]:now[i]+inertia*diff;
            }
        }
        void accept(float drift) {
            const float p=drift<.005f?0.f:drift>.995f?4.f:
                          (1.f+std::floor(1024.f*drift))/256.f;
            const float lo=unit(p),hi=unit(p-1.f);
            const float d=.64f*lo-.57f*hi;
            const float r=.05f+.46f*hi+.17f*unit(p-2.f)+.32f*unit(p-3.f);
            // With nominal 16-pair callbacks the strict service clock accepts
            // every other 960-pair opportunity, limiting each move to 0.2.
            driftDepth+=clamp(d-driftDepth,-.2f,.2f);
            driftRate+=clamp(r-driftRate,-.2f,.2f);
        }
        void step48(float drift,float gain,const std::array<float,400>& window48) {
            if(!warm){
                wetEnv.current=gain;
                warm=true;
            }
            if(controlIn==0){accept(drift);controlIn=1920;}
            --controlIn;
            if(serviceIn==0){
                rate+=.1*(driftRate-rate);
                depth+=.1*(std::max(minDepth,driftDepth)-depth);
                step=22370*(1+std::min(28,int(29.*rate)));
                depthEnv.target=float(depth);
                // The mix latch sees the old depth, not its new target.
                blendEnv.target=depthEnv.current>1.e-8f?1.f:0.f;
                serviceIn=528;
            }
            --serviceIn;
            phase+=rising?step:-step;
            if(phase>=2147483647){phase=2147483647;rising=false;}
            else if(phase<0){phase=0;rising=true;}
            depthEnv.tick(window48);
            blendEnv.tick(window48);
            wetEnv.target=gain;
            wetEnv.tick(window48);
            lagBefore=lag48;
            lag48=float(std::floor(double(phase)*depthEnv.current/32768.))/256.f;
        }
        Frame modulate(Frame x,PairDelay& ring,float drift,float ratio,float gain,
                       const std::array<float,400>& window48) {
            while(hostCountdown<=0.){
                step48(drift,gain,window48);
                hostCountdown+=ratio;
            }
            // Above 48 kHz interpolate rather than staircase the read head.
            const float lag=ratio>1.f?lerp(lagBefore,lag48,unit(float((ratio-hostCountdown+1.)/ratio)))*ratio:
                            lag48*ratio;
            hostCountdown-=1.;
            ring.push(x);
            const Frame mod=ring.read(1.f+lag,1.f+lag);
            return x+(mod-x)*blendEnv.current;
        }
    } roomModel;
    timecolor::Draws rng;
    timecolor::Reel reel;
    timecolor::Splice splice;
    timecolor::SliceDetector detector;
    timecolor::SliceBus sliceBus;
    Segment pieces[2];
    Pole collageIn[4], collageDC[2], finalLP[4];
    timecolor::drift::SliceMotion sliceMotion;
    int repeatPrev=-1,previousLength=0;
    float collagePost=1.f;
    bool adjusting=false;
    Frame returned{};
    Head heads[4];
    int nextHead=0, untilLaunch=-1;
    float backwardsPhase=0.f, backwardsDepth=0.f;
    static float unit(float x) { return clamp(x,0.f,1.f); }
    static float window(float x) {
        x=unit(x);
        return x*x*(3.f-2.f*x);
    }
    static float spaceMix(float amount){
        return amount<=.33f?.22f*amount:
               amount<=.7f?lerp(.11f,.28f,(amount-.33f)/.37f):
                           lerp(.28f,1.f,(amount-.7f)/.3f);
    }
    static float axis(float x) { return unit(1.05f*x-.025f); }
    template<int N> static float curve(float x, const float (&table)[N]) {
        const float p=unit(x)*(N-1);
        const int i=std::min(int(p),N-2);
        return lerp(table[i],table[i+1],p-i);
    }
    float pole(float hz) const {
        const float w=2.f*pi*hz/sr;
        return w/(1.f+w);
    }
    static Frame soft(Frame x, float drive=1.f) {
        return {std::tanh(drive*x.l)/drive, std::tanh(drive*x.r)/drive};
    }
    static void cycle(float& phase, float step) {
        phase+=step;
        if(phase>=1.f) phase-=1.f;
    }
    int wrap(int i) const {
        const int n=int(history.size());
        if(i<0) i+=n;
        if(i>=n) i-=n;
        return i;
    }
    Frame at(int i) const {
        const int j=wrap(i);
        return j<valid?history[j]:Frame{};
    }
    void put(Frame x){
        history[write]=x;
        // COLLAGE and REVERSE write before reading. Their current sample
        // is valid even before advance() updates the recorded duration.
        if(valid<int(history.size()))++valid;
    }
    void advance() {
        if(recorded<int(history.size())) ++recorded;
        if(++write==int(history.size())) write=0;
    }
    Frame tap(Frame delay) const {
        const int l=int(delay.l), r=int(delay.r);
        return {lerp(at(write-l).l,at(write-l-1).l,delay.l-l),
                lerp(at(write-r).r,at(write-r-1).r,delay.r-r)};
    }
    static bool stereo(int style) { return style==0 || style==1 || style==6; }
    static float period(float bpm) {
        return bpm>0.f ? 60.f/clamp(bpm,20.f,400.f) : .5f;
    }
    static float timeSeconds(float x,float beat) {
        const int bin=int(9.f*x+.5f);
        constexpr float factors[]={0.f,.25f,.25f,.25f,.25f,1.f/3.f,.5f,2.f/3.f,.75f,1.f};
        constexpr float caps[]={.03f,.05f,.075f,.1f};
        float t=beat*factors[bin];
        if(bin<4) t=std::min(caps[bin],t);
        return std::max(.03f,t);
    }

    // The two delay algorithms share their current and destination read distances.
    Frame echo(bool tape, Frame x, float time, float amount, float drift, float beat, bool wide,bool entering) {
        Echo& e=echoes[tape?1:0];
        const float dt=std::round(sr*timeSeconds(time,beat));
        Frame dest{dt,dt+(wide?std::round(176.f*scale):0.f)};
        const float ms=std::round(48000.f*timeSeconds(time,beat))/48.f;
        if(tape && entering){
            reel.transport.init(ms,beat);
            oldTime=newTime=dest;cross=1.f;
        }
        if(newTime.l==0.f) oldTime=newTime=dest;
        if(!tape && (dest.l!=newTime.l || dest.r!=newTime.r)) {
            if(cross>=1.f) { oldTime=newTime; cross=0.f; }
            newTime=dest;
        }
        static constexpr float cascadeFB[]={0,0,.12f,.2f,.3f,.36f,.36f};
        static constexpr float reelsFB[]={0,0,.06f,.16f,.37f,.44f,.46f};
        static constexpr float depthA[]={.0025f,.75f,.75f,.5f,.5f,.5f,.5f};
        static constexpr float wetA[]={0,.0828f,.184f,.184f,.184f,.138f,.138f};
        static constexpr float wetB[]={0,.202f,.311f,.311f,.311f,.311f,.311f};
        Frame offset;
        if(tape){
            amount=timecolor::grid(amount,1536);
            const float amt=unit((amount-.5f)*6);
            const float hi=unit((amount-2.f/3)*6);
            const float top=unit(amount*6-5);
            const float drive=.02f+.082f*amt+.038f*hi+.5f*top;
            const float loPass=.258976f-.037426f*amt-.029164f*hi-.062625f*top;
            const float hiPass=.104672f+.012547f*amt+.012542f*hi;
            reel.time+=48000./sr;
            while(reel.time>=1.){
                reel.step48(drive,drift,curve(amount,reelsFB),curve(amount,wetB),
                            hiPass,loPass,rng,splice.samples,ms,beat);
                reel.time-=1.;
            }
            const auto& tt=reel.transport;
            const float right=wide?std::round(176.f*scale):0.f;
            const float l=(tt.dual?tt.goal:tt.delay)*(scale/256.f);
            newTime={l,l+right};
            cross=tt.weight;
            if(tt.dual)oldTime={tt.delay*(scale/256.f),tt.delay*(scale/256.f)+right};
            offset=reel.offset*scale;
        }else{
            const float depth=scale*128.f*curve(drift,depthA);
            cycle(e.phase,(.25f+2.2f*drift)/sr);
            cycle(e.flutter,(7.1f+3.7f*drift)/sr);
            offset={depth*(.5f+.44f*std::sin(2.f*pi*e.phase)),
                    depth*(.5f+.44f*std::sin(2.f*pi*e.phase+1.2f))};
        }
        auto read=[&](Frame lag){
            lag=lag+offset;
            if(tape && reel.transport.dual)return Frame{at(write-int(lag.l)).l,at(write-int(lag.r)).r};
            return tap(lag);
        };
        Frame wet=read(newTime);
        if(tape && reel.transport.retarget){
            const float old=reel.transport.previousGoal*(scale/256.f);
            const float progress=1.f-reel.transport.retarget/400.f;
            const float b=window(progress);
            wet=read({old,old+(wide?std::round(176.f*scale):0.f)})*(1.f-b)+wet*b;
        }
        if(cross<1.f) {
            wet=read(oldTime)*(1.f-cross)+wet*cross;
            if(!tape)cross=std::min(1.f,cross+2.f/sr);
        }
        float fb;
        if(tape) {
            const float h=timecolor::rate(reel.hp,scale),l=timecolor::rate(reel.lp,scale);
            auto section=[](Frame z){return Frame{clamp(z.l,-.5f,.5f),clamp(z.r,-.5f,.5f)}*1.25f;};
            Frame sub=e.dc.lp(e.hp.lp(wet,h),h);
            const Frame band=section(e.lp2.lp(e.lp1.lp(section(wet-sub),l),l));
            wet=Frame{clamp(band.l,-.5f,.5f)*reel.lossGain.l,clamp(band.r,-.5f,.5f)*reel.lossGain.r}*(1.f+reel.gain);
            fb=reel.loop.current;
        } else {
            wet=soft(wet,1.f+1.7f*window((amount-.65f)*4.f));
            const float a=pole(13000.f-3200.f*amount);
            wet=e.hp.hp(e.lp2.lp(e.lp1.lp(wet,a),a),pole(57.f+45.f*amount));
            // Model the extra .22 control before the estimated 2x loop gain.
            // Both the return and the write to the short delay are soft limited.
            fb=2.f*(curve(amount,cascadeFB)+.22f*window((amount-.84f)/.16f));
        }
        // The two feedback copies are coloured after the current wet pair
        // has been split off. The opposite side is fed into the short rings.
        const Frame rec=tape?Frame{reel.feedback(wet.r),reel.feedback(wet.l)}:wet;
        const float gu=tape?reel.u:.25f*std::sin(2.f*pi*e.phase+.65f);
        const float gv=tape?reel.v:.42f*std::sin(2.f*pi*e.flutter+1.23f);
        Frame signal=x+rec*fb;
        if(!tape)signal=soft(signal,.8f);
        else signal={clamp(signal.l,-1.f,1.f),clamp(signal.r,-1.f,1.f)};
        for(int i=0;i<2;++i) {
            const float n=std::max(1.f,std::round((i?11.f:8.f)*scale));
            const Frame old=shortEcho[i].read(n,n);
            const float left=i?gv:gu;
            Frame pushed=clean(signal+Frame{old.l*left,old.r*gu});
            if(tape)pushed={clamp(pushed.l,-1.f,1.f),clamp(pushed.r,-1.f,1.f)};
            shortEcho[i].push(pushed);
            signal=old-Frame{pushed.l*left,pushed.r*gu};
            if(tape)signal={clamp(signal.l,-1.f,1.f),clamp(signal.r,-1.f,1.f)};
        }
        put(signal);
        advance();
        if(tape){
            const float level=reel.output.current;
            return Frame{clamp(2.f*wet.l,-1.f,1.f),clamp(2.f*wet.r,-1.f,1.f)}*level;
        }
        return e.dc.hp(wet,pole(28.f))*(curve(amount,wetA)*4.f);
    }

    Frame space(Frame x, float t, float amount, float drift, bool wide) {
        using R=RoomModel;
        roomModel.time(t,scale);
        const auto& coeff=roomModel.now;
        x=roomModel.modulate(roomBound(x),roomMod,drift,scale,std::min(2.f*spaceMix(amount),1.f),splice.samples);
        x=roomIn.tick(x*coeff[R::input],coeff[R::inHP],coeff[R::inLP]);
        const float mid=roomBound(x.l+x.r);
        const Frame mono{mid,mid};
        Frame early=mono*.25f;
        for(int i=12;i<15;++i) {
            const Frame d=room[i].read();
            room[i].ring.push(clean(roomBound(mono+d*.5f)));
            early=roomBound(early+roomBound(d-mono)*.25f);
        }
        const float u=.015f*roomBound(early.l+early.r);
        const float a=coeff[R::damping], g=coeff[R::feedback];
        Frame late{};
        for(int i=0;i<8;++i) {
            const Frame d=room[i].read();
            const Frame delayed=room[i].feedbackRead(d);
            room[i].tone=clean(room[i].tone*a+delayed*(1.f-a));
            room[i].ring.push(roomBound(Frame{u,u}+room[i].tone*g));
            late=roomBound(late+d);
        }
        for(int i=8;i<12;++i) {
            const Frame d=room[i].read();
            room[i].ring.push(clean(roomBound(late+d*.5f)));
            late=roomBound(d-late);
        }
        if(!wide) late.r=late.l;
        Frame wet=roomBound(early*coeff[R::early]+late*coeff[R::late]);
        wet=roomOut.tick(wet,coeff[R::outHP],coeff[R::outLP]);
        return roomBound(wet*2.f)*roomModel.wetEnv.current;
    }

    int sliceLength(float t,float beat) const {
        const int bin=std::min(4,int(t*5));
        const float n=beat*float(1<<bin)*.25f;
        return int(sr*(n<.05f?2*n:n<=10?n:n<=20?n*.5f:n<=40?n*.25f:10.f));
    }
    // Read before advancing the write head. Reaching the end of a pass
    // reselects playback rate even when the source segment is retained.
    void locate(Segment& s,int j,int n,int repeats,bool warm){
        s.half=j && warm && rng.pick(2);
        s.length=n/(s.half?2:1);
        const int span=(j+1)*s.length;
        s.origin=wrap(write-span);
        s.repeat=recorded+1>=span?repeats*(s.half?2:1):0;
        s.pos=0.;s.count=0;
    }
    Frame pieceRead(const Segment& s)const{
        const int fixed=int(s.pos*s.length*(256./2147483648.))+1;
        const int q=fixed/256;
        const float f=float(fixed%256)/256.f;
        const int a=q>=s.length?0:q;
        const int b=a+1==s.length?0:a+1;
        Frame y=at(s.origin+a)*(1.f-f)+at(s.origin+b)*f;
        const int span=int(std::round(400.f*scale));
        auto index=[&](int k){return std::min(399,int(k*400./span));};
        if(s.count==0 && q<span)return y*splice.samples[index(q)];
        if(s.length>=span && q>s.length-span){
            const int b0=s.origin+q-s.length;
            const Frame old=at(b0)*(1.f-f)+at(b0+1)*f;
            const int m=index(q-s.length+span);
            const float tail=splice.samples[399-m];
            y=y*tail+old*splice.samples[m];
            if(s.count==s.repeat)y=y*tail;
        }
        return y;
    }
    Frame collage(Frame x,float time,float amount,float drift,float beat,bool entering) {
        const int n=sliceLength(time,beat);
        const int repeats=timecolor::repeats(amount);
        if(entering)sliceBus.next=0;
        sliceBus.tick(amount,sr,splice.samples);
        const float feedback=sliceBus.loop.current;
        const float blend=sliceBus.blend.current;
        const float level=sliceBus.mix.current;
        const bool changed=!entering && previousLength!=n;
        if(changed)adjusting=true;
        previousLength=n;
        const double microSpeed=sliceMotion.tick(drift,n,scale,entering,changed,rng);
        const float pre=timecolor::rate(float(sliceBus.pre),scale);
        const float dc=timecolor::rate(.012567f,scale),high=timecolor::rate(.016755f,scale);
        x=x+returned*feedback;
        for(auto& stage:collageIn)x=stage.lp(x,pre);
        x=x-collageDC[1].lp(collageDC[0].lp(x,dc),dc);
        put(soft(detector.tick(x)));
        Frame pair[2];
        for(int j=0;j<2;++j) {
            Segment& s=pieces[j];
            if(entering || !s.length) {
                s.fast=false;
                s.tone.set(false,feedback,scale);
                locate(s,j,n,repeats,false);
            }else if(repeats!=repeatPrev)s.repeat=s.count;
            Frame y=pieceRead(s);
            const float low=timecolor::rate(s.tone.tick(),scale);
            y=s.lp[1].lp(s.lp[0].lp(y,low),low);
            pair[j]=y-s.hp[1].lp(s.hp[0].lp(y,high),high);
            const int oldN=s.length*(1+int(s.half));
            const bool retime=std::abs(oldN-n)>1;
            const double v=retime?std::floor(2147483648./oldN):microSpeed;
            s.pos+=v*(s.half?2:1)*(s.fast?2:1)-int(s.fast);
            if(s.pos>=2147483647.) {
                s.pos=0.;
                s.fast=rng.pick(101)<sliceMotion.threshold() && rng.pick(4)!=0;
                s.tone.set(s.fast,feedback,scale);
                if(++s.count>s.repeat || retime){
                    s.count=0;
                    if(retime || sliceMotion.current==sliceMotion.goal)locate(s,j,n,repeats,true);
                }
            }
        }
        repeatPrev=repeats;
        advance();
        Frame wet=pair[0]*(1.f-.33f*blend)+pair[1]*(.66f*blend);
        // A distinct return filter closes during length changes only.
        if(adjusting && std::abs(pieces[0].length-n)<=1 &&
           std::abs(pieces[1].length*(1+int(pieces[1].half))-n)<=1)adjusting=false;
        collagePost+=clamp((adjusting?.5f:1.f)-collagePost,-.0001f/scale,.0001f/scale);
        const float post=timecolor::rate(collagePost,scale);
        for(auto& stage:finalLP)wet=stage.lp(wet,post);
        returned=soft(wet*1.32f);
        return returned*(.66f*level);
    }

    Frame reverse(Frame x,float time,float amount,float drift,float beat,bool entering) {
        const float speed=time<.35f?.5f+.5f*time/.35f:time<=.65f?1.f:1.f+(time-.65f)/.35f;
        const int n=int(std::round(sr*beat));
        const int fade=std::max(1,int(400*scale));
        if(entering) {
            for(auto& h:heads) h.length=0;
            untilLaunch=n;
        }
        if(untilLaunch>n) untilLaunch=n;
        if(untilLaunch<=0) {
            Head& h=heads[nextHead];
            nextHead=(nextHead+1)%4;
            h.length=n; h.age=0; h.origin=wrap(write-1); h.pos=0.0;
            // Keep attack times on the beat. The edge envelope does not shorten the period.
            untilLaunch=n;
        }
        --untilLaunch;
        put(x);
        Frame wet{};
        for(auto& h:heads) {
            if(h.age>=h.length) continue;
            h.speed+=.18f*(speed-h.speed);
            const int i=int(h.pos);
            const float f=float(h.pos-i);
            const int j=i+1==h.length?0:i+1;
            Frame d=at(h.origin-i)*(1.f-f)+at(h.origin-j)*f;
            if(i>=h.length-fade && h.age>=h.length-i) {
                const int k=h.origin-i+h.length;
                const Frame extra=at(k)*(1.f-f)+at(k-1)*f;
                const float a=window(float(i-h.length+fade)/fade);
                d=d*(1.f-a)+extra*a;
            }
            const float edge=window(float(std::min(h.age+1,h.length-h.age))/fade);
            const float ramp=.28f+1.15f*h.age/h.length;
            wet=wet+h.second.lp(h.first.lp(d,pole(15500.f)),pole(15500.f))*(edge*ramp);
            h.pos+=h.speed;
            if(h.pos>=h.length) h.pos-=h.length;
            ++h.age;
        }
        advance();
        static constexpr float rates[]={0,1,.45f,.45f,.26f};
        static constexpr float depths[]={0,.23f,.51f,.75f,1};
        backwardsDepth=clean(backwardsDepth+pole(1.5f)*(curve(drift,depths)-backwardsDepth));
        cycle(backwardsPhase,(.13f+2.4f*curve(drift,rates))/sr);
        const float d=scale*backwardsDepth;
        const float w=64.f*std::sin(2.f*pi*backwardsPhase);
        backwardsMod.push(wet);
        return backwardsMod.read(1.f+(96.f+w)*d,1.f+(96.f-w)*d)*unit(2.f*amount);
    }

public:
    static float dryGain(int fx,float amount){
        float k=axis(amount);
        if(fx==2)k=spaceMix(k);
        return fx==2||fx==4 ? unit(2.f-2.f*k) : 1.f;
    }
    void prepare(float sampleRate) {
        sr=clamp(sampleRate,8000.f,192000.f);
        scale=sr/48000.f;
        history.assign(int(std::ceil(sr*32.768f))+4,Frame{});
        splice.prepare();detector.prepare(sr);
        for(auto& stage:shortEcho) stage.prepare(int(16*scale)+4);
        roomMod.prepare(int(256*scale)+4);
        backwardsMod.prepare(int(200*scale)+4);
        constexpr int lengths[]={1217,1297,1399,1481,1549,1627,1697,1777,605,480,371,244,972,348,998};
        for(int i=0;i<15;++i) room[i].prepare(lengths[i],scale);
        reset();
    }
    void reset() {
        current=-1; write=0; recorded=0; cross=1.f; oldTime={}; newTime={};
        valid=0; // O(1) invalidation of the 32.768-second history.
        for(auto& stage:shortEcho) stage.reset();
        roomMod.reset(); backwardsMod.reset();
        for(auto& loop:room) loop.reset();
        for(auto& echoState:echoes) echoState={};
        for(auto& piece:pieces) piece={};
        for(auto& h:heads) h={};
        for(auto& filter:finalLP) filter={};
        roomIn={}; roomOut={}; roomModel={};
        for(auto& stage:collageIn)stage={};
        for(auto& stage:collageDC)stage={};
        returned={};sliceMotion={};
        collagePost=1.f;repeatPrev=-1;previousLength=0;adjusting=false;
        nextHead=0; untilLaunch=-1; backwardsPhase=0.f; backwardsDepth=0.f;
        rng.reset();reel={};detector.reset();sliceBus={};
    }
    Frame tick(int effect,Frame input,const Knobs& k) {
        assert(!history.empty());
        const bool entering=effect!=current;
        current=effect;
        const float x=axis(k.primary), a=axis(k.amount), d=axis(k.alt);
        const float beat=period(k.bpm);
        switch(effect) {
            case 0: case 1: return echo(effect==1,input,x,a,d,beat,stereo(k.style),entering);
            case 2: return space(input,x,a,d,stereo(k.style));
            case 3: return collage(input,x,a,d,beat,entering);
            case 4: return reverse(input,x,a,d,beat,entering);
            default:return {};
        }
    }
};
} // namespace chroma
