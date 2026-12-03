#include "WorldEventScheduler.hpp"
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace
{
void require(bool ok, const char* message) { if (!ok) throw std::runtime_error(message); }
using namespace EnduranceEvents;
Weights colossusOnly() { return {{0, 1, 0}}; }
void due(Scheduler& s) { s.update(float(s.remaining()) + .001f); }
void run()
{
    Scheduler first, second;
    require(first.remaining() >= 240 && first.remaining() <= 360, "Default interval outside four-six minutes");
    const auto enabled = colossusOnly();
    double initial = first.remaining();
    require(first.takeDue(enabled) == Kind::None, "Event spawned at scene start");
    first.update(float(initial) * .5f);
    require(first.takeDue(enabled) == Kind::None, "Event spawned before deadline");
    due(first);
    require(first.takeDue({}) == Kind::None && first.active() == Kind::None, "Empty pool generated an event");
    require(first.remaining() == 0, "Empty pool silently rerolled the deadline");
    require(first.takeDue(enabled) == Kind::StoneColossus, "Due supported event missing");
    require(first.remaining() >= 240 && first.remaining() <= 360, "Selection failed to reset deadline");
    for (unsigned i = 0; i < 10; ++i) first.update(3600);
    require(first.takeDue(enabled) == Kind::None, "Active event allowed another actor");
    first.finish();
    require(first.takeDue(enabled) == Kind::StoneColossus, "Deferred due event was lost");
    first.finish();
    require(first.takeDue(enabled) == Kind::None, "Overdue intervals accumulated a catch-up burst");

    first.reset({}); second.reset({});
    for (unsigned i = 0; i < 1000; ++i)
    {
        require(first.remaining() == second.remaining(), "Seed replay differs");
        due(first); due(second);
        require(first.takeDue(enabled) == Kind::StoneColossus && second.takeDue(enabled) == Kind::StoneColossus,
            "Disabled future event was selected");
        first.finish(); second.finish();
    }
    first.reset({240,360,123}); second.reset({240,360,321});
    require(first.remaining() != second.remaining(), "Distinct seeds produced identical first interval");

    const double before = first.remaining();
    first.update(-100); first.update(std::numeric_limits<float>::quiet_NaN());
    first.update(std::numeric_limits<float>::infinity());
    require(first.remaining() == before, "Invalid elapsed time changed schedule");
    require(!first.force(Kind::LunarMeteorShower, enabled) && first.remaining() == before,
        "Debug enabled an unavailable future event");
    require(!first.force(Kind::None, enabled) && !first.force(Kind::Count, enabled), "Invalid force accepted");
    require(first.force(Kind::StoneColossus, enabled) && first.active() == Kind::StoneColossus,
        "Debug force did not bypass timer");
    require(first.force(Kind::StoneColossus, enabled), "Explicit debug replacement failed");
    first.update(3600); first.finish(true);
    require(first.active() == Kind::None && first.remaining() >= 240 && first.remaining() <= 360,
        "Failure/cancellation did not start a cooldown");
    require(first.takeDue(enabled) == Kind::None, "Failure caused immediate retry");

    first.reset({360,240,0});
    require(first.remaining() >= 240 && first.remaining() <= 360, "Reversed bounds or seed zero broke reset");
    first.reset({-1,0,9}); require(first.remaining() == 1, "Invalid low bounds not clamped");
    first.reset({std::numeric_limits<float>::quiet_NaN(),std::numeric_limits<float>::infinity(),9});
    require(first.remaining() >= 240 && first.remaining() <= 360, "Nonfinite bounds not sanitized");
    due(first);
    Weights invalid{{100, std::numeric_limits<float>::quiet_NaN(), -2}};
    require(first.takeDue(invalid) == Kind::None, "None/nonfinite/negative weights became eligible");
    Weights both{{0,1,1}};
    unsigned seen[3]{};
    for (unsigned i=0;i<1000;++i)
    {
        due(first); const Kind k=first.takeDue(both);
        require(k==Kind::StoneColossus || k==Kind::LunarMeteorShower,"Weighted selection failed");
        ++seen[static_cast<unsigned>(k)]; first.finish();
    }
    require(seen[1]>300 && seen[2]>300,"Weighted selection starved an eligible event");

    first.reset({300,300,17}); second.reset({300,300,17});
    for(unsigned i=0;i<300;++i) first.update(1);
    second.update(300);
    require(first.takeDue(enabled)==second.takeDue(enabled) && first.remaining()==second.remaining(),
        "Scheduling depends on update cadence");
    std::cout << "PASS event cadence: bounded seeded intervals, eligibility, one reservation, no catch-up burst, debug and retry cooldown\n";
}
}
int main()
{
    try { run(); return 0; }
    catch(const std::exception& e) { std::cerr << "FAIL event scheduler: " << e.what() << '\n';return 1; }
}
