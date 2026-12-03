#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef GLM_ENABLE_EXPERIMENTAL
#define GLM_ENABLE_EXPERIMENTAL
#endif
#include "StoneColossusMotion.hpp"
#include "ProceduralIK.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <glm/gtc/matrix_transform.hpp>

namespace EnduranceColossus
{
namespace
{
constexpr float Pi=3.14159265358979323846f;
bool finite(float x)
{ std::uint32_t bits; std::memcpy(&bits,&x,sizeof bits); return (bits&0x7f800000u)!=0x7f800000u; }
bool finite(double x)
{ std::uint64_t bits; std::memcpy(&bits,&x,sizeof bits); return (bits&0x7ff0000000000000ull)!=0x7ff0000000000000ull; }
bool finite(const glm::dvec3& p) { return finite(p.x)&&finite(p.y)&&finite(p.z); }
bool finite(const glm::vec3& p) { return finite(p.x)&&finite(p.y)&&finite(p.z); }
float clampSetting(float x,float defaultValue,float lo,float hi)
{ return std::clamp(finite(x)?x:defaultValue,lo,hi); }
MotionSettings sanitize(MotionSettings s)
{
    const MotionSettings d;
    s.speed=clampSetting(s.speed,d.speed,0,20);
    s.stride=clampSetting(s.stride,d.stride,1,200);
    s.stepSeconds=clampSetting(s.stepSeconds,d.stepSeconds,1,30);
    s.lift=clampSetting(s.lift,d.lift,0,150);
    s.footEmbed=clampSetting(s.footEmbed,d.footEmbed,0,100);
    s.bodyResponse=clampSetting(s.bodyResponse,d.bodyResponse,.01f,4);
    s.bodyCrouch=clampSetting(s.bodyCrouch,d.bodyCrouch,0,200);
    s.footSpread=clampSetting(s.footSpread,d.footSpread,.75f,1.10f);
    s.maximumTiltDegrees=clampSetting(s.maximumTiltDegrees,d.maximumTiltDegrees,0,20);
    s.minimumGroundNormalY=clampSetting(s.minimumGroundNormalY,d.minimumGroundNormalY,.05f,1);
    return s;
}
double horizontalDistance(const glm::dvec3& a,const glm::dvec3& b)
{ const double x=a.x-b.x,z=a.z-b.z; return std::sqrt(x*x+z*z); }
// Quintic easing keeps both velocity and acceleration continuous at foot plant.
float ease(float t) { return t*t*t*(t*(t*6.0f-15.0f)+10.0f); }
glm::quat fromTo(glm::vec3 from,glm::vec3 to)
{
    from=glm::normalize(from); to=glm::normalize(to);
    const float d=glm::dot(from,to);
    if(d < -.9999f) return glm::rotation(from,to);
    const glm::vec3 axis=glm::cross(from,to);
    return glm::normalize(glm::quat(1.0f+d,axis.x,axis.y,axis.z));
}
}

bool bindFootLocations(const Colossus& asset,const glm::dvec3& centre,
    float yawRadians,float scale,std::array<glm::dvec3,LegCount>& feet,float footSpread)
{
    if(!finite(centre)||!finite(yawRadians)||!finite(scale)||scale<=0) return false;
    Pose rest;
    if(!restPose(asset,rest)) return false;
    const glm::quat yaw=glm::angleAxis(yawRadians,glm::vec3(0,1,0));
    footSpread=clampSetting(footSpread,MotionSettings{}.footSpread,.75f,1.10f);
    for(std::size_t i=0;i<LegCount;++i)
    {
        if(asset.legs[i].joints[2]>=rest.global.size()) return false;
        glm::vec3 sole(rest.global[asset.legs[i].joints[2]]*glm::vec4(asset.legs[i].footOffset,1));
        sole.x*=footSpread; sole.z*=footSpread;
        feet[i]=centre+glm::dvec3(yaw*sole)*double(scale);
    }
    return true;
}

bool Motion::validContact(const GroundContact& c) const
{
    const float normalLength2=glm::dot(c.normal,c.normal);
    return c.available&&finite(c.position)&&finite(c.normal)&&normalLength2>.1f&&
        c.normal.y/std::sqrt(normalLength2)>=m_settings.minimumGroundNormalY;
}

bool Motion::initialize(const Colossus& asset,const glm::dvec3& centre,float yawRadians,
    float scale,const std::array<GroundContact,LegCount>& contacts,
    const MotionSettings& settings,std::string& error)
{
    error.clear();
    m_ready=false; m_waiting=false; m_blocked=false; m_resident=true;
    m_activeLeg=LegCount; m_retryLeg=LegCount; m_impactCount=0; m_impactRead=0;
    if(!finite(centre)||!finite(yawRadians)||!finite(scale)||scale<=0)
    { error="Invalid colossus world transform."; return false; }
    if(asset.bones.size()!=2+3*LegCount || !validateRig(asset,error))
    { if(error.empty()) error="Expected the six-leg mountain rig."; return false; }
    std::array<bool,2+3*LegCount> used{};
    for(const auto& leg:asset.legs)
    {
        const auto j=leg.joints;
        if(asset.bones[j[0]].parent!=1 || asset.bones[j[1]].parent!=j[0] ||
            asset.bones[j[2]].parent!=j[1] || used[j[0]] || used[j[1]] || used[j[2]])
        { error="Runtime colossus needs disjoint upper/lower/foot chains below Massif."; return false; }
        used[j[0]]=used[j[1]]=used[j[2]]=true;
    }
    m_rig.bones=asset.bones; m_rig.legs=asset.legs; m_rig.cancelled=false;
    if(!restPose(m_rig,m_rest)) { error="Invalid bind pose."; return false; }
    m_pose=m_rest; m_scratch=m_rest;
    m_settings=sanitize(settings); m_scale=scale; m_position=centre;
    m_yaw=glm::angleAxis(yawRadians,glm::vec3(0,1,0)); m_rotation=m_yaw;
    m_direction=glm::dvec3(m_yaw*glm::vec3(0,0,1));
    for(std::size_t i=0;i<LegCount;++i)
    {
        if(!validContact(contacts[i]))
        { error="All six initial supports must be loaded, finite and walkable."; return false; }
        const auto j=m_rig.legs[i].joints;
        m_bindSoles[i]=glm::vec3(m_rest.global[j[2]]*glm::vec4(m_rig.legs[i].footOffset,1));
        m_bindSoles[i].x*=m_settings.footSpread; m_bindSoles[i].z*=m_settings.footSpread;
        const float upper=glm::length(glm::vec3(m_rest.global[j[1]][3]-m_rest.global[j[0]][3]));
        const float lower=glm::length(glm::vec3(m_rest.global[j[2]][3]-m_rest.global[j[1]][3]));
        m_reach[i]=upper+lower-std::min(upper,lower)*.0002f;
        m_minimumReach[i]=std::abs(upper-lower)+std::min(upper,lower)*.0002f;
        auto& foot=m_feet[i];
        foot.surface=contacts[i]; foot.surface.normal=glm::normalize(foot.surface.normal);
        foot.anchor=foot.sole=contacts[i].position-glm::dvec3(0,m_settings.footEmbed,0);
        foot.swinging=false;
    }
    double height=m_position.y;
    supportTransform(m_position,m_rotation,height);
    m_position.y=height;
    if(!solvePose(m_position,m_rotation,m_feet,m_pose))
    { error="Terrain height differences exceed the colossus leg reach."; return false; }
    m_ready=true; error.clear(); return true;
}

void Motion::supportTransform(const glm::dvec3& position,glm::quat& rotation,double& height) const
{
    // Least-squares support plane over planted feet. Subtract the origin in
    // double before fitting, so traversal millions of metres from zero is stable.
    glm::dvec3 mean(0); unsigned count=0;
    for(const auto& f:m_feet) if(!f.swinging) { mean+=f.anchor-position; ++count; }
    if(count<3) { rotation=m_rotation; height=m_position.y; return; }
    mean/=double(count);
    double xx=0,xz=0,zz=0,xy=0,zy=0;
    for(const auto& f:m_feet) if(!f.swinging)
    {
        const glm::dvec3 p=(f.anchor-position)-mean;
        xx+=p.x*p.x; xz+=p.x*p.z; zz+=p.z*p.z; xy+=p.x*p.y; zy+=p.z*p.y;
    }
    const double determinant=xx*zz-xz*xz;
    glm::vec3 normal(0,1,0);
    if(determinant>1e-8)
    {
        const double a=(xy*zz-zy*xz)/determinant,b=(zy*xx-xy*xz)/determinant;
        const double invLength=1.0/std::sqrt(1.0+a*a+b*b);
        normal={float(-a*invLength),float(invLength),float(-b*invLength)};
    }
    glm::quat tilt=fromTo(glm::vec3(0,1,0),normal);
    const float angle=std::acos(std::clamp(normal.y,-1.0f,1.0f));
    const float limit=m_settings.maximumTiltDegrees*Pi/180.0f;
    if(angle>limit&&angle>1e-6f) tilt=glm::slerp(glm::quat(1,0,0,0),tilt,limit/angle);
    rotation=glm::normalize(tilt*m_yaw);
    double relativeHeight=0;
    for(std::size_t i=0;i<LegCount;++i) if(!m_feet[i].swinging)
        relativeHeight+=(m_feet[i].anchor.y-position.y)-double((rotation*m_bindSoles[i]).y)*m_scale;
    height=position.y+relativeHeight/double(count)-m_settings.bodyCrouch;
}

bool Motion::solvePose(const glm::dvec3& position,const glm::quat& rotation,
    const std::array<MotionFoot,LegCount>& feet,Pose& output) const
{
    if(output.global.size()!=m_rest.global.size() || output.palette.size()!=m_rest.palette.size()) return false;
    std::copy(m_rest.global.begin(),m_rest.global.end(),output.global.begin());
    const glm::quat inverseRotation=glm::conjugate(rotation);
    const glm::mat3 footBasis=glm::mat3_cast(inverseRotation*m_yaw);
    for(std::size_t i=0;i<LegCount;++i)
    {
        const auto& chain=m_rig.legs[i]; const auto j=chain.joints;
        const glm::mat3 restFoot(m_rest.global[j[2]]);
        const glm::mat3 desiredFoot=footBasis*restFoot;
        const glm::vec3 sole=inverseRotation*glm::vec3((feet[i].sole-position)/double(m_scale));
        const glm::vec3 target=sole-desiredFoot*chain.footOffset;
        const std::array<glm::vec3,3> joints{{glm::vec3(m_rest.global[j[0]][3]),
            glm::vec3(m_rest.global[j[1]][3]),glm::vec3(m_rest.global[j[2]][3])}};
        const float distance=glm::length(target-joints[0]);
        // Never stretch the stone legs or silently move their planted anchors.
        if(!finite(target)||distance>m_reach[i] || distance<m_minimumReach[i]) return false;
        std::array<glm::vec3,3> solved;
        if(!ProceduralIK::SolveTwoBone(joints,target,chain.pole,solved)) return false;
        const glm::quat upper=fromTo(joints[1]-joints[0],solved[1]-solved[0]);
        const glm::mat4 upperCorrection=glm::translate(glm::mat4(1),joints[0])*
            glm::mat4_cast(upper)*glm::translate(glm::mat4(1),-joints[0]);
        for(auto index:j) output.global[index]=upperCorrection*output.global[index];
        const glm::vec3 knee(output.global[j[1]][3]),ankle(output.global[j[2]][3]);
        const glm::quat lower=fromTo(ankle-knee,solved[2]-knee);
        const glm::mat4 lowerCorrection=glm::translate(glm::mat4(1),knee)*
            glm::mat4_cast(lower)*glm::translate(glm::mat4(1),-knee);
        output.global[j[1]]=lowerCorrection*output.global[j[1]];
        output.global[j[1]][3]=glm::vec4(solved[1],1);
        output.global[j[2]]=lowerCorrection*output.global[j[2]];
        // Feet keep their world orientation while the mountain tilts above them.
        output.global[j[2]]=glm::mat4(desiredFoot);
        output.global[j[2]][3]=glm::vec4(solved[2],1);
    }
    for(std::size_t i=0;i<m_rig.bones.size();++i)
        output.palette[i]=output.global[i]*m_rig.bones[i].inverseBind;
    return true;
}

bool Motion::makeStepPlan(StepPlan& plan)
{
    if(!m_ready || !m_resident || m_waiting || m_activeLeg<LegCount || m_settings.speed<=0) return false;
    std::size_t leg=m_retryLeg; double greatest=0;
    const glm::quat inverseRotation=glm::conjugate(m_rotation);
    const glm::mat3 footBasis=glm::mat3_cast(inverseRotation*m_yaw);
    for(std::size_t i=0;i<LegCount && m_retryLeg==LegCount;++i)
    {
        const glm::dvec3 home=m_position+glm::dvec3(m_yaw*m_bindSoles[i])*double(m_scale);
        const double distance=horizontalDistance(home,m_feet[i].anchor);
        double priority=distance>=m_settings.stride-.001?distance:0;
        // Request a step before a nearly straight leg blocks translation, even
        // with a stride configured larger than this particular rig can reach.
        const auto& chain=m_rig.legs[i];
        const glm::vec3 offset=footBasis*glm::mat3(m_rest.global[chain.joints[2]])*chain.footOffset;
        const glm::vec3 ankle=inverseRotation*glm::vec3((m_feet[i].sole-m_position)/double(m_scale))-offset;
        const glm::vec3 relative=ankle-glm::vec3(m_rest.global[chain.joints[0]][3]);
        const float reach=glm::length(relative);
        const float reserve=(m_reach[i]-reach)*m_scale;
        const glm::vec3 advance=inverseRotation*glm::vec3(m_direction*
            double(m_settings.speed*m_settings.stepSeconds*.5f)/double(m_scale));
        if(distance>1.0 && glm::length(relative-advance)>reach &&
            reserve<m_settings.speed*m_settings.stepSeconds*.35f)
            priority=10000.0-reserve;
        // A millimetre tie break avoids a different wave order far from zero.
        if(priority>greatest+.001) { greatest=priority; leg=i; }
    }
    if(leg>=LegCount) return false;
    const glm::dvec3 home=m_position+glm::dvec3(m_yaw*m_bindSoles[leg])*double(m_scale);
    // At most one leg lifts: five supports remain. The lead makes enough room
    // for the other five slow steps, rather than shuffling around the same point.
    double lead=std::min(double(m_settings.stride),
        double(m_settings.speed*m_settings.stepSeconds)*3.0);
    // Limit excessive lead using the previous height before asking the terrain.
    // The true sampled height is checked again when the asynchronous result arrives.
    auto trial=m_feet;
    for(unsigned attempt=0;attempt<8;++attempt)
    {
        trial[leg].sole=home+m_direction*lead;
        trial[leg].sole.y=m_feet[leg].anchor.y;
        if(solvePose(m_position,m_rotation,trial,m_scratch)) break;
        lead*=.5;
    }
    m_plan.id=++m_sequence; m_plan.leg=leg;
    m_plan.probe=home+m_direction*lead;
    m_plan.probe.y=m_feet[leg].surface.position.y;
    m_waiting=true; plan=m_plan; return true;
}

bool Motion::acceptStepPlan(std::uint64_t id,const GroundContact& contact)
{
    if(!m_ready || !m_waiting || id!=m_plan.id) return false;
    m_waiting=false;
    const auto fail=[&] { m_retryLeg=m_plan.leg; m_blocked=true; return false; };
    if(!validContact(contact) || horizontalDistance(contact.position,m_plan.probe)>.1) return fail();
    auto trial=m_feet;
    trial[m_plan.leg].sole=contact.position-glm::dvec3(0,m_settings.footEmbed,0);
    // Do not accept unreachable ledges. Other supports may force the body to
    // pause during a step; solvePose keeps them fixed until their own turn.
    if(!solvePose(m_position,m_rotation,trial,m_scratch)) return fail();
    const glm::dvec3 from=m_feet[m_plan.leg].anchor,to=trial[m_plan.leg].sole;
    // A reachable endpoint alone is insufficient: a high swing can fold past
    // minimum reach. Validate a bounded set of arc points once per footstep,
    // lowering the arch if needed, rather than discovering a stuck arc at runtime.
    bool arcValid=false;
    float lift=m_settings.lift;
    for(unsigned attempt=0;attempt<5 && !arcValid;++attempt)
    {
        lift=m_settings.lift*(1.0f-float(attempt)*.25f); arcValid=true;
        for(unsigned sample=1;sample<32 && arcValid;++sample)
        {
            const float t=float(sample)/32.0f;
            trial[m_plan.leg].sole=glm::mix(from,to,double(ease(t)));
            trial[m_plan.leg].sole.y+=double(lift*16*t*t*(1-t)*(1-t));
            arcValid=solvePose(m_position,m_rotation,trial,m_scratch);
        }
    }
    if(!arcValid) return fail();
    m_stepLift=lift;
    m_activeLeg=m_plan.leg; m_stepTime=0;
    m_stepFrom=from; m_stepTo=to;
    m_feet[m_activeLeg].swinging=true;
    m_landing=contact; m_landing.normal=glm::normalize(contact.normal);
    m_blocked=false; m_retryLeg=LegCount;
    return true;
}

bool Motion::remainingArcReachable(const glm::dvec3& position,const glm::quat& rotation) const
{
    if(m_activeLeg>=LegCount) return true;
    const auto& chain=m_rig.legs[m_activeLeg];
    const glm::quat inverse=glm::conjugate(rotation);
    const glm::vec3 hip(m_rest.global[chain.joints[0]][3]);
    const glm::vec3 offset=glm::mat3_cast(inverse*m_yaw)*
        glm::mat3(m_rest.global[chain.joints[2]])*chain.footOffset;
    // These are scalar reach checks, not six-limb IK solves or terrain probes.
    // Keep the remaining cached arc reachable before allowing the body to walk
    // away from it. Otherwise a valid downhill endpoint could become unreachable
    // late in the swing and leave that foot permanently in the air.
    const unsigned start=unsigned(std::clamp(m_stepTime/m_settings.stepSeconds,0.0f,1.0f)*32.0f);
    for(unsigned sample=start;sample<=32;++sample)
    {
        const float t=float(sample)/32.0f;
        glm::dvec3 sole=glm::mix(m_stepFrom,m_stepTo,double(ease(t)));
        sole.y+=double(m_stepLift*16*t*t*(1-t)*(1-t));
        const glm::vec3 ankle=inverse*glm::vec3((sole-position)/double(m_scale))-offset;
        const float reach=glm::length(ankle-hip);
        if(reach>m_reach[m_activeLeg] || reach<m_minimumReach[m_activeLeg]) return false;
    }
    return true;
}

void Motion::update(float seconds,bool residentSupports)
{
    m_resident=residentSupports;
    if(!m_ready || !residentSupports || !finite(seconds) || seconds<=0 || m_waiting || m_blocked) return;
    // Bound a hitch; simulation does not teleport a planted giant across chunks.
    const float dt=std::min(seconds,.1f);
    const auto oldFeet=m_feet;
    const float previousTime=m_stepTime;
    if(m_activeLeg<LegCount)
    {
        m_stepTime=std::min(m_stepTime+dt,m_settings.stepSeconds);
        const float t=m_stepTime/m_settings.stepSeconds;
        m_feet[m_activeLeg].sole=glm::mix(m_stepFrom,m_stepTo,double(ease(t)));
        const float arch=16.0f*t*t*(1.0f-t)*(1.0f-t);
        m_feet[m_activeLeg].sole.y+=double(m_stepLift*arch);
    }
    glm::dvec3 candidate=m_position+m_direction*double(m_settings.speed*dt);
    glm::quat desired=m_rotation; double desiredHeight=candidate.y;
    supportTransform(candidate,desired,desiredHeight);
    const float blend=1.0f-std::exp(-m_settings.bodyResponse*dt);
    const glm::quat candidateRotation=glm::normalize(glm::slerp(m_rotation,desired,blend));
    candidate.y=m_position.y+(desiredHeight-m_position.y)*double(blend);
    bool accepted=remainingArcReachable(candidate,candidateRotation)&&
        solvePose(candidate,candidateRotation,m_feet,m_scratch);
    if(accepted) { m_position=candidate; m_rotation=candidateRotation; }
    else
    {
        // Reach may become marginal during a swing. Hold the body while the foot
        // completes its already validated arc, keeping the previous supports.
        accepted=solvePose(m_position,m_rotation,m_feet,m_scratch);
        if(!accepted)
        { m_feet=oldFeet; m_stepTime=previousTime; return; }
    }
    m_pose.global.swap(m_scratch.global); m_pose.palette.swap(m_scratch.palette);
    if(m_activeLeg<LegCount && m_stepTime>=m_settings.stepSeconds)
    {
        auto& f=m_feet[m_activeLeg]; f.anchor=f.sole=m_stepTo;
        f.surface=m_landing; f.swinging=false;
        if(m_impactCount<LegCount)
        {
            const unsigned write=(m_impactRead+m_impactCount)%LegCount;
            m_impacts[write]={m_activeLeg,m_landing.position,m_landing.normal}; ++m_impactCount;
        }
        m_activeLeg=LegCount;
    }
}

bool Motion::takeImpact(FootImpact& impact)
{
    if(!m_impactCount) return false;
    impact=m_impacts[m_impactRead]; m_impactRead=(m_impactRead+1)%LegCount; --m_impactCount; return true;
}
bool Motion::nextSupport(glm::dvec3& point) const
{
    if(m_activeLeg<LegCount) { point=m_landing.position; return true; }
    if(m_waiting || m_retryLeg<LegCount) { point=m_plan.probe; return true; }
    return false;
}
}
