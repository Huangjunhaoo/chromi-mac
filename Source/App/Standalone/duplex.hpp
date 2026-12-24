#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace live {

struct Device {
    uint32_t id = 0;
    std::string name;
    int inputs = 0, outputs = 0;
    double rate = 0;
    unsigned frames = 0;
};

// Nonthrowing, no allocation, no control-thread API calls. All four planes are disjoint.
using Render = void (*)(void* ctx, const float* left, const float* right,
                        float* outL, float* outR, unsigned count);

// Serialize all methods on the controller thread. Poll healthy() while running.
// The caller owns context until stop() returns. No default device/settings are changed.
class Duplex {
public:
    Duplex();
    ~Duplex();
    Duplex(const Duplex&) = delete;
    Duplex& operator=(const Duplex&) = delete;
    static std::vector<Device> list();
    bool start(uint32_t id, int inL, int inR, int outL, int outR, Render render,
               void* context, std::string& error);
    bool start(uint32_t id, int inL, int inR, int outL, int outR, Render render,
               void* context, std::string& error, double expectedRate);
    void stop();
    bool healthy() const;
    unsigned callbackFrames() const;
    unsigned faults() const;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace live
