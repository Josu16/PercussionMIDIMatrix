#include "../Source/FilterCore.h"
#include <cstdlib>
#include <iostream>
int main()
{
    unsigned checks = 0;
    for (unsigned ch = 1; ch <= 16; ++ch)
        for (unsigned n = 0; n < 128; ++n)
            for (unsigned v = 0; v < 128; ++v) {
                const std::uint8_t on[] = {std::uint8_t(0x90 + ch - 1),
                                            std::uint8_t(n), std::uint8_t(v)};
                const bool expected = ch == 9 && v != 0 &&
                    (n == 76 || n == 77 || n == 66 || n == 65 || n == 83 || n == 58);
                if (pmm::drop(on, 3, true) != expected ||
                    pmm::drop(on, 3, false)) return EXIT_FAILURE;
                const std::uint8_t off[] = {std::uint8_t(0x80 + ch - 1),
                                             std::uint8_t(n), std::uint8_t(v)};
                if (pmm::drop(off, 3, true)) return EXIT_FAILURE;
                ++checks;
            }
    const std::uint8_t cc[] = {0xb8, 76, 100};
    const std::uint8_t clock[] = {0xf8};
    const std::uint8_t sysex[] = {0xf0, 1, 2, 3, 0xf7};
    if (pmm::drop(cc, 3, true) || pmm::drop(clock, 1, true) ||
        pmm::drop(sysex, 5, true)) return EXIT_FAILURE;
    std::cout << "PASS: " << checks << " channel/note/velocity combinations, bypass and note-off checks, CC, clock and SysEx.\n";
}
