#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>
#include <cassert>
namespace chroma {
constexpr float pi = 3.14159265358979323846f;
inline float clamp(float x, float lo, float hi) { return std::max(lo,std::min(hi,x)); }
inline float lerp(float a, float b, float t) { return a+(b-a)*t; }
struct Frame { float l=0, r=0; };
inline Frame operator+(Frame a, Frame b){ return {a.l+b.l,a.r+b.r}; }
inline Frame operator-(Frame a, Frame b){ return {a.l-b.l,a.r-b.r}; }
inline Frame operator*(Frame a, float t){ return {a.l*t,a.r*t}; }
inline Frame operator*(float t, Frame a){ return a*t; }
struct Knobs {
    float primary=0.5f, amount=0.5f, alt=0.5f, bpm=0;
    int style=0;
};
// Single-producer ring. Read before writing for a one-sample minimum delay.
class Delay {
    std::vector<float> data;
    // Every writer restarts at zero after reset. Unwritten positions
    // read as silence until overwritten, including interpolation neighbors.
    int head=0, valid=0;
    float at(int i) const {return i<valid?data[i]:0.f;}
public:
    void prepare(int maxSamples){
        data.assign(std::max(2,maxSamples)+1, 0.0f);
        reset();
    }
    void reset(){head=valid=0;}
    void push(float x){
        data[head]=x;
        if(valid<int(data.size()))++valid;
        if (++head==int(data.size())) head=0;
    }
    float read(float delaySamples) const {
        const int size=int(data.size());
        const float d=clamp(delaySamples,1.f,float(size-1));
        const int i=int(d);
        int a=head-i;
        if (a<0) a+=size;
        const int b=(a==0?size:a)-1;
        return lerp(at(a),at(b),d-float(i));
    }
};
} // namespace chroma
