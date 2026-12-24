#pragma once
#include "common.hpp"

namespace chroma {
// Texture. All time-varying filters use independent state per channel.
// The shared history deliberately has three independent producer positions.
class Texture {
    struct Svf {
        Frame z1{},z2{};
        Frame step(Frame in,float fcNorm,float damping,bool hp) {
            float g=std::tan(pi*clamp(fcNorm,0.00005f,0.44f));
            float a=1.f/(1+g*(g+damping));
            Frame bp=(z1+(in-z2)*g)*a, lp=z2+bp*g;
            z1=bp*2-z1; z2=lp*2-z2;
            return hp ? in-lp-bp*damping : lp;
        }
    };
    struct State {
        Svf low,high,tiltLo,tiltHi,pre,post,radioHP,radioLP;
        float side=0,energy=0,gain=1,env=0;
        int count=0;
        float cycle=0,event=0,window=0,depth=0.35f;
        float phase=0,cross=0,sign=0,gate=1;
        Frame held{};
        int freeze=0,next=0,div=0;
        uint32_t noise=0x51613u;
        int pos[3]={0,0,0};
        // Only modulates delay / event timing. Never injected into the signal.
        float random(){
            noise^=noise<<13; noise^=noise>>17; noise^=noise<<5;
            return float(noise>>8)*(1.f/16777216.f);
        }
    } s;
    float fs=48000, inv=1.f/48000;
    std::vector<Frame> history;
    // All three producers begin at zero. Their written prefixes overlap.
    int valid=0;
    Frame at(int i) const {return i<valid?history[i]:Frame{};}
    Delay shortL,shortR;
    static Frame blend(Frame a,Frame b,float v){return a+(b-a)*v;}
    static float sat(float x){return clamp(x,0,1);}
    static Frame shape(Frame x,float d){
        return {std::tanh(d*x.l)/d,std::tanh(d*x.r)/d};
    }
    static float wrap(float x){return x-std::floor(x);}
    static float curve(float x,const float (&nodes)[7]){
        float a=6*sat(x); int i=std::min(5,int(a));
        return lerp(nodes[i],nodes[i+1],a-i);
    }
    Frame read(int h,float d) const {
        int n=int(history.size());
        d=clamp(d,1.f,float(n-1));
        int a=s.pos[h]-int(d);
        if(a<0) a+=n;
        return blend(at(a),at(a? a-1:n-1),d-int(d));
    }
    void put(int h,Frame x){
        int& p=s.pos[h];
        history[p]=x;
        valid=std::max(valid,p+1);
        if(++p==int(history.size())) p=0;
    }
    Frame filter(Frame x,float a,int style){
        // R138 / R461. Map the two tilt paths independently.
        if(style==1){
            constexpr float lows[]={1000,2666,6703,8500,8500,8500,8500};
            constexpr float highs[]={0,0,0,0,101,499,1999};
            float tilt=clamp((a-.5f)*2.04f,-1.f,1.f);
            Frame low=s.tiltLo.step(x,curve(a,lows)*inv,1.4f,false);
            Frame hi=s.tiltHi.step(blend(x,low,sat(-tilt*2.4f)),curve(a,highs)*inv,1.4f,true);
            return blend(x,tilt<0?low:hi,sat((std::abs(tilt)-0.009f)*2.4f));
        }
        if(style==2){
            Frame y=s.high.step(x,inv*24*std::pow(320.f,a),1.22f,true);
            return blend(x,y,sat(a*30.f));
        }
        Frame y=s.low.step(x,inv*75*std::pow(250.f,a),1.22f,false);
        return blend(x,y,sat((1-a)*30.f));
    }
    Frame squash(Frame x,float a){
        // Two detectors. Use the previous group for a causal per-frame API.
        float m=std::max(std::abs(x.l),std::abs(x.r));
        s.side+=m*m;
        Frame pre=s.pre.step(x,inv*(35+80*a),1.45f,true);
        float r=(std::abs(pre.l)+std::abs(pre.r))*.5f;
        s.energy+=r*r;
        if(++s.count==16){
            float rms=std::sqrt(s.side*.0625f), sum=std::sqrt(s.energy*.0625f);
            float env=std::max(sum,.6f*rms);
            float tau=env>s.env?.0016f:.055f+.15f*a;
            s.env+=(env-s.env)*(1-std::exp(-16*inv/tau));
            s.side=s.energy=0; s.count=0;
        }
        float threshold=.54f*std::exp(-3.25f*a);
        float reduction=std::pow(std::max(1.f,s.env/threshold),-.92f*a);
        s.gain+=(reduction-s.gain)*std::min(1.f,inv*1300.f);
        Frame y=shape(pre*(s.gain*(1+3.1f*a)),.65f+a);
        y=s.post.step(y,inv*(18300-9500*a),1.35f,false);
        return blend(x,y,sat(2.4f*a));
    }
    // Distances and timers below use 48 kHz reference frames. Short delay
    // writes before reading. The shared long history does the opposite.
    struct Tape {
        struct Pair {
            Frame a{},b{};
            Frame lp(Frame x,float k){
                a=a+(x-a)*k;
                b=b+(a-b)*k;
                if(std::abs(a.l)+std::abs(b.l)<1.e-25f)a.l=b.l=0;
                if(std::abs(a.r)+std::abs(b.r)<1.e-25f)a.r=b.r=0;
                return b;
            }
        } low,high;

