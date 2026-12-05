#include "MeteorShowerMotion.hpp"
#include <cassert>
#include <cmath>
#include <cstring>
#include <iostream>
#include <limits>

using namespace EnduranceMeteor;
namespace
{
GroundContact floorHit(const SpawnPlan& plan,double y=0)
{
    const auto direction=glm::normalize(glm::dvec3(plan.direction));
    const double t=(y-plan.rayOrigin.y)/direction.y;
    return {plan.rayOrigin+direction*t,{0,1,0},true};
}
const Instance& first(const Motion& motion)
{
    for(const auto& instance:motion.instances()) if(instance.id) return instance;
    assert(false); return motion.instances()[0];
}
bool close(const glm::dvec3& a,const glm::dvec3& b,double epsilon=.0001)
{ return glm::length(a-b)<epsilon; }
MotionSettings shortSettings()
{
    MotionSettings settings; settings.duration=1; settings.fadeSeconds=2;
    settings.minimumSpeed=settings.maximumSpeed=400;
    return settings;
}
}
int main()
{
    SpawnPlan plans[MaxWave],other[MaxWave]; Impact impact;
    Motion dormant;
    dormant.update(1000);
    assert(dormant.elapsed()==0 && !dormant.active() && !dormant.finished());
    assert(dormant.makePlans({},4000,plans,MaxWave)==0);
    assert(!dormant.resolvePlan(1,{{},{0,1,0},true}));
    assert(!dormant.takeImpact(impact));

    Motion a,b; const glm::vec3 direction=glm::normalize(glm::vec3(.6f,-.8f,.3f));
    a.start({},123,direction); b.start({},123,direction);
    const auto count=a.makePlans({100,200,300},5000,plans,MaxWave);
    assert(count>=2 && count<=MaxWave);
    assert(b.makePlans({100,200,300},5000,other,MaxWave)==count);
    for(std::size_t i=0;i<count;++i)
    {
        assert(plans[i].id==other[i].id && plans[i].variant==other[i].variant);
        assert(plans[i].diameter==other[i].diameter && plans[i].speed==other[i].speed);
        assert(plans[i].rayOrigin==other[i].rayOrigin && plans[i].direction==other[i].direction);
        assert(glm::dot(plans[i].direction,direction)>.99999f);
        assert(plans[i].variant<3 && plans[i].diameter>=20 && plans[i].diameter<=1000);
        assert(plans[i].rayOrigin.y>=4999.999);
        assert(a.resolvePlan(plans[i].id,floorHit(plans[i])));
        assert(!a.resolvePlan(plans[i].id,floorHit(plans[i])));
    }
    assert(a.liveCount()==count && a.pendingCount()==0);
    assert(a.makePlans({},4000,other,MaxWave)==0); // Same wave cannot be replayed.
    const auto initial=first(a);
    a.update(.5f);
    const auto moved=first(a);
    assert(glm::length(moved.position-initial.position)>100);
    assert(glm::dot(glm::normalize(moved.velocity),direction)>.99999f);
    assert(std::abs(glm::dot(initial.rotation,moved.rotation))<.99999f);
    assert(std::abs(glm::length(moved.rotation)-1)<1.e-5f);
    assert(close(moved.previousPosition,initial.position));
    assert(moved.visibility==1 && moved.airborne);

    // Missing/stale/malformed results never fabricate a flight or a ground impact.
    Motion absent; absent.start({},3,direction);
    const auto n=absent.makePlans({},5000,plans,MaxWave);
    for(std::size_t i=0;i<n;++i) assert(!absent.resolvePlan(plans[i].id,{}));
    assert(!absent.liveCount() && !absent.pendingCount());
    absent.update(10);
    assert(absent.makePlans({},5000,plans,1)==1);
    absent.update(9);
    assert(!absent.resolvePlan(plans[0].id,floorHit(plans[0])) && !absent.pendingCount());
    assert(absent.makePlans({},5000,plans,1)==1);
    auto wrong=floorHit(plans[0]); wrong.position.x+=10;
    assert(!absent.resolvePlan(plans[0].id,wrong));
    absent.update(5);
    assert(absent.makePlans({},5000,plans,1)==1);
    wrong=floorHit(plans[0]); wrong.normal={0,0,0};
    assert(!absent.resolvePlan(plans[0].id,wrong));
    assert(!absent.takeImpact(impact));

    // Hit once at the first rotated-bounds contact, penetrate on the original
    // trajectory, then stop dead at half burial (never a vertical settling lerp).
    Motion single;
    const std::array<glm::vec3,VariantCount> shapes{{{.5f,.2f,.3f},{.5f,.2f,.3f},{.5f,.2f,.3f}}};
    auto singleSettings=shortSettings(); singleSettings.duration=30;
    singleSettings.minimumDiameter=singleSettings.maximumDiameter=1000;
    single.start(singleSettings,7,direction,shapes);
    assert(single.makePlans({},5000,plans,1)==1);
    const auto hit=floorHit(plans[0]);
    assert(single.resolvePlan(plans[0].id,hit));
    const double flight=glm::length(hit.position-plans[0].rayOrigin)/plans[0].speed;
    assert(plans[0].diameter==1000 && close(first(single).position,plans[0].rayOrigin));
    const double approach=-glm::dot(glm::dvec3(direction),glm::dvec3(hit.normal));
    const double contactBound=glm::length(shapes[plans[0].variant])*plans[0].diameter/(plans[0].speed*approach);
    single.update(float(flight-contactBound-.01));
    assert(!single.takeImpact(impact) && first(single).airborne);
    bool hitOnce=false;
    for(unsigned frame=0;frame<10000 && !hitOnce;++frame)
    {
        single.update(.001f);
        assert(close(first(single).position,plans[0].rayOrigin+glm::dvec3(plans[0].direction)*
            (double(plans[0].speed)*single.elapsed()),.001));
        hitOnce=single.takeImpact(impact);
    }
    assert(hitOnce && impact.id==plans[0].id && std::abs(impact.position.y)<.001);
    assert(glm::dot(impact.position-hit.position,glm::dvec3(direction.x,0,direction.z))<0);
    assert(!single.takeImpact(impact) && !first(single).airborne);
    const auto landing=first(single);
    const auto localNormal=glm::conjugate(landing.rotation)*hit.normal;
    const float support=glm::dot(glm::abs(localNormal),shapes[plans[0].variant])*plans[0].diameter;
    assert(std::abs(landing.position.y-support)<.5); // At most one 1 ms frame of penetration.
    assert(close(impact.position+glm::dvec3(hit.normal)*double(support),landing.position,.5));
    assert(glm::length(impact.position-hit.position)>10); // Burst precedes the final centre anchor.
    assert(single.elapsed()<flight && glm::length(landing.velocity)>399.9f);
    single.update(.05f);
    assert(close(first(single).position-landing.position,glm::dvec3(landing.velocity)*.05,.001));
    assert(std::abs(glm::dot(landing.rotation,first(single).rotation))>.99999f);
    assert(!single.takeImpact(impact));
    single.update(float(flight-single.elapsed()+.001));
    assert(close(first(single).position,hit.position) && first(single).velocity==glm::vec3(0));
    single.update(.5f);
    assert(close(first(single).position,hit.position));
    assert(!single.takeImpact(impact));
    single.update(float(31-single.elapsed()));
    assert(first(single).visibility>0 && first(single).visibility<1);
    single.update(2);
    assert(single.finished() && !single.active() && !single.liveCount());

    // A tilted surface must not bend the final approach along its normal.
    Motion slope; slope.start(singleSettings,8,direction,shapes);
    slope.makePlans({},5000,plans,1);
    auto slopeHit=floorHit(plans[0]); slopeHit.normal=glm::normalize(glm::vec3(.3f,1.f,-.2f));
    assert(slope.resolvePlan(plans[0].id,slopeHit));
    const double slopeFlight=glm::length(slopeHit.position-plans[0].rayOrigin)/plans[0].speed;
    slope.update(float(slopeFlight-.05));
    assert(slope.takeImpact(impact) && !slope.takeImpact(impact));
    assert(std::abs(glm::dot(impact.position-slopeHit.position,glm::dvec3(slopeHit.normal)))<.001);
    const auto tangentDirection=glm::dvec3(direction)-glm::dvec3(slopeHit.normal)*
        glm::dot(glm::dvec3(direction),glm::dvec3(slopeHit.normal));
    assert(glm::dot(impact.position-slopeHit.position,tangentDirection)<0);
    const auto remaining=slopeHit.position-first(slope).position;
    assert(glm::dot(glm::normalize(remaining),glm::dvec3(direction))>.99999);
    assert(glm::length(first(slope).velocity)>399.9f);
    slope.update(.06f);
    assert(close(first(slope).position,slopeHit.position) && first(slope).velocity==glm::vec3(0));

    // The total motion is independent of frame subdivisions, including spin.
    Motion coarse,fine;
    coarse.start({},23,direction); fine.start({},23,direction);
    coarse.makePlans({},5000,plans,1); fine.makePlans({},5000,other,1);
    coarse.resolvePlan(plans[0].id,floorHit(plans[0]));
    fine.resolvePlan(other[0].id,floorHit(other[0]));
    coarse.update(3);
    for(int i=0;i<300;++i) fine.update(.01f);
    assert(close(first(coarse).position,first(fine).position,.01));
    assert(std::abs(glm::dot(first(coarse).rotation,first(fine).rotation))>.99999f);
    // Large steps cross the contact once rather than tunnelling through it.
    coarse.update(30);
    assert(coarse.takeImpact(impact) && !coarse.takeImpact(impact));
    assert(close(first(coarse).position,floorHit(plans[0]).position));

    // A vanished resident contact can be discarded before effects are consumed.
    Motion vanish; vanish.start({},53,direction);
    const auto vanishedCount=vanish.makePlans({},5000,plans,MaxWave);
    for(std::size_t i=0;i<vanishedCount;++i) vanish.resolvePlan(plans[i].id,floorHit(plans[i]));
    vanish.update(40);
    assert(vanish.discard(plans[0].id) && !vanish.discard(plans[0].id));
    std::size_t impacts=0;
    while(vanish.takeImpact(impact)) { assert(impact.id!=plans[0].id); ++impacts; }
    assert(impacts==vanishedCount-1);

    // Stable world-space paths at very large world offsets.
    Motion near,far; near.start({},61,direction); far.start({},61,direction);
    const glm::dvec3 origin(1.e9,1.e9,-1.e9);
    near.makePlans({},5000,plans,1); far.makePlans(origin,origin.y+5000,other,1);
    assert(close(plans[0].rayOrigin,other[0].rayOrigin-origin,.00001));
    near.resolvePlan(plans[0].id,floorHit(plans[0]));
    far.resolvePlan(other[0].id,floorHit(other[0],origin.y));
    near.update(2); far.update(2);
    assert(close(first(near).position,first(far).position-origin,.0001));

    // Bounded live storage, even when authoring an excessively dense long shower.
    Motion crowded; MotionSettings dense; dense.duration=600; dense.waveInterval=.3f;
    crowded.start(dense,77,direction);
    for(int wave=0;wave<300;++wave)
    {
        const auto created=crowded.makePlans({},5000,plans,MaxWave);
        for(std::size_t i=0;i<created;++i) crowded.resolvePlan(plans[i].id,floorHit(plans[i]));
        crowded.update(.31f);
        while(crowded.takeImpact(impact)) {}
        assert(crowded.liveCount()+crowded.pendingCount()<=MaxMeteors);
    }
    assert(crowded.liveCount()==MaxMeteors && !crowded.pendingCount());

    // NaN/Inf sanitation must also work in Release -ffast-math builds.
    Motion invalid; MotionSettings bad;
    bad.duration=std::numeric_limits<float>::quiet_NaN();
    bad.minimumDiameter=std::numeric_limits<float>::infinity();
    bad.maximumDiameter=-100; bad.waveInterval=-1;
    invalid.start(bad,0,{0,0,0});
    assert(invalid.settings().duration==90 && invalid.settings().waveInterval==.3f);
    assert(invalid.direction()==glm::vec3(0,-1,0));
    invalid.update(std::numeric_limits<float>::quiet_NaN());
    invalid.update(std::numeric_limits<float>::infinity());
    invalid.update(-1);
    assert(invalid.elapsed()==0);
    assert(invalid.makePlans({std::numeric_limits<double>::quiet_NaN(),0,0},0,plans,1)==0);
    invalid.clear(); assert(!invalid.active() && !invalid.liveCount() && !invalid.pendingCount());
    std::cout << "meteor motion: deterministic waves, spin, first-contact impacts, straight penetration/stop, half burial, lifecycle and bounds passed\n";
}
