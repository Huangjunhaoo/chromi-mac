#pragma once
#include <AudioToolbox/AudioToolbox.h>
#include "../Standalone/rack.hpp"
#include <type_traits>
namespace study {
// Globals on element 0. Data crossing the component boundary owns no pointers,
// except kBankData, whose CFDataRef follows the ClassInfo ownership rules.
constexpr UInt32 kPanel=64501,kCommand=64502,kBankData=64503;
constexpr int kRename=190,kRecallLegacy=191,kFollow=181,kProgram=180;
constexpr int kOrder=live::OrderChange,kTrails=live::Trails,kTempo=live::Speed,kMask=live::Mask;
constexpr int kChannel=live::Channel;
struct Snapshot {
    live::Display view{};
    char names[chroma::programCount][241]{};
    double rate=48000;
    float peakIn=0,peakOut=0;
    bool follow=false,midi=false;
    unsigned epoch=1,renderSerial=0;
    std::uint64_t globalSlots[2]{},legacySlots[2]{};
    bool libraryUnavailable=false;
    bool isGlobal(int i)const noexcept{
        return i>=0&&i<chroma::programCount&&(globalSlots[i/64]&(std::uint64_t(1)<<(i%64)));
    }
    bool isLegacy(int i)const noexcept{
        return i>=0&&i<chroma::programCount&&(legacySlots[i/64]&(std::uint64_t(1)<<(i%64)));
    }
    unsigned editRevision=1; // Stores and name-only edits within the same bank.
};
struct Command {
    live::Event event{}; // Raw standalone CC or live::Control, kRename or kFollow
    char name[241]{}; // UTF-8, used only with Store and kRename
    unsigned expectedEpoch=0,expectedRecall=0,expectedEditRevision=0;
    int expectedFocus=-2;
    // A modal editor captures the original selection before waiting for input.
    // An epoch of zero leaves immediate, non-modal commands unguarded.
    void guard(const Snapshot& opened) noexcept {
        expectedEpoch=opened.epoch;
        expectedRecall=opened.view.recallRevision;
        expectedFocus=opened.view.focus;
        expectedEditRevision=opened.editRevision;
    }
};
static_assert(std::is_trivially_copyable_v<Snapshot>);
static_assert(std::is_trivially_copyable_v<Command>);
// Host parameter IDs: 16..19 effect index 0..4, 64..79 raw knobs, 84 style 0..2,
// 83 capture PRE, 91 master, 103..106 power, kTrails and kFollow all 0/1,
// kOrder 0..23, kMask 0..14, kTempo 0 (free) or 20..400, kChannel 0..16,
// kProgram 0..127.
}
