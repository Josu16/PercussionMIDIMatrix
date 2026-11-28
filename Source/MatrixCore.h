#pragma once
#include <array>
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
