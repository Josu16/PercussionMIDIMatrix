#include "../Source/MatrixCore.h"
#include <cstdlib>
#include <iostream>
#define CHECK(x) do { if (!(x)) { std::cerr << "FAIL line " << __LINE__ << '\n'; return EXIT_FAILURE; } } while (false)
int main()
{
    // Exhaustively verify every attack velocity against signed offset,
    // boundary limits and independent enable flags. Releases stay zero.
    for (int shift=-126; shift<=126; ++shift)
        for (int v=0; v<=127; ++v)
            for (int flags=0; flags<4; ++flags) {
                const auto packed=pmm::packVelocity(shift,20,110,(flags&1)!=0,(flags&2)!=0);
                const int expected=v==0?0:std::clamp(v+((flags&1)?shift:0),
                                                     (flags&2)?20:1,(flags&2)?110:127);
                CHECK(pmm::transformVelocity(uint8_t(v),packed)==expected);
                CHECK(pmm::normalizeVelocity(packed)==packed);
                CHECK(pmm::offsetOf(packed)==shift);
            }
    for (int lo=1; lo<=127; ++lo)
        for (int hi=lo; hi<=127; ++hi)
            for (int v=1; v<=127; ++v)
                CHECK(pmm::transformVelocity(uint8_t(v),pmm::packVelocity(0,lo,hi,false,true))==std::clamp(v,lo,hi));
    const auto packed=pmm::packVelocity(-126,100,100,true,true);
    const auto combined=pmm::withVelocity(pmm::pack(90,true,0xffffffffu),packed);
    CHECK(pmm::dest(combined)==90 && pmm::blocked(combined) && pmm::groups(combined)==0xffffffffu);
    CHECK(pmm::velocitySettings(combined)==packed);
    CHECK(pmm::transformVelocity(127,packed)==100);
    CHECK(pmm::withVelocity(combined,0)==pmm::pack(90,true,0xffffffffu));
    pmm::Destinations routes=0;
    CHECK(pmm::parseDestinations("98, 33, 72",routes));
    CHECK(pmm::destinationCount(routes)==3);
    CHECK(pmm::first(routes)==98 && pmm::first(routes>>8)==33 && pmm::first(routes>>16)==72);
    for(auto bad: {"","1,","1,1","128","-1","1 2","1,,2","0,1,2,3,4,5,6,7,8"})
        CHECK(!pmm::parseDestinations(bad,routes));
    CHECK(pmm::parseDestinations("0,127,1,2,3,4,5,6",routes));
    CHECK(pmm::destinationCount(routes)==8);
    CHECK(pmm::parseDestinations("98,33,72",routes));
    pmm::Engine multi;
    auto rule=pmm::pack(98,false,0);
    CHECK(multi.noteMulti(8,76,true,rule,0,true,routes)==routes);
    CHECK(multi.noteMulti(8,76,false,rule,0,true,pmm::single(1))==routes);
    CHECK(multi.noteMulti(8,76,true,rule|pmm::Block,0,true,routes)==0);
    CHECK(multi.noteMulti(8,76,false,rule,0,true,routes)==0);
    CHECK(multi.noteMulti(8,76,true,rule,0,false,routes)==pmm::single(76));
    CHECK(multi.noteMulti(8,76,false,rule,0,true,routes)==pmm::single(76));
    CHECK(multi.noteMulti(8,76,true,rule,0,true,routes)==routes);
    CHECK(multi.noteMulti(8,62,true,pmm::pack(33,false,0),0,true)==pmm::single(33));
    CHECK(multi.noteMulti(8,76,false,rule,0,true)==pmm::append(pmm::single(98),72));
    CHECK(multi.noteMulti(8,62,false,rule,0,true)==pmm::single(33));
    CHECK(multi.noteMulti(8,76,true,pmm::pack(98,false,1),1,true,routes)==0);
    CHECK(multi.noteMulti(8,76,false,rule,0,true)==0);
    pmm::RouteGates gates=0;
    CHECK(pmm::parseGatedDestinations("110, 98@1, 76@2, 77@2",routes,gates));
    CHECK(pmm::routeGate(gates,0)==0 && pmm::routeGate(gates,1)==1 && pmm::routeGate(gates,2)==2);
    CHECK(pmm::gatedDestinations(110,routes,gates,0)==routes);
    CHECK(pmm::gatedDestinations(110,routes,gates,3)==pmm::single(110));
    CHECK(pmm::gatedDestinations(110,routes,gates,2)==pmm::append(pmm::single(110),98));
    CHECK(pmm::gatedDestinations(110,routes,gates,1)==pmm::append(pmm::append(pmm::single(110),76),77));
    CHECK(pmm::parseGatedDestinations("98@32",routes,gates));
    CHECK(pmm::gatedDestinations(110,routes,gates,0x80000000u)==pmm::single(110));
    CHECK(pmm::gatedDestinations(110,routes,gates,0)==pmm::single(98));
    for(auto bad: {"1@0","1@33","1@","1@2,1@3","128@1","1@-1","1@2,"})
        CHECK(!pmm::parseGatedDestinations(bad,routes,gates));
    CHECK(pmm::parseGatedDestinations("98,33,72",routes,gates) && gates==0);
    CHECK(pmm::gatedDestinations(76,routes,gates,0xffffffffu)==routes);
    CHECK(pmm::parseGatedDestinations("110,98@1",routes,gates));
    multi.reset();
    CHECK(multi.noteResolved(11,110,true,pmm::gatedDestinations(110,routes,gates,0))==routes);
    CHECK(multi.noteResolved(11,110,false,0)==routes);
    CHECK(multi.noteResolved(11,110,true,pmm::gatedDestinations(110,routes,gates,1))==pmm::single(110));
    CHECK(multi.noteResolved(11,110,false,0)==pmm::single(110));
    CHECK(pmm::isBlocked(pmm::pack(110,false,0x80000000u),0x80000000u));
    CHECK(!pmm::isBlocked(pmm::pack(110,false,1),0xfffffffeu));
    CHECK(pmm::isBlocked(pmm::pack(110,true,0),0));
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
    std::cout << "PASS: 2048 rules, groups, bypass, remap, collision, edits, repeated hits, overflow, velocity offsets and limits\n";
}
