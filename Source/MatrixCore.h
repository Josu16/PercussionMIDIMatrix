#pragma once
#include <array>
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <limits>

namespace pmm {
constexpr unsigned Channels = 16, Notes = 128, Slots = 32, Runs = 8;
constexpr unsigned Block = 1u << 7;
constexpr unsigned MaxDestinations = 8;
constexpr unsigned index(unsigned ch, unsigned note) noexcept { return ch * Notes + note; }
constexpr uint64_t pack(unsigned dest, bool blocked, uint32_t groups) noexcept {
    return uint64_t(dest) | (blocked ? Block : 0u) | (uint64_t(groups) << 8);
}
constexpr unsigned dest(uint64_t r) noexcept { return unsigned(r & 127u); }
constexpr bool blocked(uint64_t r) noexcept { return (r & Block) != 0; }
constexpr uint32_t groups(uint64_t r) noexcept { return uint32_t(r >> 8); }
// Low 40 bits retain the v0.4 rule format. Upper 24 bits store velocity settings.
// A zero upper word is neutral and incurs no velocity calculation.
constexpr uint64_t BaseMask = (uint64_t(1) << 40) - 1;
constexpr uint32_t OffsetEnabled = 1u << 22, LimitEnabled = 1u << 23;
constexpr uint32_t velocitySettings(uint64_t r) noexcept { return uint32_t(r >> 40); }
constexpr uint64_t withVelocity(uint64_t r, uint32_t v) noexcept {
    return (r & BaseMask) | (uint64_t(v & 0xffffffu) << 40);
}
constexpr uint32_t packVelocity(int offset, int lo, int hi, bool offsetOn, bool limitOn) noexcept {
    offset = std::clamp(offset, -126, 126);
    lo = std::clamp(lo, 1, 127);
    hi = std::clamp(hi, lo, 127);
    return uint32_t(offset < 0 ? offset + 256 : offset)
         | (uint32_t(lo - 1) << 8) | (uint32_t(127 - hi) << 15)
         | (offsetOn ? OffsetEnabled : 0u) | (limitOn ? LimitEnabled : 0u);
}
constexpr int offsetOf(uint32_t v) noexcept {
    const int x = int(v & 255u);
    return x >= 128 ? x - 256 : x;
}
constexpr int minOf(uint32_t v) noexcept { return int((v >> 8) & 127u) + 1; }
constexpr int maxOf(uint32_t v) noexcept { return 127 - int((v >> 15) & 127u); }
constexpr uint32_t normalizeVelocity(uint32_t v) noexcept {
    return packVelocity(offsetOf(v), minOf(v), maxOf(v),
                        (v & OffsetEnabled) != 0, (v & LimitEnabled) != 0);
}
constexpr uint8_t transformVelocity(uint8_t input, uint32_t v) noexcept {
    if (input == 0 || (v & (OffsetEnabled | LimitEnabled)) == 0) return input;
    const int adjusted = int(input) + ((v & OffsetEnabled) ? offsetOf(v) : 0);
    const int lo = (v & LimitEnabled) ? minOf(v) : 1;
    const int hi = (v & LimitEnabled) ? maxOf(v) : 127;
    return uint8_t(std::clamp(adjusted, lo, hi));
}
constexpr bool excluded(unsigned n) noexcept {
    return n == 76 || n == 77 || n == 66 || n == 65 || n == 83 || n == 58;
}
static_assert(std::atomic<uint64_t>::is_always_lock_free, "Native lock-free 64-bit atomics required");
static_assert(std::atomic<uint32_t>::is_always_lock_free, "Native lock-free 32-bit atomics required");

struct Rules {
    std::array<std::atomic<uint64_t>, Channels * Notes> data{};
    std::atomic<uint32_t> muted{0}, remapMuted{0};
    std::array<std::atomic<uint64_t>,Channels*Notes> routeGates{};
    std::array<std::atomic<uint64_t>,Channels*Notes> mappings{};
    Rules() noexcept { defaults(); }
    void defaults() noexcept {
        for (unsigned ch = 0; ch < Channels; ++ch)
            for (unsigned n = 0; n < Notes; ++n)
                { data[index(ch,n)].store(pack(n, ch == 8 && excluded(n), 0), std::memory_order_relaxed);
                  mappings[index(ch,n)].store(0,std::memory_order_relaxed);
                  routeGates[index(ch,n)].store(0,std::memory_order_relaxed); }
    }
    uint64_t get(unsigned ch, unsigned n) const noexcept {
        return data[index(ch,n)].load(std::memory_order_relaxed);
    }
    void set(unsigned ch, unsigned n, uint64_t r) noexcept {
        data[index(ch,n)].store(r, std::memory_order_relaxed);
    }
};

// A destination list is eight bytes, each pitch encoded as pitch+1.
// Zero denotes the end (or a suppressed attack). No allocation.
using Destinations = uint64_t;
constexpr Destinations single(unsigned n) noexcept { return Destinations(n+1); }
constexpr unsigned first(Destinations d) noexcept { return unsigned(d & 255u)-1u; }
constexpr bool contains(Destinations d,unsigned n) noexcept {
    for (;d;d>>=8) if (first(d)==n) return true;
    return false;
}
constexpr unsigned destinationCount(Destinations d) noexcept {
    unsigned count=0; for (;d;d>>=8) ++count; return count;
}
constexpr Destinations append(Destinations d,unsigned n) noexcept {
    if(n>=Notes || contains(d,n)) return d;
    const auto count=destinationCount(d);
    return count<MaxDestinations ? d | (single(n)<<(count*8)) : d;
}
// Accept one to eight comma-separated pitches; reject duplicates,
// malformed values, empty fields and values outside MIDI range.
inline bool parseDestinations(const char* p,Destinations& result) noexcept {
    if(!p) return false;
    Destinations d=0;
    auto space=[](char c){return c==' ' || c=='\t' || c=='\r' || c=='\n';};
    for (;;) {
        while(space(*p)) ++p;
        if(*p<'0' || *p>'9') return false;
        unsigned n=0;
        do { n=n*10+unsigned(*p-'0'); if(n>=Notes) return false; ++p; }
        while(*p>='0' && *p<='9');
        if(contains(d,n) || destinationCount(d)>=MaxDestinations) return false;
        d=append(d,n);
        while(space(*p)) ++p;
        if(*p==0) { result=d; return true; }
        if(*p++!=',') return false;
    }
}
// Each destination has a 6-bit gate: 0 = unconditional, 1..32 = remap group.
// The list and gate word are configuration edits (transport stopped); live
// automation changes only the atomic remapMuted mask, once per parameter change.
using RouteGates = uint64_t;
constexpr unsigned routeGate(RouteGates g,unsigned i) noexcept {
    return unsigned((g>>(6*i))&63u);
}
inline bool parseGatedDestinations(const char* p,Destinations& result,RouteGates& gates) noexcept {
    if(!p) return false;
    Destinations d=0; RouteGates g=0; unsigned i=0;
    auto space=[](char c){return c==' ' || c=='\t' || c=='\r' || c=='\n';};
    auto number=[&](unsigned limit,unsigned& n){
        if(*p<'0' || *p>'9') return false;
        n=0;
        do {n=n*10+unsigned(*p-'0'); if(n>limit) return false; ++p;}
        while(*p>='0' && *p<='9');
        return true;
    };
    for(;;) {
        while(space(*p)) ++p;
        unsigned n=0,group=0;
        if(!number(127,n) || i>=MaxDestinations || contains(d,n)) return false;
        while(space(*p)) ++p;
        if(*p=='@') {
            ++p; while(space(*p)) ++p;
            if(!number(Slots,group) || group==0) return false;
            while(space(*p)) ++p;
        }
        d=append(d,n); g|=RouteGates(group)<<(6*i); ++i;
        if(*p==0) {result=d; gates=g; return true;}
        if(*p++!=',') return false;
    }
}
constexpr Destinations gatedDestinations(unsigned source,Destinations d,RouteGates g,uint32_t disabled) noexcept {
    if(!g || !disabled) return d;
    Destinations out=0; unsigned shift=0;
    for(;d;d>>=8,g>>=6) {
        const unsigned group=unsigned(g&63u);
        if(group==0 || (group<=Slots && !(disabled&(uint32_t(1)<<(group-1))))) {
            out|=(d&255u)<<shift; shift+=8;
        }
    }
    // Full replacement switched off: revert to the original input.
    return out?out:single(source);
}
constexpr bool isBlocked(uint64_t rule,uint32_t muted) noexcept {
    return blocked(rule) || (groups(rule)&muted)!=0;
}
struct Decision { bool send=true; uint8_t note=0; };
struct Run { Destinations targets=0; uint32_t count=0; };
struct History {
    std::array<Run,Runs> run{};
    uint32_t excess=0;
    uint8_t head=0,size=0;
    bool push(Destinations targets) noexcept {
        if(excess!=0) {
            if(excess!=std::numeric_limits<uint32_t>::max()) ++excess;
            return false;
        }
        if(size!=0) {
            auto& last=run[(head+size-1)%Runs];
            if(last.targets==targets && last.count!=std::numeric_limits<uint32_t>::max()) {
                ++last.count; return true;
            }
        }
        if(size==Runs) {excess=1;return false;}
        run[(head+size)%Runs]={targets,1};
        ++size; return true;
    }
    bool pop(Destinations& targets) noexcept {
        if(size!=0) {
            auto& entry=run[head]; targets=entry.targets;
            if(--entry.count==0) {head=uint8_t((head+1)%Runs);--size;}
            return true;
        }
        if(excess!=0) {--excess;targets=0;return true;}
        return false;
    }
};

class Engine {
public:
    Destinations noteMulti(unsigned ch,unsigned n,bool attack,uint64_t rule,
                           uint32_t muted,bool enabled,Destinations mapping=0) noexcept {
        const auto targets=attack
            ? (enabled && isBlocked(rule,muted)
                ? Destinations(0) : !enabled ? single(n) : mapping ? mapping : single(dest(rule)))
            : Destinations(0);
        return noteResolved(ch,n,attack,targets);
    }
    Destinations noteResolved(unsigned ch,unsigned n,bool attack,Destinations targets) noexcept {
        auto& h=histories[index(ch,n)];
        if(attack) {
            if(!h.push(targets)) return 0;
            for(auto d=targets;d;d>>=8) ++active[index(ch,first(d))];
            return targets;
        }
        Destinations old=0;
        if(!h.pop(old)) return active[index(ch,n)]==0 ? single(n) : 0;
        Destinations out=0;
        unsigned shift=0;
        for(auto d=old;d;d>>=8) {
            const auto pitch=first(d);
            auto& count=active[index(ch,pitch)];
            if(count!=0) --count;
            if(count==0) {out|=single(pitch)<<shift;shift+=8;}
        }
        return out;
    }
    // Compatibility adapter for the original single-destination tests.
    Decision note(unsigned ch,unsigned n,bool attack,uint64_t rule,uint32_t muted,bool enabled) noexcept {
        const auto d=noteMulti(ch,n,attack,rule,muted,enabled);
        return {d!=0,uint8_t(d?first(d):n)};
    }
    void resetChannel(unsigned ch) noexcept {
        for(unsigned n=0;n<Notes;++n) {
            histories[index(ch,n)]=History{};
            active[index(ch,n)]=0;
        }
    }
    void reset() noexcept {
        for(unsigned ch=0;ch<Channels;++ch) resetChannel(ch);
    }
private:
    std::array<History,Channels*Notes> histories{};
    std::array<uint64_t,Channels*Notes> active{};
};
}
