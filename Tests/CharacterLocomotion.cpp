#include "EnduranceLocomotion.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <vector>
#include <glm/gtc/matrix_transform.hpp>

using namespace EnduranceCharacter;
namespace
{
void require(bool value, const char* reason) { if (!value) throw std::runtime_error(reason); }
bool near(float a, float b, float epsilon = .02f) { return std::abs(a - b) <= epsilon; }
glm::vec3 horizontal(const glm::vec3& v) { return {v.x, 0, v.z}; }
struct Plane
{
    std::uint64_t id;
    glm::vec3 point, normal, velocity{0}, translation{0};
    glm::vec3 lo{-100000}, hi{100000};
    bool alive = true, collision = true;
    float angle = 0, angularVelocity = 0;
};
class World final : public Ge::CharacterSurfaceQuery
{
public:
    std::vector<Plane> planes;
    unsigned rays = 0, sweeps = 0;
    Plane& add(glm::vec3 point, glm::vec3 normal)
    { planes.push_back({planes.size() + 1, point, glm::normalize(normal)}); return planes.back(); }
    void advance(float dt)
    { for (auto& p : planes) { p.translation += p.velocity * dt; p.angle += p.angularVelocity * dt; } }
    glm::mat4 transform(const Plane& p)
    { return glm::translate(glm::mat4(1), p.translation) * glm::rotate(glm::mat4(1), p.angle, glm::vec3(0, 1, 0)); }
    glm::vec3 normal(const Plane& p) { return glm::mat3(transform(p)) * p.normal; }
    glm::vec3 point(const Plane& p) { return glm::vec3(transform(p) * glm::vec4(p.point, 1)); }
    glm::vec3 velocity(const Plane& p, const glm::vec3& at)
    { return p.velocity + glm::cross(glm::vec3(0, p.angularVelocity, 0), at - p.translation); }
    bool contains(const Plane& p, const glm::vec3& point, float margin = 0)
    {
        const auto q = glm::vec3(glm::inverse(transform(p)) * glm::vec4(point, 1));
        return q.x >= p.lo.x - margin && q.x <= p.hi.x + margin &&
            q.y >= p.lo.y - margin && q.y <= p.hi.y + margin &&
            q.z >= p.lo.z - margin && q.z <= p.hi.z + margin;
    }
    void fill(const Plane& p, const glm::vec3& point, float fraction, Ge::SurfaceHit& hit)
    {
        hit.fraction = fraction; hit.point = point; hit.normal = normal(p); hit.surfaceVelocity = velocity(p, point);
        hit.localToWorld = transform(p);
        hit.anchor = {p.id, glm::vec3(glm::inverse(hit.localToWorld) * glm::vec4(point, 1)), p.normal};
    }
    bool raycast(const glm::vec3& from, const glm::vec3& to, Ge::SurfaceHit& hit) override
    {
        ++rays;
        bool found = false; float closest = 1.00001f;
        for (const auto& p : planes)
        {
            if (!p.alive) continue;
            const float divisor = glm::dot(to - from, normal(p));
            if (std::abs(divisor) < 1e-8f) continue;
            const float t = glm::dot(point(p) - from, normal(p)) / divisor;
            const glm::vec3 at = glm::mix(from, to, t);
            if (t < 0 || t > 1 || t >= closest || !contains(p, at)) continue;
            closest = t; found = true; fill(p, at, t, hit);
        }
        return found;
    }
    bool sweepCapsule(const glm::vec3& from, const glm::vec3& to, float radius, float height, Ge::SurfaceHit& hit) override
    {
        ++sweeps;
        bool found = false; float closest = 1.00001f;
        for (const auto& p : planes)
        {
            if (!p.alive || !p.collision) continue;
            const glm::vec3 n = normal(p);
            const glm::vec3 offset(0, n.y >= 0 ? radius : height - radius, 0);
            const float start = glm::dot(from + offset - point(p), n) - radius;
            const float direction = glm::dot(to - from, n);
            if (direction >= -1e-8f) continue;
            const float t = (std::max)(0.0f, start / -direction);
            const glm::vec3 contact = glm::mix(from, to, t) + offset - n * radius;
            if (t > 1 || t >= closest || !contains(p, contact, radius)) continue;
            closest = t; found = true; fill(p, contact, t, hit);
        }
        return found;
    }
    bool recoverCapsule(const glm::vec3& feet, float radius, float height, glm::vec3& correction) override
    {
        correction = glm::vec3(0);
        for (const auto& p : planes)
        {
            if (!p.alive || !p.collision) continue;
            const glm::vec3 n = normal(p);
            const glm::vec3 center = feet + glm::vec3(0, n.y >= 0 ? radius : height - radius, 0);
            const float distance = glm::dot(center - point(p), n) - radius;
            if (distance < -.00001f && contains(p, center - n * radius, radius))
                correction += n * -distance;
        }
        return glm::dot(correction, correction) > 0;
    }
    bool resolveAnchor(const Ge::SurfaceAnchor& anchor, glm::vec3& point, glm::vec3& normal, glm::vec3& velocity) override
    {
        for (const auto& p : planes) if (p.alive && p.id == anchor.id)
        {
            point = glm::vec3(transform(p) * glm::vec4(anchor.localPoint, 1));
            normal = glm::mat3(transform(p)) * anchor.localNormal;
            velocity = this->velocity(p, point); return true;
        }
        return false;
    }
};
void run(Locomotion& c, World& world, LocomotionInput input, unsigned frames, float dt = 1.0f / 120)
{ for (unsigned i = 0; i < frames; ++i) { world.advance(dt); c.step(dt, input, world); } }
World floor()
{ World w; w.add({0, 0, 0}, {0, 1, 0}); return w; }

void accelerationAndMomentum()
{
    World world = floor(); Locomotion c; c.reset({0, 0, 0});
    LocomotionInput input; input.wishMove = {0, 0, 1};
    run(c, world, input, 1800);
    require(near(c.state().velocity.z, 40, .015f), "40m/s must be reached after15s");
    require(near(c.state().position.z, 366.67f, .3f), "Responsive acceleration must use real integrated velocity");
    World diagonalWorld = floor(); Locomotion diagonal; diagonal.reset({0, 0, 0}); input.wishMove = {1, 0, 1};
    run(diagonal, diagonalWorld, input, 1800);
    require(near(glm::length(diagonal.state().velocity), 40, .02f), "Diagonal input must not add speed");
    World medium = floor(); Locomotion c60; c60.reset({0, 0, 0}); input.wishMove = {0, 0, 1};
    run(c60, medium, input, 900, 1.0f / 60);
    require(glm::length(c60.state().position - c.state().position) < .01f, "60Hz task and120Hz task must integrate same substeps");
    World slowWorld = floor(); Locomotion c30; c30.reset({0, 0, 0});
    run(c30, slowWorld, input, 450, 1.0f / 30);
    require(glm::length(c30.state().position - c.state().position) < .01f,
        "30Hz task must preserve equal wall-time acceleration");
    c.reset({0, .006f, 0}, {0, 0, 70}, false); run(c, world, input, 120);
    require(c.state().velocity.z > 69.9f, "Ground motor must preserve downhill overspeed");
    require(world.sweeps > 1800, "Movement must actually sweep its capsule");
}

void collisionAndNoCharge()
{
    World world = floor(); world.add({1, 0, 0}, {-1, 0, 0});
    Locomotion c; c.reset({0, .006f, 0}, {120, 0, 40}, false);
    LocomotionInput input; c.step(1.0f / 30, input, world);
    require(c.state().position.x < .781f, "Swept capsule crossed high-speed thinwall");
    require(std::abs(c.state().velocity.x) < .01f && c.state().velocity.z > 39.5f,
        "Oblique wall contact must preserve tangential momentum");
    World wall = floor(); wall.add({0, 0, 2}, {0, 0, -1}); c.reset({0, 0, 0}); input.wishMove = {0, 0, 1};
    run(c, wall, input, 2400);
    require(c.state().velocity.z < .01f, "Frontal wall must block velocity");
    wall.planes[1].alive = false; c.step(1.0f / 120, input, wall);
    require(c.state().velocity.z < .08f, "Holding input againstwall must not charge acceleration");
    World corner = floor(); corner.add({1, 0, 0}, {-1, 0, 0}); corner.add({0, 0, 1}, {0, 0, -1});
    c.reset({0, .006f, 0}, {100, 0, 100}, false); c.step(.05f, {}, corner);
    require(c.state().position.x < .781f && c.state().position.z < .781f, "Corner contact crossed a second plane");
}

void brakingBackwardAndSmoothTurning()
{
    World world = floor(); Locomotion c; c.reset({0, 0, 0});
    LocomotionInput input; input.wishMove = {0, 0, 1};
    run(c, world, input, 60);
    require(c.state().velocity.z > 3.3f && c.state().velocity.z < 3.6f,
        "The first half-second must respond promptly without skipping the walking range");
    c.reset({0, .006f, 0}, {0, 0, 40}, false);
    input.wishMove = {0, 0, -1}; input.backwardRequested = true;
    input.referenceForward = {0, 0, 1};
    run(c, world, input, 60);
    require(c.state().braking && !c.state().backward && near(c.state().velocity.z, 27, .02f),
        "Opposite input must brake actual forward momentum before reversing");
    require(glm::dot(c.state().forward, glm::vec3(0, 0, 1)) > .999f,
        "Braking must hold the body's facing instead of turning to the reverse input");
    run(c, world, input, 240);
    require(!c.state().braking && c.state().backward && near(c.state().velocity.z, -2.3f, .02f),
        "Held backward input must become a capped backward walk after stopping");
    require(glm::dot(c.state().forward, input.referenceForward) > .999f,
        "Backward walking must face the camera reference instead of its velocity");
    run(c, world, {}, 60);
    require(glm::length(c.state().relativeVelocity) < .01f,
        "Releasing a walking input must settle promptly instead of drifting");
    require(c.state().forward.z > .999f, "Coasting backward must not rotate the body through 180 degrees");

    c.reset({0, .006f, 0}, {0, 0, 2.3f}, false);
    input = {}; input.wishMove = {0, 0, -1}; input.backwardRequested = true;
    run(c, world, input, 1);
    require(c.state().braking && c.state().velocity.z > 0 && c.state().forward.z > .999f,
        "Low-speed reversal must still use a short brake instead of snapping velocity");

    Locomotion lowRate, highRate; World lowWorld = floor(), highWorld = floor();
    lowRate.reset({0, .006f, 0}, {0, 0, 40}, false);
    highRate.reset({0, .006f, 0}, {0, 0, 40}, false);
    input = {}; input.wishMove = glm::normalize(glm::vec3(1, 0, 1));
    const glm::vec3 initialVelocity = highRate.state().velocity;
    run(highRate, highWorld, input, 1);
    require(glm::length(highRate.state().velocity - initialVelocity) < .4f &&
        highRate.state().forward.z > .999f,
        "A camera-direction change must steer smoothly without a one-frame heading jump");
    run(highRate, highWorld, input, 119);
    run(lowRate, lowWorld, input, 30, 1.0f / 30);
    require(glm::length(lowRate.state().position - highRate.state().position) < .002f &&
        glm::length(lowRate.state().forward - highRate.state().forward) < .0001f,
        "Steering and facing smoothing must be independent of render/input frame rate");
    require(glm::length(highRate.state().velocity) > 39.9f && highRate.state().velocity.x > 20,
        "Smooth steering should retain speed and respond meaningfully within one second");
}

void slopesAirAndPlatforms()
{
    World slope; slope.add({0, 0, 0}, {0, 1, .45f}); Locomotion c; c.reset({0, 0, 0});
    run(c, slope, {}, 1); const glm::vec3 planted = c.state().position;
    run(c, slope, {}, 600);
    require(glm::length(c.state().position - planted) < .002f && glm::length(c.state().velocity) < .001f,
        "Idle feet/capsule must not drift on walkable slope");
    const glm::vec3 downhill = glm::normalize(glm::vec3(0, -.45f, 1));
    c.reset(planted, downhill * 60.0f, false); run(c, slope, {}, 120);
    require(glm::length(c.state().velocity) > 60.5f, "Downhill gravity must accelerate above runVmax even while coasting");
    World uphill; uphill.add({0, 0, 0}, {0, 1, -std::tan(glm::radians(15.0f))});
    LocomotionInput climb; climb.wishMove = {0, 0, 1};
    c.reset({0, 0, 0}); run(c, uphill, climb, 240);
    require(c.state().grounded && c.state().position.z > 4.5f && c.state().position.y > 1.2f &&
        c.state().velocity.z > 4.5f, "Low-speed traction must let player start uphill on a15degree ramp");
    const glm::vec3 uphillDirection(0, std::sin(glm::radians(15.0f)), std::cos(glm::radians(15.0f)));
    c.reset({0, .015f, 0}, uphillDirection * 60.0f, false); run(c, uphill, climb, 120);
    require(c.state().grounded && glm::length(c.state().velocity) > 55.0f &&
        glm::length(c.state().velocity) < 55.7f, "High-speed uphill momentum must still lose full slope gravity");
    World flat = floor(); c.reset({0, 8, 0}, {50, -30, 0}, false); run(c, flat, {}, 60);
    require(c.state().grounded && c.state().velocity.x > 47, "Landing must retain horizontal momentum except for ordinary coasting friction");
    require(c.state().landingSequence == 1 && c.state().lastLandingImpact > 30,
        "Landing event must survive later physics snapshots");
    c.reset({0, .018f, 0}, {0, -1, 0}, false); run(c, flat, {}, 1);
    require(c.state().landingSequence == 1 && c.state().lastLandingImpact > .9f,
        "Ground-probe landing must publish impact before tangent projection");
    World empty; c.reset({0, 100, 0}, {40, 0, 0}, false); run(c, empty, {}, 120);
    require(near(c.state().velocity.x, 40) && near(c.state().velocity.y, -18, .02f), "Flight must preserve momentum and applygravity");
    World platform = floor(); platform.planes[0].velocity = {2, 0, 0}; c.reset({0, 0, 0});
    run(c, platform, {}, 120);
    require(near(c.state().position.x, 2, .03f) && glm::length(c.state().relativeVelocity) < .01f,
        "Idle player must move with platform without relative sliding");
    platform.planes[0].velocity = {8, 0, 0}; run(c, platform, {}, 1);
    require(glm::length(c.state().relativeVelocity) < .01f && near(c.state().velocity.x, 8, .01f),
        "Accelerating platform must not slide under anchored idlefeet");
    LocomotionInput jump; jump.jumpPressed = true; c.step(1.0f / 120, jump, platform);
    require(!c.state().grounded && c.state().velocity.x > 7.99f, "Jump must inherit current platform velocity");
    World rotating = floor(); c.reset({2, 0, 0}); run(c, rotating, {}, 1);
    const auto local = c.state().support.anchor.localPoint; rotating.planes[0].angularVelocity = .5f;
    run(c, rotating, {}, 120);
    const glm::vec3 expected = glm::vec3(rotating.transform(rotating.planes[0]) * glm::vec4(local, 1));
    require(glm::length(horizontal(c.state().position - expected)) < .005f,
        "Idle body did not follow rotating localanchor");
    const auto rotatedForward = glm::mat3(rotating.transform(rotating.planes[0])) * glm::vec3(0, 0, 1);
    require(glm::dot(c.state().forward, rotatedForward) > .999f, "Idle heading did not follow platformrotation");
    const auto angularVelocity = c.state().support.surfaceVelocity; c.step(1.0f / 120, jump, rotating);
    require(glm::length(horizontal(c.state().velocity - angularVelocity)) < .01f,
        "Jump must inherit tangential velocity of rotatingplatform");
    World crest; auto& top = crest.add({0, 0, 0}, {0, 1, 0}); top.hi.z = 1;
    auto& falling = crest.add({0, 0, 1}, {0, 1, 1}); falling.lo.z = 1;
    c.reset({0, .006f, .9f}, {0, 0, 30}, false); run(c, crest, {}, 4);
    require(!c.state().grounded && c.state().position.y > -.05f,
        "Highspeed crest must allow launch instead ofinfinite downwardgroundadhesion");
}

void streamingAndInvalidInputs()
{
    World distant; distant.add({0, 200, 0}, {0, 1, 0}); Locomotion c; c.reset({0, 0, 0});
    LocomotionInput input; input.collisionReady = false; c.step(1.0f / 60, input, distant);
    require(!c.state().spawnPending && c.state().position.y > 200 && c.state().waitingForCollision,
        "Spawn search must publish discoveredheight beforecorridor isready");
    input.collisionReady = true; c.step(1.0f / 60, input, distant);
    require(!c.state().waitingForCollision && c.state().grounded, "Ready spawn never resumed");
    World empty; c.reset({0, 10, 0}); run(c, empty, {}, 120);
    require(c.state().spawnPending && c.state().position.y == 10, "Missing terrain must not cause spawnfreefall");
    c.reset({0, 10, 0}, {40, 0, 0}, false); input.collisionReady = false; run(c, empty, input, 120);
    require(c.state().position.x == 0 && c.state().velocity.x == 40, "Streamingwait must preserve but notintegrate momentum");
    c.settings.maximumRunSpeed = std::numeric_limits<float>::quiet_NaN(); input.collisionReady = true;
    input.wishMove = {std::numeric_limits<float>::infinity(), 0, 0}; c.step(1.0f / 60, input, empty);
    require(c.settings.maximumRunSpeed == 40 && c.state().velocity.x == 40, "Nonfinite settings/input escapedguards");
    const auto position = c.state().position; c.step(std::numeric_limits<float>::quiet_NaN(), input, empty);
    require(c.state().position == position, "Nonfinite delta must not advance");
    World flat = floor(); c.reset({100, .006f, 0}, {}, false); input = {};
    input.usePoseFootProbes = true; input.poseProbeReferencePosition = {0, .006f, 0};
    input.poseFootProbePositions = {{glm::vec3(.2f, 0, .4f), glm::vec3(-.2f, 0, .4f)}};
    c.step(1.0f / 120, input, flat);
    require(c.state().footProbes[0].valid && near(c.state().footProbes[0].surface.point.x, 100.2f, .001f),
        "Prospective footprobes must follow current root instead of stale renderroot");

    // A planted foot can remain on the preceding chunk after the root and the
    // next landing target have crossed its boundary. Do not rebase that lock.
    World chunks;
    chunks.add({0, 0, 0}, {0, 1, 0}).hi.x = 0;
    chunks.add({0, 0, 0}, {0, 1, 0}).lo.x = 0;
    c.reset({.1f, .006f, 0}, {}, false); input = {};
    input.usePoseFootProbes = true; input.poseProbeReferencePosition = {0, .006f, 0};
    input.poseFootProbePositions = {{glm::vec3(-.08f, 0, 0), glm::vec3(.08f, 0, .2f)}};
    input.poseFootProbeLocked[0] = true;
    c.step(1.0f / 120, input, chunks);
    require(c.state().footProbes[0].valid && c.state().footProbes[0].surface.anchor.id == 1 &&
        near(c.state().footProbes[0].surface.point.x, -.08f, .0001f),
        "Locked foot probe must stay on its previous chunk instead of following the root");
    require(c.state().footProbes[1].valid && c.state().footProbes[1].surface.anchor.id == 2 &&
        near(c.state().footProbes[1].surface.point.x, .18f, .0001f),
        "An airborne foot must still probe ahead of the current physics root");

    // A world lock is insufficient on a moving narrow support: transport the
    // local anchor before the existing raycast, including support rotation.
    World mover;
    auto& board = mover.add({0, 0, 0}, {0, 1, 0});
    board.lo = {-.3f, -1, -.3f}; board.hi = {.3f, 1, .3f};
    input.poseFootProbePositions[0] = {.2f, 0, .1f};
    input.poseFootProbeAnchors[0] = {1, {.2f, 0, .1f}, {0, 1, 0}};
    board.translation = {2, .5f, 3}; board.angle = .7f;
    const auto expectedFoot = glm::vec3(mover.transform(board) * glm::vec4(.2f, 0, .1f, 1));
    c.reset(board.translation + glm::vec3(0, .006f, 0), {}, false);
    c.step(1.0f / 120, input, mover);
    require(c.state().footProbes[0].valid &&
        glm::length(c.state().footProbes[0].surface.point - expectedFoot) < .0001f,
        "A locked probe must follow translation and rotation of its own narrow support");
}

void hands()
{
    World world;
    auto& wall = world.add({0, 0, .5f}, {0, 0, -1}); wall.hi.y = 2;
    auto& top = world.add({0, 2, 0}, {0, 1, 0}); top.lo.z = .5f;
    // Top is a bounded surface, not an infinite solid above the player's head.
    top.collision = false;
    Locomotion c; c.reset({0, .32f, .26f}, {}, false); LocomotionInput input; input.grabHeld = true;
    run(c, world, input, 90);
    require(c.state().hands[0].valid && c.state().hands[1].valid && c.state().mode == LocomotionMode::Hanging,
        "Reachable fullledge must permit twohandhanging");
    require(c.state().position.y > .2f, "Hanging character fell throughits handconstraints");
    require(c.state().hands[0].point.x > 0 && c.state().hands[1].point.x < 0,
        "Hand indices must match actualrig anatomicalLeft+X/Right-X");
    for (auto& p : world.planes) p.velocity = {3, 0, 0};
    run(c, world, input, 1);
    require(c.state().velocity.x > 2.9f, "Moving grip acceleration was not inherited");
    input.releasePressed = true; c.step(1.0f / 120, input, world);
    require(!c.state().hands[0].valid && !c.state().hands[1].valid, "Manualrelease immediately regrabbedledge");
    require(c.state().velocity.x > 2.9f, "Handrelease discarded movinggripvelocity");
    for (auto& p : world.planes) { p.velocity = glm::vec3(0); p.translation = glm::vec3(0); }
    world.planes[1].hi.x = 0; c.reset({0, .32f, .26f}, {}, false); input.releasePressed = false; run(c, world, input, 30);
    require(c.state().hands[0].valid != c.state().hands[1].valid, "Narrowledge must support onehand hanging");
    world.planes[1].alive = false; c.step(1.0f / 120, input, world);
    require(!c.state().hands[0].valid && !c.state().hands[1].valid, "Deletedledge must invalidatehandanchors");
}
}

int main()
{
    try
    {
        accelerationAndMomentum(); collisionAndNoCharge(); brakingBackwardAndSmoothTurning();
        slopesAirAndPlatforms(); streamingAndInvalidInputs(); hands();
        std::cout << "Character locomotion passed: 40m/s in 15s, responsive start, braking/backward, smooth steering, CCD/sliding, slopes, air, platforms, streaming, hands, finite guards\n";
    }
    catch (const std::exception& e) { std::cerr << "Character locomotion failed: " << e.what() << '\n'; return 1; }
}
