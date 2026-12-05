#include "MeteorShowerMotion.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <glm/gtc/constants.hpp>

namespace EnduranceMeteor
{
namespace
{
bool finite(float value)
{
    std::uint32_t bits; std::memcpy(&bits, &value, sizeof bits);
    return (bits & 0x7f800000u) != 0x7f800000u;
}
bool finite(double value)
{
    std::uint64_t bits; std::memcpy(&bits, &value, sizeof bits);
    return (bits & 0x7ff0000000000000ull) != 0x7ff0000000000000ull;
}
template<class T> bool finite(const glm::tvec3<T>& v)
{ return finite(v.x) && finite(v.y) && finite(v.z); }
float bounded(float v, float fallback, float low, float high)
{ return finite(v) ? std::clamp(v, low, high) : fallback; }
float ease(float x) { x = std::clamp(x, 0.0f, 1.0f); return x*x*(3.0f-2.0f*x); }
MotionSettings sanitize(MotionSettings s)
{
    const MotionSettings d;
    s.duration=bounded(s.duration,d.duration,1,600);
    s.waveInterval=bounded(s.waveInterval,d.waveInterval,.3f,30);
    s.minimumDiameter=bounded(s.minimumDiameter,d.minimumDiameter,20,1000);
    s.maximumDiameter=bounded(s.maximumDiameter,d.maximumDiameter,20,1000);
    if(s.minimumDiameter>s.maximumDiameter) std::swap(s.minimumDiameter,s.maximumDiameter);
    s.minimumSpeed=bounded(s.minimumSpeed,d.minimumSpeed,50,2000);
    s.maximumSpeed=bounded(s.maximumSpeed,d.maximumSpeed,50,2000);
    if(s.minimumSpeed>s.maximumSpeed) std::swap(s.minimumSpeed,s.maximumSpeed);
    s.spawnRadius=bounded(s.spawnRadius,d.spawnRadius,100,80000);
    s.minimumDistance=bounded(s.minimumDistance,d.minimumDistance,0,s.spawnRadius);
    s.launchHeight=bounded(s.launchHeight,d.launchHeight,500,20000);
    s.maximumRayDistance=bounded(s.maximumRayDistance,d.maximumRayDistance,1000,100000);
    s.planTimeout=bounded(s.planTimeout,d.planTimeout,.25f,30);
    s.fadeSeconds=bounded(s.fadeSeconds,d.fadeSeconds,2,30);
    return s;
}
}

void Motion::clear() { *this = Motion{}; }

void Motion::start(MotionSettings settings, std::uint32_t seed, const glm::vec3& direction,
    const std::array<glm::vec3,VariantCount>& normalizedHalfExtents)
{
    clear(); m_settings=sanitize(settings); m_random=seed?seed:0x4c554e41u;
    if(finite(direction) && glm::dot(direction,direction)>1.e-8f && direction.y<-.01f)
        m_direction=glm::normalize(direction);
    if(m_direction.y>-.15f) m_direction=glm::normalize(glm::vec3(m_direction.x,-.4f,m_direction.z));
    for(std::size_t i=0;i<VariantCount;++i)
        for(unsigned c=0;c<3;++c)
            m_halfExtents[i][c]=bounded(normalizedHalfExtents[i][c],.5f,.001f,.5f);
    m_active=true;
}

float Motion::randomUnit()
{
    m_random ^= m_random<<13; m_random ^= m_random>>17; m_random ^= m_random<<5;
    return float(double(m_random)*(1.0/4294967296.0));
}

glm::quat Motion::rotationAt(const Body& body,double age) const
{
    const float angle=float(std::fmod(age*double(body.spinSpeed),glm::two_pi<double>()));
    return glm::normalize(glm::angleAxis(angle,body.spinAxis)*body.initial);
}

std::size_t Motion::makePlans(const glm::dvec3& observer,double launchFloorY,
    SpawnPlan* output,std::size_t capacity)
{
    if(!emitting() || !output || !capacity || m_clock<m_nextWave ||
        !finite(observer) || !finite(launchFloorY)) return 0;
    m_nextWave=m_clock+m_settings.waveInterval;
    const auto desired=(std::min)(capacity,std::size_t(2u+(std::min)(2u,unsigned(randomUnit()*3))));
    const glm::dvec3 direction=glm::normalize(glm::dvec3(m_direction));
    std::size_t count=0;
    for(std::size_t i=0;i<MaxMeteors && count<desired;++i)
    {
        if(m_instances[i].id || m_bodies[i].pending) continue;
        auto& body=m_bodies[i]; body=Body{}; body.pending=true; body.requestedAt=m_clock;
        auto& plan=body.plan; plan.id=++m_sequence;
        plan.variant=(std::min)(unsigned(VariantCount-1),unsigned(randomUnit()*VariantCount));
        plan.seed=m_random;
        const float u=randomUnit();
        plan.diameter=m_settings.minimumDiameter*std::pow(
            m_settings.maximumDiameter/m_settings.minimumDiameter,u*u);
        plan.speed=glm::mix(m_settings.minimumSpeed,m_settings.maximumSpeed,randomUnit());
        const double phi=randomUnit()*glm::two_pi<double>();
        const double near2=double(m_settings.minimumDistance)*m_settings.minimumDistance;
        const double far2=double(m_settings.spawnRadius)*m_settings.spawnRadius;
        const double radius=std::sqrt(near2+(far2-near2)*randomUnit());
        const glm::dvec3 nominal=observer+glm::dvec3(std::cos(phi)*radius,0,std::sin(phi)*radius);
        const double top=(std::max)(observer.y+double(m_settings.launchHeight),launchFloorY);
        plan.rayOrigin=nominal-direction*((top-observer.y)/-direction.y);
        plan.direction=m_direction; plan.maxDistance=m_settings.maximumRayDistance;
        const float spinY=randomUnit()*2-1,spinPhi=randomUnit()*glm::two_pi<float>();
        const float ring=std::sqrt((std::max)(0.0f,1-spinY*spinY));
        body.spinAxis=glm::vec3(std::cos(spinPhi)*ring,spinY,std::sin(spinPhi)*ring);
        body.spinSpeed=std::clamp((.12f+.55f*randomUnit())*std::sqrt(100.0f/plan.diameter),.06f,1.5f);
        if(randomUnit()<.5f) body.spinSpeed=-body.spinSpeed;
        body.initial=glm::normalize(glm::angleAxis(randomUnit()*glm::two_pi<float>(),body.spinAxis)*
            glm::angleAxis(randomUnit()*glm::two_pi<float>(),glm::vec3(0,1,0)));
        output[count++]=plan;
    }
    return count;
}

bool Motion::resolvePlan(std::uint64_t id,const GroundContact& input)
{
    if(!m_active || !id) return false;
    for(std::size_t i=0;i<MaxMeteors;++i)
    {
        auto& body=m_bodies[i];
        if(!body.pending || body.plan.id!=id) continue;
        body.pending=false;
        if(m_clock-body.requestedAt>m_settings.planTimeout || !input.available ||
            !finite(input.position) || !finite(input.normal) || glm::dot(input.normal,input.normal)<1.e-8f)
            return false;
        const auto direction=glm::normalize(glm::dvec3(body.plan.direction));
        const auto delta=input.position-body.plan.rayOrigin;
        const double distance=glm::dot(delta,direction);
        const double tolerance=(std::max)(.25,distance*1.e-5);
        if(!finite(distance) || distance<(std::max)(100.0,double(body.plan.diameter)*.5) ||
            distance>double(body.plan.maxDistance)+.01 || glm::length(delta-direction*distance)>tolerance)
            return false;
        body.contact=input; body.contact.normal=glm::normalize(input.normal);
        if(glm::dot(body.contact.normal,body.plan.direction)>0) body.contact.normal=-body.contact.normal;
        body.flightSeconds=distance/body.plan.speed;
        body.launchedAt=m_clock; body.from=body.plan.rayOrigin;
        const double approach=-glm::dot(direction,glm::dvec3(body.contact.normal));
        if(approach<=1.e-6) return false;
        const auto halfExtents=m_halfExtents[body.plan.variant]*body.plan.diameter;
        auto clearance=[&](double age) {
            const auto localNormal=glm::conjugate(rotationAt(body,age))*body.contact.normal;
            const double support=glm::dot(glm::abs(localNormal),halfExtents);
            return (distance-double(body.plan.speed)*age)*approach-support;
        };
        if(clearance(0)<=0) return false; // The launch envelope must start in clear air.
        // Find first contact with the sampled surface plane once, at launch.
        // A sphere bound narrows the interval; fixed subdivisions handle spin,
        // then bisection locates the rotated-bounds contact. No per-frame probe.
        double low=(std::max)(0.0,(distance-double(glm::length(halfExtents))/approach)/body.plan.speed);
        double high=body.flightSeconds;
        const double begin=low,span=high-low;
        for(unsigned sample=1;sample<=16;++sample)
        {
            high=begin+span*double(sample)/16.0;
            if(clearance(high)<=0) break;
            low=high;
        }
        for(unsigned iteration=0;iteration<24;++iteration)
        {
            const double middle=(low+high)*.5;
            if(clearance(middle)>0) low=middle; else high=middle;
        }
        body.contactSeconds=high;
        body.landingRotation=rotationAt(body,body.contactSeconds);
        // Put the burst beneath the block at first contact, not at the later
        // centre anchor. This projects onto the sampled local plane; it is a
        // bounds/plane approximation, not an additional triangle collision.
        const auto centreAtContact=body.from+direction*(double(body.plan.speed)*body.contactSeconds);
        const auto normal=glm::dvec3(body.contact.normal);
        body.impactPosition=centreAtContact-normal*glm::dot(centreAtContact-body.contact.position,normal);
        auto& instance=m_instances[i]; instance=Instance{};
        instance.id=id; instance.variant=body.plan.variant; instance.diameter=body.plan.diameter;
        instance.position=instance.previousPosition=body.from; instance.rotation=body.initial;
        instance.velocity=glm::vec3(direction)*body.plan.speed;
        instance.heat=1; instance.visibility=0; instance.airborne=true;
        return true;
    }
    return false;
}

void Motion::emitImpact(std::size_t index)
{
    auto& body=m_bodies[index];
    if(body.impacted) return;
    body.impacted=true;
    if(m_impactCount==MaxMeteors && m_impactRead)
    {
        std::move(m_impacts.begin()+m_impactRead,m_impacts.begin()+m_impactCount,m_impacts.begin());
        m_impactCount-=m_impactRead; m_impactRead=0;
    }
    if(m_impactCount<MaxMeteors)
        m_impacts[m_impactCount++]={body.plan.id,body.impactPosition,body.contact.normal,
            body.plan.direction*body.plan.speed,body.plan.diameter,body.plan.seed};
}

void Motion::update(float seconds)
{
    if(!m_active || !finite(seconds) || seconds<0) return;
    m_clock+=double((std::min)(seconds,3600.0f));
    bool moving=false;
    double latestStop=m_settings.duration;
    for(std::size_t i=0;i<MaxMeteors;++i)
    {
        auto& body=m_bodies[i]; auto& instance=m_instances[i];
        if(body.pending && m_clock-body.requestedAt>=m_settings.planTimeout) body.pending=false;
        if(!instance.id) continue;
        instance.previousPosition=instance.position;
        const double age=m_clock-body.launchedAt;
        latestStop=(std::max)(latestStop,body.launchedAt+body.flightSeconds);
        instance.airborne=age<body.contactSeconds;
        if(instance.airborne) instance.rotation=rotationAt(body,age);
        else
        {
            emitImpact(i);
            instance.rotation=body.landingRotation;
        }
        // The impact arrests spin and fire at first contact. The centre still
        // penetrates along the original velocity to half burial, then stops
        // immediately: no normal-directed shift, easing or post-impact drift.
        if(age<body.flightSeconds)
        {
            instance.position=glm::mix(body.from,body.contact.position,age/body.flightSeconds);
            moving=true;
        }
        else
        {
            instance.position=body.contact.position;
            instance.velocity=glm::vec3(0);
        }
        instance.heat=1.0f-ease(float((std::max)(0.0,age-body.contactSeconds)/18.0));
        instance.visibility=ease(float(age/.35));
    }
    if(m_clock>=m_settings.duration && !moving && !pendingCount() && m_drainStarted<0)
        m_drainStarted=(std::min)(m_clock,latestStop);
    if(m_drainStarted>=0)
    {
        const float visibility=1.0f-ease(float((m_clock-m_drainStarted)/m_settings.fadeSeconds));
        for(std::size_t i=0;i<MaxMeteors;++i) if(m_instances[i].id)
        {
            auto& instance=m_instances[i]; instance.visibility=visibility;
            instance.position=m_bodies[i].contact.position-glm::dvec3(m_bodies[i].contact.normal)*
                double(instance.diameter*.65f*(1-visibility));
        }
        if(visibility<=0) { m_active=false; m_finished=true; m_instances={}; }
    }
}

bool Motion::takeImpact(Impact& output)
{
    if(m_impactRead>=m_impactCount) return false;
    output=m_impacts[m_impactRead++];
    if(m_impactRead==m_impactCount) m_impactRead=m_impactCount=0;
    return true;
}

bool Motion::discard(std::uint64_t id)
{
    if(!id) return false;
    bool removed=false;
    for(std::size_t i=0;i<MaxMeteors;++i)
        if(m_instances[i].id==id || (m_bodies[i].pending && m_bodies[i].plan.id==id))
        { m_instances[i]={}; m_bodies[i]={}; removed=true; }
    std::size_t count=0;
    for(std::size_t i=m_impactRead;i<m_impactCount;++i)
        if(m_impacts[i].id!=id) m_impacts[count++]=m_impacts[i];
    m_impactRead=0; m_impactCount=count;
    return removed;
}

std::size_t Motion::liveCount() const
{
    std::size_t count=0; for(const auto& instance:m_instances) count+=instance.id!=0; return count;
}
std::size_t Motion::pendingCount() const
{
    std::size_t count=0; for(const auto& body:m_bodies) count+=body.pending; return count;
}
}