        float lo=0,hi=0,loStep=0,hiStep=0;
        // The shape, detector and local wet level are independent of the
        // delay controls. All service counters use stereo pairs at 48 kHz.
        struct Dynamics {
            uint64_t frame=0;
            double phase=0;
            float strength=0.f, driveTarget=0.f, drive=0.f;
            float input=1.f, output=0.f, wet=0.f, volume=0.f;
            float ratioControl=0.f, gateControl=0.f, ratioGoal=0.f;
            float gate=0.f, ratio=0.f, makeup=0.f, makeupGoal=0.f;
            float energy=0.f, first=0.f, second=0.f, env=0.f;
            float gainGoal=0.f, gain=0.f;
            bool warm=false;
            static float towards(float a,float b,float amount){
                return a+clamp(b-a,-amount,amount);
            }
            // Direct seven-row control, quantized before interpolation.
            static float grid(float q){
                return q<.005f?0.f:q>.995f?1.f:(1+int(q*1536.f))/1536.f;
            }
            void controls(float q){
                const float z=grid(q)*6;
                const float a=sat(z),b=sat(z-1),d=sat(z-3),e=sat(z-4),f=sat(z-5);
                strength=towards(strength,.15f+.1f*a+.15f*b+.09f*d+.04f*e+.13f*f,.25f);
                volume=towards(volume,.5791f-.0452f*a-.03f*b,.25f);
                ratioControl=towards(ratioControl,.16f+.27f*a+.08f*e,.1f);
                gateControl=towards(gateControl,.4f-.15f*a-.1f*b-.04f*e,.1f);
            }
            void shape(){
                drive+=.002f*(driveTarget-drive);
                if(std::abs(driveTarget-drive)<.002f)drive=driveTarget;
                // Use the second of four calibration bands. The fixed-point
                // 8-bit shifter is absorbed into the host sample units.
                const float band=3.45f*std::max(0.f,drive-.125f);
                const float exponent=drive<.125f?16.f*drive:2.f+band;
                const int k=int(exponent);
                const float f=exponent-k;
                const float correction=1.f+.57f*sat(band)+1.57f*std::max(0.f,band-1.f);
                const float pow2=float(1<<k);
                input=pow2*(1.f+f);
                output=correction*(1.f-.5f*f)/pow2;
            }
            void service(float q,float event){
                uint64_t n=frame;
                if(n>=880 && (n-880)%960==0)controls(q);
                if(n>=400 && (n-400)%480==0)driveTarget=strength+.2f*event;
                if(n%32==16)shape();
                if(n>=1200 && (n-1200)%1216==0){
                    if((n-1200)%6080==0){
                        ratioGoal=ratioControl;
                        gate=.00512f*gateControl;
                        makeupGoal=std::min(4.f,std::pow(gateControl,-ratioControl));
                    }
                    ratio+=.1f*(ratioGoal-ratio);
                    warm=true;
                }
                makeup=towards(makeup,makeupGoal,4.f*214748.f/2147483648.f);
                wet=towards(wet,volume*2.f,1.f/400.f);
            }
            void listen(float sum){
                // Detector sees 32x the internal samples, whose full scale
                // here is 1/256. The square root is halved before threshold.
                const float x=sat(sum*(warm?.125f:1.f/256));
                energy+=(x*x-energy)*.125f;
                if(energy<1.e-28f)energy=0;
                if(frame%8==7){
                    float over=std::max(0.f,.5f*std::sqrt(energy)-gate);
                    first+=.5439f*(over-first);
                    second+=.5439f*(first-second);
                    const bool active=frame>=2416;
                    env=sat((active?.84319097f:.07f)*second+(active?.98662484f:1.f)*env);
                    const int i=std::min(2046,int(2047.f*sat(4.f*env)*ratio));
                    gainGoal=std::exp2((-3.5f/2047.f)*i);
                    if(first+second+env<1.e-24f)first=second=env=0;
                }
                gain+=.002f*(gainGoal-gain);
                ++frame;
            }
        } dyn;
        // Linked transport. Integrated at reference rate even for 96 kHz
        // hosts, so the controller and both heads share the same clock.
        struct Motion {
            // A local shuffled congruential source models an isolated tape.
            // Its state is never shared with the other effects.
            struct Picks {
                uint32_t seed=0,select=0;
                std::array<uint32_t,32> pool{};
                uint32_t next(){return seed=seed*1664525u+1013904223u;}
                Picks(){
                    for(int i=0;i<8;++i)next();
                    for(auto& v:pool)v=next();
                    select=seed;
                }
                double unit(){
                    auto& slot=pool[select%32];
                    select=slot;slot=next();
                    return double(select%1073741824u)/1073741824.;
                }
                int between(int lo,int hi){return lo+int(unit()*(hi-lo+1));}
            } random;
            // A wait already in progress is not replaced when a new one
            // is drawn. Keep the old deadline even if this lane pauses.
            struct Lane {
                float value=0;
                uint64_t due=1000;
                int next=500;
                bool up=false,armed=false;
                bool advance(Picks& p,uint64_t now,int a,int b,int c,int d,float alpha){
                    const float end=up?1.f:0.f;
                    if(alpha==0)value+=clamp(end-value,-.1f,.1f);
                    else {
                        value+=alpha*(end-value);
                        if(std::abs(value-end)<alpha)value=end;
                    }
                    if(std::abs(value-end)<1.e-6f)value=end;
                    if(value!=end || now<=due)return false;
                    due+=next;
                    up=armed;armed=!armed;
                    next=up?p.between(a,b):p.between(c,d);
                    return up;
                }
            } hp,lp,side,lift;
            // Units for the two random ramps are fractions of full scale.
            struct Ramp {
                double position=1.,target=.25;
                void move(Picks& p,double increment){
                    if(position==target && target>0.)return;
                    position+=std::clamp(target-position,-increment,increment);
                    if(position==target)target=p.unit();
                }
            } slow,fast;
            // Each side has its own slowly varying loss after the shared
            // detector. No pan law and no crossfeed between channels.
            struct Loss {
                Ramp lane{0.,.25};
                int remaining=0;
                double step=0.;
                float amount=0,goal=0;
                void schedule(Picks& p){
                    if(remaining-- >0)return;
                    int band=p.between(0,4);
                    step=band==0?.000993:band==1?.001395:band==2?.001122:band==3?.000902:.001032;
                    remaining=p.between(250,3000);
                }
                float advance(Picks& p,uint64_t t){
                    if(t%4==3 && step>0)lane.move(p,step);
                    amount+=clamp(goal-amount,-.0025f,.0025f);
                    return 1.f-amount*float(lane.position);
                }
            };
            Loss left{{0.,.25},488},right{{0.,.25},2010};
            Frame level{1,1};
            static constexpr double full=2147483648.;
            uint64_t frame=0;
            unsigned cycle=0;
            double speed=1682192./full;
            float color=0,bass=0,bright=0,motion=0,intensity=0;
            int depth=0,spread=0,depthGoal=0,spreadGoal=0;
            int base=0,baseGoal=0,shortCode=0;
            int eventWait=0,gap=0,sideWait=0;
            float envelope=0;
            double eventPhase=1,eventIncrement=0;
            bool waiting=false,active=false;
            int limit=0,turns=0,slot=0,depthRequest=0,amplitude=0,gate=0;
            double pulse=0,pace=0,pending=0,modulation=0;
            static void slew(int& value,int target,int step){
                value+=std::clamp(target-value,-step,step);
            }
            void service(float q){
                const float v=Dynamics::grid(q);
                if(frame>=880 && (frame-880)%960==0){
                    constexpr float flutter[]={.13f,.19f,.23f,.63f,.72f,1,1};
                    constexpr float events[]={0,0,.02f,.11f,.25f,.66f,1};
                    constexpr float treble[]={.860332f,.773181f,.773181f,.670294f,.552516f,.5176f,.466052f};
                    constexpr float lows[]={.007122f,.0071f,.0106f,.013064f,.016628f,.016628f,.016628f};
                    constexpr float tint[]={0,0,0,.05f,.25f,.5f,1};
                    auto track=[v](float& y,const float (&points)[7]){
                        y+=clamp(curve(v,points)-y,-.25f,.25f);
                    };
                    track(motion,flutter);track(intensity,events);
                    track(bright,treble);track(bass,lows);track(color,tint);
                }
                const auto now=frame+16;
                side.advance(random,now,13584,27168,5424,13584,.5f);
                hp.advance(random,now,2400,288000,2400,6000,.33f);
                lp.advance(random,now,12000,240000,6000,14400,.33f);
                if(v<.5f)speed=1682192./full;
                else if(lift.advance(random,now,13584,27168,5424,13584,0)){
                    // Four speed bands, chosen only on a rising turn.
                    const int pick=random.between(0,3);
                    speed=(pick==0?1825360.:pick==1?1607032.:pick==2?1735880.:1986420.)/full;
                }
                if(q<.1f){slot=0;pending=72./full;}
                // Full positive fixed point is just below 1. Truncate the
                // two depth controls to whole frames before moving the heads.
                depthGoal=int(40.+motion*(40.+20.*lift.value)-.00001)*256;
                spreadGoal=int(8.75+motion*(26.25+17.5*lift.value)-.00001)*256;
            }
            void event(){
                if(--sideWait<=0){
                    sideWait=random.between(1000,3000);
                    const float low=.17f*motion;
                    const float high=.16f+motion*(.30f+.25f*side.value);
                    left.goal=lerp(low,high,float(random.unit()));
                    right.goal=lerp(low,high,float(random.unit()));
                }
                if(--eventWait>0)return;
                waiting=!waiting;
                if(!waiting){eventWait=gap;return;}
                if(eventPhase<1)return;
                const int band=std::min(4,int(5*intensity));
                const int count=band<2?0:band==2?3:band==3?7:9;
                const int pick=random.between(0,std::max(0,count-1));
                limit=random.between(1,2);
                // First pair from the measured lane; group the remaining
                // short-head excursions by speed, avoiding a raw ROM table.
                const bool slowPair=pick==1||pick==3||pick==6||pick==8;
                const double hz=pick==0?423037.*48000./full:
                    pick==4?12.7:slowPair?1.45+.18*pick:5.+.18*pick;
                const double span=pick==0?152.576:pick==6?614.:pick==3?418.:
                    pick==5?297.:slowPair?186.:128.;
                pending=hz/48000.;
                slot=256*int(span*std::min(1.f,2*intensity));
                const int hi=band<2?1000:band==2?1200:band==3?1500:2500;
                eventWait=random.between(intensity>0?750:0,intensity>0?hi:0);
                gap=random.between(intensity>0?(band==4?500:1000):0,
                                   intensity>0?(band<2?5000:band<4?3000:2000):0);
                eventPhase=0;eventIncrement=eventWait?std::floor((1.f/eventWait)*full)/full:1.;
                active=true;
            }
            void shortHead(){
                slew(base,baseGoal,4);
                if(frame && frame%960==0){
                    pace=pending;depthRequest=slot;
                }
                if(depthRequest>256)gate=std::min(100004,gate+1);
                if(depthRequest<=256 || gate==100004){
                    slew(amplitude,std::max(0,depthRequest),64);
                    if(amplitude==0 && gate>0)--gate;
                }
                auto apply=[&](double retain){
                    fast.move(random,pace);
                    modulation=fast.position+retain*std::clamp(modulation-fast.position,-1./4096,1./4096);
                };
                if(active){
                    pulse+=pace;
                    apply(.99);
                    if(pulse>=1.){
                        pulse=0.;
                        if(++turns>limit){
                            turns=0;active=false;fast.target=0;
                            auto jitter=[&](){return depthRequest+random.between(-500,499);};
                            depthRequest=jitter()<0?0:jitter()>262144?262144:jitter();
                            apply(.9);
                        }
                    }
                }
                shortCode=base+int(amplitude*modulation);
            }
            void tick(float q,float g){
                if(frame==0 || (frame>=400 && (frame-400)%480==0)){
                    service(q);
                    baseGoal=int(std::min(103204.f,103205.f*sat(16*q)*sat((1-g)*10)));
                }
                if((frame%64==15 || frame%64==16) && eventPhase<1.){
                    eventPhase=std::min(1.,eventPhase+eventIncrement);
                    envelope=float(1.-eventPhase);
                }
                if(frame%64==16)event();
                if(frame%64==48){right.schedule(random);left.schedule(random);}
                shortHead();
                level.l=left.advance(random,frame);
                level.r=right.advance(random,frame);
                if(++cycle==68573)cycle=0;
                if(frame%4==1)slow.move(random,speed);
                slew(depth,depthGoal,1);slew(spread,spreadGoal,1);
                ++frame;
            }
            float delay()const{
                const double wave=std::sin((cycle*31317./full)*6.283185307179586);
                return float(25600+int(depth*wave)+int(spread*slow.position))/256.f;
            }
        };
        Motion motion;
        float previousDelay=100,previousShort=0;
        double powerSum=0;
    } tape;
    static float tapePole(float k,float step){
        return step==1.f?k:1.f-std::pow(1.f-k,step);
    }
    static float tapeClip(float x){
        x=clamp(x,-1.f,1.f);
        return x*(1.f-x*x*(1.f/3.f));
    }
    Frame cassette(Frame x,float a,float mix){
        Tape& u=tape;
        const float step=48000.f*inv;
        const float q=sat(1.05f*a-.025f), g=sat(1.05f*mix-.025f);
        auto& dyna=u.dyn;
        auto& m=u.motion;
        const double prior=dyna.phase;
        dyna.phase+=48000./fs;
        const int count=int(dyna.phase);
        dyna.phase-=count;
        for(int i=0;i<count;++i){
            if(m.frame%160==144){
                const float dark=std::max(sat(2*m.envelope)*m.intensity,m.color*m.lp.value);
                const float thin=std::max(m.envelope*m.intensity,m.color*m.hp.value);
                u.loStep=(tapePole(m.bright-.265f*dark,step)-u.lo)/256;
                u.hiStep=(tapePole(m.bass+.05f*thin,step)-u.hi)/256;
            }
            if(step<1.f){
                u.previousShort=m.shortCode/256.f;
                u.previousDelay=m.delay();
            }
            m.tick(q,g);
            u.lo+=u.loStep;u.hi+=u.hiStep;
        }
        shortL.push(x.l);shortR.push(x.r);
        // At higher rates interpolate between adjacent controller ticks
        // to avoid a two-sample staircase during the faster head changes.
        const float fraction=step<1.f?float(dyna.phase):1.f;
        const float d=1.f+lerp(u.previousShort,m.shortCode/256.f,fraction)/step;
        const Frame fromShort{shortL.read(d),shortR.read(d)};
        const float delay=lerp(u.previousDelay,m.delay(),fraction);
        Frame y=read(0,delay/step);
        put(0,fromShort);

        // The long ring stores the short output before nonlinear processing.
        // Emulate the shape, low and high pass pair, then linked detector.
        const float event=m.envelope*m.intensity;
        // At normal interface rates there is at most one control change
        // per host sample. Preserve the 48 kHz gain/meter update cadence.
        if(count)dyna.service(q,event);
        y={tapeClip(y.l*dyna.input)*dyna.output,tapeClip(y.r*dyna.input)*dyna.output};
        y=u.low.lp(y,u.lo);
        y=y-u.high.lp(y,u.hi);
        const float sum=std::abs(y.l)+std::abs(y.r);
        if(step==1.f)dyna.listen(sum);
        else {
            const double square=double(sum)*sum;
            if(!count)u.powerSum+=square*(48000./fs);
            else {
                dyna.listen(float(std::sqrt(u.powerSum+square*(1.-prior))));
                u.powerSum=square*dyna.phase;
                for(int i=1;i<count;++i){
                    dyna.service(q,event);
                    dyna.listen(sum);
                }
            }
        }
        y=y*(dyna.gain*dyna.makeup*dyna.wet);
        y.l*=m.level.l;y.r*=m.level.r;
        // Keep the input audible while only the cold detector is muted.
        // Reach the selected mix with the first makeup target.
        const float engage=dyna.frame<4348?sat((float(dyna.frame)-1200.f)/3148.f):1.f;
        return blend(x,y,sat(7*q)*engage);
    }
    Frame broken(Frame x,float a){
        // Two staggered read heads. A raised-cosine event bends both delays,
        // with unequal depth and an independent amplitude dip.
        s.cycle+=inv*(.52f+2.2f*a);
        if(s.cycle>=1){
            s.cycle-=1;
            s.depth=.56f+.44f*s.random();
            s.event=0;
        }
        s.event=std::min(1.f,s.event+inv/(.095f+.19f*a));
        float bend=.5f-.5f*std::cos(2*pi*s.event);
        s.window=wrap(s.window+inv/.024f);
        float w=.5f-.5f*std::cos(2*pi*s.window);
        float d=fs*(.0012f+a*(.002f+.044f*s.depth*bend));
        Frame b=blend(read(1,d+fs*.00033f*a),read(1,d),w);
        Frame c=read(1,d+fs*.00007f*a);
        put(1,x);
        Frame mod{b.l,.78f*b.r+.22f*c.r};
        mod=mod*(1-.84f*a*bend);
        return blend(x,mod,sat(5.f*a));
    }
    Frame interference(Frame x,float a){
        constexpr float boundaries[]={21,38,55,73,90,107};
        int style=0;
        for(float b:boundaries)style+=int(a*127>=b-.5f);
        const float rate[]={3,8,21,34,63,93,149};
        s.phase=wrap(s.phase+inv*rate[style]);
        if(x.l*s.sign<0) s.cross=1-s.cross;
        if(x.l!=0) s.sign=x.l;
        if(--s.next<=0){
            s.next=int(fs*(.052f+(.16f+.4f*(1-a))*s.random()));
            s.freeze=int(s.next*(.06f+.49f*s.random())*a);
        }
        bool hold=s.freeze>0;
        if(hold)--s.freeze;
        s.gate+=((hold?0.f:1.f)-s.gate)*std::min(1.f,inv*620);
        Frame hi=s.radioHP.step(x,(140+1800*a)*inv,1.32f,true);
        Frame lo=s.radioLP.step(x,(6600-4900*a)*inv,1.5f,false);
        Frame y=blend(lo,hi,s.gate);
        if(--s.div<=0){
            s.held=y;
            s.div=1+int(fs*(.00028f*a+.0016f*(1-s.gate)*a));
        }
        y=blend(y,s.held,.16f*style);
        float carrier=std::sin(2*pi*s.phase);
        float amt=sat(a*.93f+.15f*(1-s.gate));
        y=y*lerp(1.f,carrier*(.72f+.28f*s.cross),amt);
        Frame z=read(2,fs*(.004f+.019f*a+.002f*carrier));
        put(2,shape(y+z*(.14f*a),1.2f));
        return blend(x,blend(y,z,.58f*(1-s.gate)),sat(1.66f*a));
    }
public:
    void prepare(float sampleRate){
        fs=sampleRate; inv=1/fs;
        history.resize(int(std::lround(fs*.384f)));
        int n=int(std::ceil(2048.f*fs/48000));
        shortL.prepare(n); shortR.prepare(n);
        reset();
    }
    void reset(){
        s=State{}; tape=Tape{}; s.event=1;
        valid=0;
        shortL.reset(); shortR.reset();
    }
    Frame tick(int effect,Frame input,const Knobs& k){
        float a=sat(k.amount);
        switch(effect){
            case 0:return filter(input,a,k.style);
            case 1:return squash(input,a);
            case 2:return cassette(input,a,k.primary);
            case 3:return broken(input,a);
            case 4:return interference(input,a);
            default:return input;
        }
    }
};
} // namespace chroma
