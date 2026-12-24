#include "duplex.hpp"
#include <CoreAudio/CoreAudio.h>
#include <CoreFoundation/CoreFoundation.h>
#include <mach/mach_time.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <thread>

namespace live {
namespace {
using Address = AudioObjectPropertyAddress;
using Scope = AudioObjectPropertyScope;
constexpr Scope inputScope = kAudioObjectPropertyScopeInput;
constexpr Scope outputScope = kAudioObjectPropertyScopeOutput;
constexpr unsigned maxChannels = 1024;
constexpr unsigned slice = 2048;

Address prop(AudioObjectPropertySelector key, Scope scope = kAudioObjectPropertyScopeGlobal) {
    return {key, scope, kAudioObjectPropertyElementMain};
}
template<class T> bool readValue(AudioObjectID id, Address p, T& target) {
    UInt32 n = sizeof(T);
    return AudioObjectGetPropertyData(id, &p, 0, nullptr, &n, &target) == noErr &&
           n == sizeof(T);
}
std::vector<AudioObjectID> ids(AudioObjectID id, Address p) {
    UInt32 n = 0;
    constexpr auto size = sizeof(AudioObjectID);
    if (AudioObjectGetPropertyDataSize(id, &p, 0, nullptr, &n) != noErr ||
        !n || n % size || n > 65536 * size) return {};
    std::vector<AudioObjectID> list(n / size);
    if (AudioObjectGetPropertyData(id, &p, 0, nullptr, &n, list.data()) != noErr ||
        n % size || n > list.size() * size) return {};
    list.resize(n / size);
    return list;
}
std::string deviceName(AudioObjectID id) {
    CFStringRef name = nullptr;
    if (!readValue(id, prop(kAudioObjectPropertyName), name) || !name)
        return "Device " + std::to_string(id);
    auto length = CFStringGetMaximumSizeForEncoding(CFStringGetLength(name), kCFStringEncodingUTF8);
    char text[1024] = {};
    bool ok = length >= 0 && CFStringGetCString(name, text, sizeof(text), kCFStringEncodingUTF8);
    CFRelease(name);
    return ok && text[0] ? std::string(text) : "Device " + std::to_string(id);
}

struct Layout {
    std::vector<unsigned> widths;
    std::vector<AudioObjectID> streams;
    unsigned channels = 0;
    bool operator==(const Layout& rhs) const {
        return widths == rhs.widths && streams == rhs.streams;
    }
};
bool configuration(AudioObjectID id, Scope scope, Layout& layout) {
    Address p = prop(kAudioDevicePropertyStreamConfiguration, scope);
    constexpr auto offset = offsetof(AudioBufferList, mBuffers);
    UInt32 n = 0;
    if (AudioObjectGetPropertyDataSize(id, &p, 0, nullptr, &n) != noErr ||
        n < offset || n > offset + maxChannels * sizeof(AudioBuffer)) return false;
    std::vector<unsigned char> bytes(n);
    if (AudioObjectGetPropertyData(id, &p, 0, nullptr, &n, bytes.data()) != noErr ||
        n > bytes.size() || n < offset) return false;
    UInt32 count = 0;
    std::memcpy(&count, bytes.data(), sizeof count);
    if (!count || count > (n - offset) / sizeof(AudioBuffer)) return false;
    for (unsigned i = 0; i < count; ++i) {
        AudioBuffer b{};
        std::memcpy(&b, bytes.data() + offset + i * sizeof b, sizeof b);
        if (b.mNumberChannels == 0 || b.mNumberChannels > maxChannels - layout.channels) return false;
        layout.channels += b.mNumberChannels;
        layout.widths.push_back(b.mNumberChannels);
    }
    return true;
}
bool nativeStreams(AudioObjectID id, Scope scope, Layout& layout, double rate) {
    layout.streams = ids(id, prop(kAudioDevicePropertyStreams, scope));
    std::vector<unsigned> widths;
    for (AudioObjectID stream : layout.streams) {
        AudioStreamBasicDescription f{};
        if (!readValue(stream, prop(kAudioStreamPropertyVirtualFormat), f) ||
            f.mSampleRate != rate || f.mFormatID != kAudioFormatLinearPCM ||
            !(f.mFormatFlags & kAudioFormatFlagIsFloat) ||
            (f.mFormatFlags & kAudioFormatFlagIsBigEndian) != kAudioFormatFlagsNativeEndian ||
            f.mBitsPerChannel != 32 || !f.mChannelsPerFrame || f.mChannelsPerFrame > maxChannels ||
            f.mFramesPerPacket != 1) return false;
        bool split = f.mFormatFlags & kAudioFormatFlagIsNonInterleaved;
        unsigned stride = split ? 1 : f.mChannelsPerFrame;
        if (f.mBytesPerFrame != stride * sizeof(float) || f.mBytesPerPacket != f.mBytesPerFrame)
            return false;
        widths.insert(widths.end(), split ? f.mChannelsPerFrame : 1, stride);
        if (widths.size() > layout.widths.size()) return false;
    }
    return widths == layout.widths;
}
struct Format {
    Layout in, out;
    double rate = 0;
    bool load(AudioObjectID id, bool checkPCM) {
        UInt32 alive = 0;
        if (!readValue(id, prop(kAudioDevicePropertyDeviceIsAlive), alive) || !alive ||
            !readValue(id, prop(kAudioDevicePropertyNominalSampleRate), rate) ||
            !std::isfinite(rate) || rate <= 0 ||
            !configuration(id, inputScope, in) || !configuration(id, outputScope, out) ||
            out.channels < 2) return false;
        return !checkPCM || (rate >= 44100 && rate <= 96000 &&
            nativeStreams(id, inputScope, in, rate) && nativeStreams(id, outputScope, out, rate));
    }
    bool sameDevice(AudioObjectID id) const {
        Format f;
        return f.load(id, true) && f.rate == rate && f.in == in && f.out == out;
    }
};

// Only control-thread code mutates the configuration, and only when detached.
struct Bridge {
    AudioObjectID device = 0;
    Format format;
    int inL = 0, inR = -1, outL = 0, outR = 1;
    Render render = nullptr;
    void* client = nullptr;
    std::atomic<bool> active{false}, busy{false};
    std::atomic<unsigned> framesPerCallback{0};
    std::atomic<unsigned> errors{0}, revision{0}, checked{0};
    std::atomic<uint64_t> heartbeat{0};
    float l[slice]{}, r[slice]{}, a[slice]{}, b[slice]{};

