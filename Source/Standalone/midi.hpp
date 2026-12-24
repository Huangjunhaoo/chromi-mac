#pragma once
#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <string>

namespace live {
struct MidiEvent {
    int status,data1,data2;
    std::uint64_t timeNs=0; // CoreMIDI host timestamp, zero if unspecified
};

class Midi {
    struct Impl;
    std::unique_ptr<Impl> impl;
public:
    Midi();
    ~Midi();
    Midi(const Midi&)=delete;
    Midi& operator=(const Midi&)=delete;
    bool start(std::string& error);
    void stop();
    unsigned dropped() const;
    bool pop(MidiEvent& e);
};

namespace midi_detail {
std::uint64_t packetTimeNs(std::uint64_t ticks,std::uint32_t numer,std::uint32_t denom);
// Per-slot sequence numbers publish the data after reservation, also on wrap.
// Multiple receive callbacks may overlap. The audio thread never waits on one.
class Inbox {
    static_assert(std::atomic<std::uint64_t>::is_always_lock_free &&
                  std::atomic<unsigned>::is_always_lock_free);
public:
    static constexpr unsigned capacity=2048;
    Inbox();
    void discardAfterClose();
    bool pop(MidiEvent& e);
    unsigned dropped() const { return lost.load(std::memory_order_relaxed); }
    void receive(const std::uint32_t* words,unsigned count,std::uint64_t timeNs=0);
private:
    struct Cell {
        std::atomic<std::uint64_t> serial{0};
        MidiEvent event{};
    };
    std::array<Cell,capacity> cells;
    alignas(64) std::atomic<std::uint64_t> head{0};
    alignas(64) std::atomic<std::uint64_t> tail{0};
    std::atomic<unsigned> lost{0};
    void put(MidiEvent event);
};

// One independent, single-use gate per opened destination. The receive block
// captures a shared gate, never an application object or a borrowed pointer.
class Gate {
    static constexpr unsigned closed=1u<<31;
    std::atomic<unsigned> state{0};
    std::shared_ptr<Inbox> queue;
public:
    explicit Gate(const std::shared_ptr<Inbox>& box):queue(box){}
    void receive(const std::uint32_t* words,unsigned count,std::uint64_t timeNs=0);
    void close(); // control thread only
};
} // namespace midi_detail
} // namespace live
