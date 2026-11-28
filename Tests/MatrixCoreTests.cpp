#include "../Source/MatrixCore.h"
#include <cstdlib>
#include <iostream>
#define CHECK(x) do { if (!(x)) { std::cerr << "FAIL line " << __LINE__ << '\n'; return EXIT_FAILURE; } } while (false)
int main()
{
    pmm::Rules r;
    pmm::Engine e;
    for (unsigned ch=0; ch<16; ++ch)
        for (unsigned n=0; n<128; ++n) {
            CHECK(pmm::dest(r.get(ch,n)) == n);
            const bool allowed = !(ch==8 && pmm::excluded(n));
            CHECK(e.note(ch,n,true,r.get(ch,n),0,true).send == allowed);
            CHECK(e.note(ch,n,false,r.get(ch,n),0,true).send == allowed);
        }
    const auto a=pmm::pack(90,false,1), b=pmm::pack(90,false,2);
    CHECK(!e.note(8,81,true,a,1,true).send);
    CHECK(!e.note(8,81,false,a,0,true).send);
    CHECK(e.note(8,81,true,a,0,true).note == 90);
    CHECK(e.note(8,82,true,b,0,true).note == 90);
    CHECK(!e.note(8,81,false,pmm::pack(37,false,0),0,false).send);
    auto d=e.note(8,82,false,b,2,true);
    CHECK(d.send && d.note==90);
    CHECK(e.note(8,36,true,pmm::pack(37,false,0),0,true).note==37);
    d=e.note(8,36,false,pmm::pack(38,false,0),0,true);
    CHECK(d.send && d.note==37);
    CHECK(e.note(8,36,true,pmm::pack(37,true,0),0,false).note==36);
    CHECK(e.note(8,36,false,pmm::pack(37,true,0),0,true).note==36);
    CHECK(!e.note(8,36,true,pmm::pack(36,false,3),2,true).send);
    CHECK(!e.note(8,36,false,pmm::pack(36,false,3),0,true).send);
    e.reset();
    for (unsigned i=0; i<pmm::Runs; ++i)
        CHECK(e.note(0,1,true,pmm::pack(i,false,0),0,true).send);
    CHECK(!e.note(0,1,true,pmm::pack(20,false,0),0,true).send);
    for (unsigned i=0; i<pmm::Runs; ++i) {
        d=e.note(0,1,false,0,0,true);
        CHECK(d.send && d.note==i);
    }
    CHECK(!e.note(0,1,false,0,0,true).send);
    for (unsigned i=0; i<1000; ++i)
        CHECK(e.note(0,1,true,pmm::pack(42,false,0),0,true).send);
    for (unsigned i=0; i<999; ++i)
        CHECK(!e.note(0,1,false,0,0,true).send);
    d=e.note(0,1,false,0,0,true);
    CHECK(d.send && d.note==42);
    e.resetChannel(0);
    CHECK(e.note(0,1,false,0,0,true).send);
    std::cout << "PASS: 2048 rules, groups, bypass, remap, collision, edits, repeated hits and overflow\n";
}