    void fail() {
        if (active.exchange(false)) ++errors;
    }
    bool ready() const { return active && revision.load() == checked.load(); }
};

// HAL receives an opaque integer, not a pointer to the owner. Even late callbacks
// from a removed device can't acquire an object that has reused the same slot.
struct Slot {
    std::atomic<uintptr_t> token{0};
    std::atomic<Bridge*> target{nullptr};
    std::atomic<unsigned> pins{0};
};
static_assert(std::atomic<Bridge*>::is_always_lock_free && std::atomic<bool>::is_always_lock_free &&
              std::atomic<unsigned>::is_always_lock_free && std::atomic<uintptr_t>::is_always_lock_free &&
              std::atomic<uint64_t>::is_always_lock_free);
constexpr uintptr_t capacity = 16;
Slot slots[capacity];
std::atomic<uintptr_t> generation{1};
void* attach(Bridge* target) {
    for (uintptr_t i = 0; i < capacity; ++i) {
        const auto cookie = generation.fetch_add(1) * capacity + i;
        uintptr_t unused = 0;
        if (cookie && slots[i].token.compare_exchange_strong(unused, cookie)) {
            slots[i].target.store(target);
            return reinterpret_cast<void*>(cookie);
        }
    }
    return nullptr;
}
struct Pin {
    Slot& slot;
    Bridge* bridge;
    explicit Pin(void* ctx) : slot(slots[reinterpret_cast<uintptr_t>(ctx) % capacity]) {
        // Sequential consistency. Pin before reading target, validate token afterwards.
        ++slot.pins;
        bridge = slot.target.load();
        if (slot.token.load() != reinterpret_cast<uintptr_t>(ctx)) bridge = nullptr;
    }
    ~Pin() { --slot.pins; }
};

// Input data remains read-only. The layout may mix mono planes and interleaved groups.
struct Lane {
    float* first = nullptr;
    unsigned stride = 0;
    float& operator[](size_t i) const { return first[i * stride]; }
};
bool lanes(const AudioBufferList* list, const Layout& layout, int left, int right,
           Lane& x, Lane& y, unsigned& frames) {
    if (!list || list->mNumberBuffers != layout.widths.size()) return false;
    unsigned index = 0;
    for (unsigned i = 0; i < list->mNumberBuffers; ++i) {
        const AudioBuffer& buf = list->mBuffers[i];
        unsigned width = buf.mNumberChannels;
        if (width != layout.widths[i]) return false;
        unsigned l = static_cast<unsigned>(left) - index;
        unsigned r = static_cast<unsigned>(right) - index;
        index += width;
        if (l >= width && r >= width) continue;
        unsigned bytes = width * sizeof(float);
        if (!buf.mData || reinterpret_cast<uintptr_t>(buf.mData) % alignof(float) ||
            !buf.mDataByteSize || buf.mDataByteSize % bytes) return false;
        unsigned count = buf.mDataByteSize / bytes;
        if (frames && count != frames) return false;
        frames = count;
        auto* samples = static_cast<float*>(buf.mData);
        if (l < width) x = {samples + l, width};
        if (r < width) y = {samples + r, width};
    }
    if (right == -1) y = x;
    return x.first && y.first;
}
void silence(AudioBufferList* list) {
    if (!list) return;
    for (unsigned i = 0; i < list->mNumberBuffers; ++i) {
        auto& buf = list->mBuffers[i];
        if (buf.mData) std::memset(buf.mData, 0, buf.mDataByteSize);
    }
}
OSStatus propertyChanged(AudioObjectID, UInt32, const Address*, void* ctx) {
    Pin pin(ctx);
    if (pin.bridge) ++pin.bridge->revision;
    return noErr;
}
OSStatus process(AudioObjectID id, const AudioTimeStamp*, const AudioBufferList* input,
                 const AudioTimeStamp*, AudioBufferList* output, const AudioTimeStamp*, void* ctx) {
    Pin pin(ctx);
    silence(output);
    auto* b = pin.bridge;
    if (!b || !b->active) return noErr;
    b->heartbeat.store(mach_absolute_time());
    if (!b->ready()) return noErr;
    if (b->busy.exchange(true)) { b->fail(); return noErr; }
    struct Release { Bridge* p; ~Release() { p->busy.store(false); } } release{b};
    Lane x, y, a, c;
    unsigned frames = 0;
    if (id != b->device ||
        !lanes(input, b->format.in, b->inL, b->inR, x, y, frames) ||
        !lanes(output, b->format.out, b->outL, b->outR, a, c, frames) || a.first == c.first) {
        b->fail();
        return noErr;
    }
    bool invalid = false;
    b->framesPerCallback.store(frames, std::memory_order_relaxed);
    for (unsigned i = 0; i < frames; ) {
        unsigned n = std::min(frames - i, slice);
        for (unsigned j = 0; j < n; ++j) {
            float l = x[i + j], r = y[i + j];
            invalid |= !std::isfinite(l) || !std::isfinite(r);
            b->l[j] = std::isfinite(l) ? l : 0;
            b->r[j] = std::isfinite(r) ? r : 0;
            b->a[j] = b->b[j] = 0;
        }
        if (!b->ready()) { silence(output); return noErr; }
        b->render(b->client, b->l, b->r, b->a, b->b, n);
        for (unsigned j = 0; j < n; ++j) {
            float l = b->a[j], r = b->b[j];
            invalid |= !std::isfinite(l) || !std::isfinite(r);
            a[i + j] = std::isfinite(l) ? std::clamp(l, -1.f, 1.f) : 0;
            c[i + j] = std::isfinite(r) ? std::clamp(r, -1.f, 1.f) : 0;
        }
        i += n;
    }
    if (!b->ready()) silence(output);
    if (invalid) ++b->errors;
    return noErr;
}
} // namespace

struct Duplex::Impl {
    Bridge io;
    void* cookie = nullptr;
    AudioDeviceIOProcID proc = nullptr;
    bool running = false;
    uint64_t pollTicks = 0, checkedAt = 0;
    struct Watch { AudioObjectID id; Address address; };
    std::vector<Watch> watches;

