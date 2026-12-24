// Panel coordinates are in the view's logical (flipped) bounds, even at 66%.
namespace face {
constexpr double blockLeft(int slot){return 23.+278.*slot;}
inline NSRect gripRect(int slot){return R(blockLeft(slot),148,185,43);}
inline NSRect blockArea(){return R(12,136,W-24,427);}
struct BlockDrag {
    chroma::Order base{};
    unsigned revision=0;
    int from=-1, to=-1;
    NSPoint start{}, point{};
    bool lifted=false;
    bool armed() const {return from>=0;}
    bool preview() const {return lifted&&to>=0;}
    void begin(const live::Display& s,int source,NSPoint p){
        base=s.p.order;revision=s.orderRevision;from=to=source;
        point=start=p;lifted=false;
    }
    bool current(const live::Display& s) const {
        return revision==s.orderRevision && base==s.p.order;
    }
    void track(NSPoint p){
        point=p;
        if(!lifted)lifted=std::hypot(p.x-start.x,p.y-start.y)>=5.;
        if(!lifted)return;
        to=NSPointInRect(p,blockArea())?std::clamp(int((p.x-16.)/278.),0,3):-1;
    }
    chroma::Order proposal() const {
        auto result=base;
        if(!preview() || from==to)return result;
        // Insert at the indicated position, preserving all other pairs' order.
        if(from<to)std::rotate(result.begin()+from,result.begin()+from+1,result.begin()+to+1);
        else std::rotate(result.begin()+to,result.begin()+from,result.begin()+from+1);
        return result;
    }
    double left() const {
        return std::clamp(blockLeft(from)+point.x-start.x,9.,W-273.);
    }
};
inline void grip(double x){
    for(int row=0;row<3;row++)for(int col=0;col<2;col++)
        disc(x+13+col*5,164.5+row*5,1.35,ink,.74);
}
inline void landing(int slot,Color accent){
    const double x=blockLeft(slot);
    const auto r=R(x+1,149,262,398);
    plate(r,accent,10,.14);
    auto border=[NSBezierPath bezierPathWithRoundedRect:r xRadius:10 yRadius:10];
    const CGFloat pattern[]={6,5};
    [border setLineDash:pattern count:2 phase:0];border.lineWidth=1.5;
    [col(ink,.48)setStroke];[border stroke];
    txt([NSString stringWithFormat:@"移到第 %d 位",slot+1],R(x,319,264,36),15,ink,2);
}
} // namespace face
