#pragma once
#include <cmath>
#include <cstdint>

namespace chroma {
// Single owner. Call events before the affected frame and tick once after it.
// Public port 1 is USB, 2 is DIN. Zero BPM means no tempo has been supplied.
class ClockSync {
    double rate = 48000.;
    std::uint64_t frame = 0, tapAt = 0, lastPulse = 0, anchor = 0;
    std::uint64_t anchorNs = 0, lastNs = 0;
    int selected = 0, owner = 0, intervals = 0;
    bool pending = false;
    float saved = 0, external = 0;
    static float bounded(double value) {
        return float(value<20. ? 20. : value>400. ? 400. : value);
    }
    void release() {
        owner = 0;
        intervals = 0;
        anchorNs = lastNs = 0;
        external = 0;
        pending = false;
    }
public:
    void prepare(float sampleRate) {
        rate = (sampleRate>0 && std::isfinite(sampleRate)) ? sampleRate : 48000.;
        reset();
    }
    void reset() {
        frame = tapAt = lastPulse = anchor = 0;
        saved = 0;
        selected = 0;
        release();
    }
    void tick() {
        ++frame;
        if (owner && double(frame-lastPulse)>3.*rate) release();
    }
    void source(int mode) {
        if (mode<0 || mode>3 || mode==selected) return;
        selected = mode;
        if (owner && mode && owner!=mode) release();
    }
    void resetTap() {
        pending = false;
        tapAt = 0;
    }
    void tap() {
        if (owner) return;
        const auto delta = frame-tapAt;
        if (!pending || double(delta)>5.*rate) {
            pending = true;
            tapAt = frame;
            return;
        }
        pending = false;
        if (delta) saved = bounded(60.*rate/double(delta));
    }
    void pulse(int port, std::uint64_t timeNs=0) {
        if ((port!=1 && port!=2) || (selected && port!=selected)) return;
        if (owner==1 && port==2) return;
        if (owner!=port) {
            // Retain the last published rate while acquiring the new port.
            pending = false;
            owner = port;
            anchor = lastPulse = frame;
            anchorNs = lastNs = timeNs;
            intervals = 0;
            return;
        }
        lastPulse = frame;
        // Never subtract timestamps across a restart or an untimed packet.
        // The audio-frame anchor spans the same pulses and remains valid.
        const bool validStamp = timeNs && (!lastNs ||
            (timeNs>lastNs && timeNs-lastNs<=3000000000ULL));
        if(!validStamp)anchorNs=0;
        lastNs=timeNs;
        if (++intervals%24) return;
        const double elapsed = anchorNs ? double(timeNs-anchorNs)*1.e-9*rate : double(frame-anchor);
        const double candidate = elapsed*24./intervals;
        const double prev = external>0 ? 60.*rate/external : 0.;
        // Compare the estimate at each beat. Bound the averaging history
        // so a very long steady train cannot mask a subsequent tempo change.
        const bool change = candidate>0 && (!external ||
                             std::abs(candidate-prev)>rate*(32./48000.));
        if (change) external = bounded(60.*rate/candidate);
        if (change || !candidate || intervals>=24*8 || (!anchorNs && validStamp)) {
            intervals = 0;
            anchor = frame;
            // An out-of-order final pulse must not bias the next window.
            anchorNs = validStamp ? timeNs : 0;
        }
    }
    void stop(int port) {
        if (owner && owner==port) release();
    }
    void setInternal(float bpm) {
        if (!std::isfinite(bpm)) return;
        pending = false;
        saved = bpm>0 ? bounded(bpm) : 0;
    }
    float internal() const { return saved; }
    float bpm() const { return external>0 ? external : saved; }
};
} // namespace chroma