    bool watch(AudioObjectID id, Address address) {
        if (AudioObjectAddPropertyListener(id, &address, propertyChanged, cookie) != noErr)
            return false;
        watches.push_back({id, address});
        return true;
    }
    bool observe() {
        watches.reserve(6 + io.format.in.streams.size() + io.format.out.streams.size());
        if (!watch(io.device, prop(kAudioDevicePropertyDeviceIsAlive)) ||
            !watch(io.device, prop(kAudioDevicePropertyNominalSampleRate))) return false;
        for (Scope s : {inputScope, outputScope}) {
            if (!watch(io.device, prop(kAudioDevicePropertyStreamConfiguration, s)) ||
                !watch(io.device, prop(kAudioDevicePropertyStreams, s))) return false;
            const auto& channels = (s == inputScope ? io.format.in : io.format.out);
            for (auto id : channels.streams)
                if (!watch(id, prop(kAudioStreamPropertyVirtualFormat))) return false;
        }
        return true;
    }
    bool verify() {
        const auto revision = io.revision.load();
        if (!io.format.sameDevice(io.device)) return false;
        io.checked.store(revision);
        checkedAt = mach_absolute_time();
        return true;
    }
};

Duplex::Duplex() : impl_(std::make_unique<Impl>()) {}
Duplex::~Duplex() { stop(); }

std::vector<Device> Duplex::list() {
    std::vector<Device> result;
    for (auto id : ids(kAudioObjectSystemObject, prop(kAudioHardwarePropertyDevices))) {
        Format f;
        UInt32 frames = 0;
        if (f.load(id, false) && readValue(id, prop(kAudioDevicePropertyBufferFrameSize), frames))
            result.push_back({id, deviceName(id), int(f.in.channels), int(f.out.channels), f.rate, frames});
    }
    return result;
}
bool Duplex::start(uint32_t id, int l, int r, int a, int b, Render render,
                   void* context, std::string& error) {
    return start(id, l, r, a, b, render, context, error, 0);
}
bool Duplex::start(uint32_t id, int l, int r, int a, int b, Render render,
                   void* context, std::string& error, double expectedRate) {
    stop();
    error.clear();
    auto& d = *impl_;
    auto& io = d.io;
    io.errors.store(0);
    io.framesPerCallback.store(0, std::memory_order_relaxed);
    auto fail = [&](const std::string& reason) {
        stop();
        error = reason;
        return false;
    };
    Format format;
    if (!render || id == kAudioObjectUnknown || !format.load(id, true))
        return fail("请使用在线的双向音频设备，采样率 44.1 至 96 kHz，虚拟格式为原生 32 位浮点。");
    if (expectedRate != 0 && expectedRate != format.rate)
        return fail("设备采样率已改变，请刷新设备后重新启动。");
    if (l < 0 || l >= int(format.in.channels) || r < -1 || r >= int(format.in.channels) ||
        a < 0 || b < 0 || a == b || a >= int(format.out.channels) || b >= int(format.out.channels))
        return fail("通道选择无效，请选择有效的输入和两个不同的输出。");
    io.device = id;
    io.format = std::move(format);
    io.inL = l; io.inR = r; io.outL = a; io.outR = b;
    io.render = render;
    io.client = context;
    io.revision.store(0);
    io.checked.store(0);
    mach_timebase_info_data_t clock{};
    if (mach_timebase_info(&clock) != KERN_SUCCESS || !clock.numer || !clock.denom)
        return fail("无法读取系统时钟。");
    d.pollTicks = 250000000ULL * clock.denom / clock.numer;
    d.cookie = attach(&io);
    if (!d.cookie || !d.observe()) return fail("无法监测音频设备的状态，已取消启动。");
    AudioDeviceIOProcID handle = nullptr;
    OSStatus status = AudioDeviceCreateIOProcID(id, process, d.cookie, &handle);
    if (status != noErr || !handle)
        return fail("无法注册音频回调，CoreAudio 错误 " + std::to_string(status));
    d.proc = handle;
    if (!d.verify()) return fail("设备配置已改变，请刷新设备。");
    status = AudioDeviceStart(id, d.proc);
    if (status != noErr) return fail("无法启动音频设备，CoreAudio 错误 " + std::to_string(status));
    d.running = true;
    if (!d.verify()) return fail("启动时设备配置已改变，请刷新设备。");
    io.heartbeat.store(d.checkedAt);
    io.active.store(true);
    return true;
}
void Duplex::stop() {
    auto& d = *impl_;
    if (!d.cookie) return;
    d.io.active.store(false);
    Slot& slot = slots[reinterpret_cast<uintptr_t>(d.cookie) % capacity];
    slot.target.store(nullptr);
    if (d.running && AudioDeviceStop(d.io.device, d.proc) != noErr) ++d.io.errors;
    d.running = false;
    if (d.proc && AudioDeviceDestroyIOProcID(d.io.device, d.proc) != noErr) ++d.io.errors;
    d.proc = nullptr;
    for (const auto& watch : d.watches)
        if (AudioObjectRemovePropertyListener(watch.id, &watch.address, propertyChanged, d.cookie) != noErr)
            ++d.io.errors;
    d.watches.clear();
    while (slot.pins.load()) std::this_thread::yield();
    slot.token.store(0);
    d.cookie = nullptr;
    d.io.render = nullptr;
    d.io.client = nullptr;
}
bool Duplex::healthy() const {
    auto& d = *impl_;
    if (!d.io.active) return false;
    auto then = d.io.heartbeat.load();
    auto now = mach_absolute_time();
    if (now - then > 6 * d.pollTicks ||
        ((now - d.checkedAt >= d.pollTicks || !d.io.ready()) && !d.verify()))
        d.io.fail();
    return d.io.active;
}
unsigned Duplex::callbackFrames() const { return impl_->io.framesPerCallback.load(std::memory_order_relaxed); }
unsigned Duplex::faults() const { return impl_->io.errors.load(); }

} // namespace live
