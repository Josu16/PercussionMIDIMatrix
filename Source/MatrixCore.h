#pragma once
#include <array>
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <limits>

namespace pmm {
constexpr unsigned Channels = 16, Notes = 128, Slots = 32, Runs = 8;
constexpr unsigned Block = 1u << 7;
constexpr unsigned Suppressed = 128;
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
    std::atomic<uint32_t> muted{0};
    Rules() noexcept { defaults(); }
    void defaults() noexcept {
        for (unsigned ch = 0; ch < Channels; ++ch)
            for (unsigned n = 0; n < Notes; ++n)
                data[index(ch,n)].store(pack(n, ch == 8 && excluded(n), 0), std::memory_order_relaxed);
    }
    uint64_t get(unsigned ch, unsigned n) const noexcept {
        return data[index(ch,n)].load(std::memory_order_relaxed);
    }
    void set(unsigned ch, unsigned n, uint64_t r) noexcept {
        data[index(ch,n)].store(r, std::memory_order_relaxed);
    }
};

struct Decision {
    bool send = true;
    uint8_t note = 0;
};

// Audio-thread-owned FIFO of runs of identical destinations per input note.
// Repeated drum hits with the same destination use just one run.
// Suppressed attacks are tracked too, so their releases cannot kill another hit.
struct Run { uint32_t count = 0; uint8_t target = 0; };
struct History {
    std::array<Run,Runs> run{};
    uint32_t excess = 0;
    uint8_t head = 0, size = 0;
    bool push(unsigned target) noexcept {
        if (excess != 0) {
            if (excess != std::numeric_limits<uint32_t>::max()) ++excess;
            return false;
        }
        if (size != 0) {
            auto& last = run[(head + size - 1) % Runs];
            if (last.target == target && last.count != std::numeric_limits<uint32_t>::max()) {
                ++last.count; return true;
            }
        }
        if (size == Runs) { excess = 1; return false; }
        run[(head + size) % Runs] = {1, uint8_t(target)};
        ++size; return true;
    }
    int pop() noexcept {
        if (size != 0) {
            auto& first = run[head];
            const int target = first.target;
            if (--first.count == 0) { head = uint8_t((head + 1) % Runs); --size; }
            return target;
        }
        if (excess != 0) { --excess; return Suppressed; }
        return -1;
    }
};

class Engine {
public:
    Decision note(unsigned ch, unsigned n, bool attack, uint64_t rule,
                  uint32_t muted, bool enabled) noexcept {
        auto& h = histories[index(ch,n)];
        if (attack) {
            const unsigned target = enabled && (blocked(rule) || (groups(rule) & muted))
                                      ? Suppressed : enabled ? dest(rule) : n;
            if (!h.push(target) || target == Suppressed) return {false, uint8_t(n)};
            ++active[index(ch,target)];
            return {true, uint8_t(target)};
        }
        const int old = h.pop();
        if (old == int(Suppressed)) return {false, uint8_t(n)};
        if (old < 0) {
            // Unmatched releases retain original pitch unless they could
            // interfere with another source mapped to that pitch.
            return {active[index(ch,n)] == 0, uint8_t(n)};
        }
        auto& count = active[index(ch,unsigned(old))];
        if (count != 0) --count;
        // MIDI 1.0 has no voice ID. Keep a converged destination held until
        // the last outstanding attack releases. Every attack still passes.
        return {count == 0, uint8_t(old)};
    }
    void resetChannel(unsigned ch) noexcept {
        for (unsigned n = 0; n < Notes; ++n) {
            histories[index(ch,n)] = History{};
            active[index(ch,n)] = 0;
        }
    }
    void reset() noexcept {
        for (unsigned ch = 0; ch < Channels; ++ch) resetChannel(ch);
    }
private:
    std::array<History,Channels * Notes> histories{};
    std::array<uint64_t,Channels * Notes> active{};
};
}
