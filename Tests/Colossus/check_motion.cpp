#define GLM_ENABLE_EXPERIMENTAL
#include "StoneColossusMotion.hpp"
#include <glm/gtc/matrix_transform.hpp>
#include <chrono>
#include <cmath>
#include <iostream>
#include <stdexcept>

#ifdef COLOSSUS_ACTUAL_RIG_FIXTURE
#include "actual_rig_fixture.hpp"
#endif

namespace
{
using namespace EnduranceColossus;
void require(bool ok,const char* why) { if(!ok) throw std::runtime_error(why); }
Colossus rig()
{
    Colossus a;
    const auto layout=makeLayout(a.params);
    std::array<glm::vec3,20> points{};
    points[1]={0,.65f,0};
    for(std::size_t i=0;i<LegCount;++i)
    { points[2+i*3]=layout.legs[i].hip; points[3+i*3]=layout.legs[i].knee; points[4+i*3]=layout.legs[i].ankle; }
    for(unsigned i=0;i<20;++i)
    {
        points[i]*=.5543483f; // Actual baked mesh normalizes this layout to 1 m high.
    }
    for(unsigned i=0;i<20;++i)
    {
        Bone b; b.name="joint"+std::to_string(i);
        b.parent=i==0?-1:i==1?0:(i-2)%3==0?1:int(i-1);
        b.restLocal=glm::translate(glm::mat4(1),points[i]-(b.parent<0?glm::vec3(0):points[b.parent]));
        b.inverseBind=glm::translate(glm::mat4(1),-points[i]); a.bones.push_back(b);
    }
    for(std::size_t i=0;i<LegCount;++i)
    { a.legs[i].joints={{std::uint16_t(2+i*3),std::uint16_t(3+i*3),std::uint16_t(4+i*3)}};
      a.legs[i].pole=layout.legs[i].pole*.5543483f; a.legs[i].footOffset=(layout.legs[i].sole-layout.legs[i].ankle)*.5543483f; }
    return a;
}
GroundContact ground(glm::dvec3 p,glm::dvec3 origin=glm::dvec3(0),double a=0,double b=0)
{ p.y=origin.y+(p.x-origin.x)*a+(p.z-origin.z)*b;
  return {p,glm::normalize(glm::vec3(float(-a),1,float(-b))),true}; }
Motion setup(const Colossus& asset,const glm::dvec3& origin=glm::dvec3(0),double slopeX=0,double slopeZ=0,
    const MotionSettings& settings=MotionSettings{})
{
    std::array<glm::dvec3,LegCount> probes;
    require(bindFootLocations(asset,origin,0,1000,probes,settings.footSpread),"Bind foot probes failed.");
    std::array<GroundContact,LegCount> contacts;
    for(std::size_t i=0;i<LegCount;++i) contacts[i]=ground(probes[i],origin,slopeX,slopeZ);
    Motion motion; std::string error;
    require(motion.initialize(asset,origin,0,1000,contacts,settings,error),error.c_str());
    return motion;
}
void feetMatch(const Colossus& a,const Motion& m)
{
    for(std::size_t i=0;i<LegCount;++i)
    {
        const auto local=m.pose().global[a.legs[i].joints[2]]*glm::vec4(a.legs[i].footOffset,1);
        const glm::dvec3 world=m.position()+glm::dvec3(m.rotation()*glm::vec3(local))*double(m.scale());
        require(glm::length(world-m.feet()[i].sole)<.003,"Rendered foot departed its world anchor.");
        const auto j=a.legs[i].joints;
        for(unsigned n=0;n<2;++n)
        {
            const float length=glm::length(glm::vec3(m.pose().global[j[n+1]][3]-m.pose().global[j[n]][3]));
            const float rest=glm::length(glm::vec3(a.bones[j[n+1]].restLocal[3]));
            if (std::abs(length-rest)>=1e-5) std::cerr<<"leg "<<i<<" segment "<<n<<" length="<<length<<" rest="<<rest<<" delta="<<length-rest<<"\n";
            require(std::abs(length-rest)<1e-5,"IK stretched a stone leg.");
        }
        const auto up=m.rotation()*glm::vec3(m.pose().global[j[2]][1]);
        require(glm::dot(glm::normalize(up),glm::vec3(0,1,0))>.99999f,"Foot follows body tilt rather than world floor.");
    }
}
void compactStance(const Colossus& a)
{
    MotionSettings previous; previous.bodyCrouch=60; previous.footSpread=1;
    const auto old=setup(a,glm::dvec3(0),0,0,previous),current=setup(a);
    require(current.position().y>old.position().y+39.99,
        "The revised stance did not raise the body out of its deep crouch.");
    for(std::size_t i=0;i<LegCount;++i)
    {
        const auto radius=[](glm::dvec3 p) { return glm::length(glm::dvec2(p.x,p.z)); };
        require(std::abs(radius(current.feet()[i].anchor)/radius(old.feet()[i].anchor)-.9)<1e-6,
            "Initial support probes did not move inward with the configured stance.");
        const auto knee=a.legs[i].joints[1];
        require(radius(glm::dvec3(current.pose().global[knee][3]))<
                radius(glm::dvec3(old.pose().global[knee][3])),
            "The raised stance still pushes the knees farther outward.");
    }
    feetMatch(a,current);

    // Spawn supports and walking homes must agree for non-default authoring too.
    // Otherwise an idle colossus immediately requests steps to a different ring.
    MotionSettings custom; custom.footSpread=.94f;
    auto alternate=setup(a,glm::dvec3(0),0,0,custom);
    StepPlan p;
    require(!alternate.makeStepPlan(p),"Spawn and walking stance radii disagree.");
    for(unsigned frame=0;frame<9000;++frame)
    {
        if(frame%30==0 && alternate.makeStepPlan(p))
            require(alternate.acceptStepPlan(p.id,ground(p.probe)),"Adjusted stance cannot keep walking.");
        alternate.update(1.0f/60,true);
        FootImpact impact; while(alternate.takeImpact(impact)) {}
    }
    require(alternate.position().z>450,"Adjusted stance stalled instead of preserving gait reach.");
    feetMatch(a,alternate);
}
void planningAndPause()
{
    const auto a=rig(); auto m=setup(a); const auto initial=m.feet();
    for(unsigned n=0;n<300;++n) { m.update(1.0f/60,true); feetMatch(a,m); }
    for(unsigned i=0;i<6;++i) require(m.feet()[i].anchor==initial[i].anchor,"Planted foot slid.");
    StepPlan p;
    for(unsigned n=0;n<6000 && !m.makeStepPlan(p);++n) m.update(1.0f/60,true);
    require(p.id!=0,"No step ever requested.");
    const auto before=m.position();
    require(!m.acceptStepPlan(p.id+1,ground(p.probe)),"Stale query accepted.");
    for(unsigned n=0;n<100;++n) m.update(1.0f/60,true);
    require(m.position()==before,"Body moved while required target was pending.");
    require(!m.acceptStepPlan(p.id,GroundContact{}),"Unloaded chunk treated as ground.");
    for(unsigned n=0;n<100;++n) m.update(1.0f/60,true);
    require(m.position()==before && m.blocked(),"Missing next ground did not stop movement.");
    require(m.makeStepPlan(p),"Failed query cannot be retried.");
    require(m.acceptStepPlan(p.id,ground(p.probe)),"Valid retry failed.");
    for(unsigned n=0;n<100;++n) m.update(1.0f/60,true);
    const auto pausePosition=m.position(); const auto pauseFeet=m.feet();
    for(unsigned n=0;n<100;++n) m.update(1.0f/60,false);
    require(m.position()==pausePosition,"Unloaded current support did not freeze body.");
    for(unsigned i=0;i<6;++i) require(m.feet()[i].sole==pauseFeet[i].sole,"Unloaded swing was not frozen.");
    unsigned impacts=0;
    for(unsigned n=0;n<600;++n)
    {
        m.update(1.0f/60,true); feetMatch(a,m);
        FootImpact e;
        while(m.takeImpact(e))
        { ++impacts; require(std::abs(e.position.y)<1e-8,"Impact was emitted underground."); }
    }
    require(impacts==1,"Foot plant was skipped or emitted repeatedly.");
    require(std::abs(m.feet()[p.leg].anchor.y+20)<1e-8,"Foot embedding isn't 20 world metres.");
}
void changingTerrainAndArc()
{
    const auto a=rig(); auto motion=setup(a,glm::dvec3(0),.04,.025);
    unsigned impacts=0;
    for(unsigned frame=0;frame<9000;++frame)
    {
        StepPlan p;
        if(frame%30==0 && motion.makeStepPlan(p))
            require(motion.acceptStepPlan(p.id,ground(p.probe,glm::dvec3(0),.04,.025)),
                "Changing heights blocked a gentle traversable slope.");
        motion.update(1.0f/60,true);
        FootImpact e; while(motion.takeImpact(e)) ++impacts;
        if(frame%100==0) feetMatch(a,motion);
    }
    require(impacts>10 && motion.position().z>300,"Slope gait stalled.");

    // Deliberately extreme lift on a small version of the same rig. The plan
    // must reduce the arc before launch rather than get stuck at its midpoint.
    std::array<glm::dvec3,LegCount> probes; bindFootLocations(a,glm::dvec3(0),0,100,probes);
    std::array<GroundContact,LegCount> contacts;
    for(unsigned i=0;i<6;++i) contacts[i]=ground(probes[i]);
    MotionSettings settings; settings.speed=.3f; settings.stride=6; settings.bodyCrouch=6; settings.lift=150;
    Motion small; std::string error;
    require(small.initialize(a,glm::dvec3(0),0,100,contacts,settings,error),error.c_str());
    StepPlan p;
    for(unsigned n=0;n<6000 && !small.makeStepPlan(p);++n) small.update(1.0f/60,true);
    require(p.id && small.acceptStepPlan(p.id,ground(p.probe)),"Arc could not adapt its lift.");
    double peak=-20;
    for(unsigned frame=0;frame<600;++frame)
    { small.update(1.0f/60,true); peak=std::max(peak,small.feet()[p.leg].sole.y); feetMatch(a,small); }
    FootImpact impact;
    require(small.takeImpact(impact) && !small.takeImpact(impact),"Invalid arc left a permanently airborne foot.");
    require(peak<100,"Unsafe swing lift was not reduced.");
}
void unevenAndPrecision(const Colossus& a)
{ const glm::dvec3 origin(1000000000.0,12.0,-1000000000.0);
    auto near=setup(a),far=setup(a,origin);
    unsigned steps=0; double maximumDrift=0;
    StepPlan pendingNear{},pendingFar{};
    const auto begin=std::chrono::steady_clock::now();
    for(unsigned frame=0;frame<18000;++frame)
    {
        // The runtime plans at 2 Hz; GPU terrain replies arrive later.
        if(pendingNear.id)
        {
            require(near.acceptStepPlan(pendingNear.id,ground(pendingNear.probe)),"Flat gait stopped on reachable terrain.");
            require(far.acceptStepPlan(pendingFar.id,ground(pendingFar.probe,origin)),"Far gait target rejected.");
            pendingNear.id=pendingFar.id=0;
        }
        if(frame%30==0)
        {
            StepPlan p,q; const bool one=near.makeStepPlan(p),two=far.makeStepPlan(q);
            require(one==two,"Large coordinates changed the gait schedule.");
            if(one) { pendingNear=p; pendingFar=q; }
        }
        near.update(1.0f/60,true); far.update(1.0f/60,true);
        maximumDrift=std::max(maximumDrift,glm::length((far.position()-origin)-near.position()));
        unsigned moving=0; for(const auto& f:near.feet()) moving+=f.swinging;
        require(moving<=1,"More than one support lifted.");
        FootImpact impact; while(near.takeImpact(impact)) ++steps; while(far.takeImpact(impact)) {}
        if(frame%100==0) { feetMatch(a,near); feetMatch(a,far); }
    }
    const double microseconds=std::chrono::duration<double,std::micro>(std::chrono::steady_clock::now()-begin).count()/36000.0;
    require(steps>20,"Slow wave gait stopped advancing.");
    require(near.position().z>600,"Colossus did not traverse continuously.");
    require(maximumDrift<.01,"World precision lost in root subtraction.");
    auto slope=setup(a,origin,.05,-.04); feetMatch(a,slope);
    const glm::vec3 up=slope.rotation()*glm::vec3(0,1,0);
    if(!(up.x<-.04 && up.z>.03)) std::cerr<<"supportup="<<up.x<<","<<up.y<<","<<up.z<<"\n";
    require(up.x<-.04 && up.z>.03,"Body did not fit sloped supports.");
    std::array<glm::dvec3,LegCount> probes; bindFootLocations(a,glm::dvec3(0),0,1000,probes);
    std::array<GroundContact,LegCount> contacts;
    for(unsigned i=0;i<6;++i) contacts[i]=ground(probes[i]);
    contacts[0].position.y=10000;
    Motion rejected; std::string error;
    require(!rejected.initialize(a,glm::dvec3(0),0,1000,contacts,MotionSettings{},error),
        "Impossible initial foothold accepted.");
    std::cout<<"  "<<steps<<" steps in 300 s with 2 Hz planning and delayed terrain replies, travelled "<<near.position().z
        <<" m, double-anchor drift "<<maximumDrift<<" m, CPU "<<microseconds<<" us/update (includes checks)\n";
}
}
int main()
{
    try
    {
        compactStance(rig()); planningAndPause(); changingTerrainAndArc(); unevenAndPrecision(rig());
#ifdef COLOSSUS_ACTUAL_RIG_FIXTURE
        std::cout<<"Actual baked GLB rig:\n";
        compactStance(actualRigFixture()); unevenAndPrecision(actualRigFixture());
#endif
    }
    catch(const std::exception& e) { std::cerr<<"FAIL: "<<e.what()<<'\n'; return 1; }
    std::cout<<"PASS colossus gait: fixed supports, missing-ground stop/retry, impact edges, six-limb IK, tilt, double world\n";
}
