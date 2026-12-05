#include "EnduranceLocomotion.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <vector>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/constants.hpp>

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
    { return sweep(from, to, radius, height, -1.0f, hit); }
    bool sweepGroundSupport(const glm::vec3& from, const glm::vec3& to, float radius, float height,
        float minimumNormalY, Ge::SurfaceHit& hit) override
    { return sweep(from, to, radius, height, minimumNormalY, hit); }
    bool sweep(const glm::vec3& from, const glm::vec3& to, float radius, float height,
        float minimumNormalY, Ge::SurfaceHit& hit)
    {
        ++sweeps;
        bool found = false; float closest = 1.00001f;
        for (const auto& p : planes)
        {
            if (!p.alive || !p.collision) continue;
            const glm::vec3 n = normal(p);
            if (n.y < minimumNormalY) continue;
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
{ for (unsigned i = 0; i < frames; ++i) { world.advance(dt); c.step(dt, input, world); input.movePressed = false; } }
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

void brakingAndSmoothTurning()
{
    World world = floor(); Locomotion c; c.reset({0, 0, 0});
    LocomotionInput input; input.wishMove = {0, 0, 1};
    run(c, world, input, 60);
    require(c.state().velocity.z > 3.3f && c.state().velocity.z < 3.6f,
        "The first half-second must respond promptly without skipping the walking range");
    c.reset({0, .006f, 0}, {0, 0, 40}, false);
    input.wishMove = {0, 0, -1}; input.movePressed = true;
    run(c, world, input, 60);
    require(c.state().braking && near(c.state().velocity.z, 27, .02f),
        "Opposite input must brake actual forward momentum before reversing");
    require(glm::dot(c.state().forward, glm::vec3(0, 0, 1)) > .999f,
        "Braking must hold the body's facing instead of turning to the reverse input");
    run(c, world, input, 240);
    require(!c.state().braking && glm::length(c.state().velocity) < .001f &&
        c.state().inputAmount == 0.0f, "Holding a brake must settle in idle without restarting in the opposite direction");
    const auto stopped = c.state().position;
    input.movePressed = false;
    run(c, world, input, 240);
    require(glm::length(c.state().position - stopped) < .001f,
        "Held brake crept or reversed after reaching idle");
    run(c, world, {}, 1); // A new press starts ordinary locomotion toward that world direction.
    input.movePressed = true; run(c, world, input, 120);
    require(c.state().velocity.z < -6 && c.state().forward.z < -.999f,
        "A fresh opposite press at idle must turn and use normal acceleration, never capped backward walking");
    run(c, world, {}, 180);
    require(glm::length(c.state().relativeVelocity) < .01f,
        "Releasing a walking input must settle promptly instead of drifting");
    require(c.state().forward.z < -.999f, "Coasting must retain the new forward travel orientation");

    c.reset({0, .006f, 0}, {0, 0, 2.3f}, false);
    input = {}; input.wishMove = {0, 0, -1}; input.movePressed = true;
    run(c, world, input, 1);
    require(c.state().braking && c.state().velocity.z > 0 && c.state().forward.z > .999f,
        "Low-speed reversal must still use a short brake instead of snapping velocity");

    // The caller maps all four keys through the camera first. In particular S
    // with the camera turned 180 degrees produces the same +Z intention as W
    // behind the character; it must preserve a forward sprint, not cap/reverse it.
    for (float angle : {0.0f, glm::half_pi<float>(), glm::pi<float>(), -glm::half_pi<float>()})
    {
        const glm::vec3 cameraForward(std::sin(angle), 0, std::cos(angle));
        const glm::vec3 cameraRight(std::cos(angle), 0, -std::sin(angle));
        const glm::vec3 ahead(0, 0, 1);
        input = {}; input.wishMove = cameraForward * glm::dot(ahead, cameraForward) +
            cameraRight * glm::dot(ahead, cameraRight); input.movePressed = true;
        c.reset({0, .006f, 0}, {0, 0, 40}, false); run(c, world, input, 60);
        require(!c.state().braking && c.state().velocity.z > 39.9f,
            "Camera-relative forward travel was mistaken for a braking key");
        input.wishMove = -input.wishMove; input.movePressed = true;
        run(c, world, input, 300);
        require(glm::length(c.state().relativeVelocity) < .001f,
            "An opposite camera-relative direction must stop and wait for another press");
        run(c, world, {}, 1);
        run(c, world, input, 120);
        require(c.state().forward.z < -.999f && c.state().velocity.z < -6,
            "Changing camera angle created a special reverse gait instead of turning into normal locomotion");
    }
    // Edge consumption must not depend on how many fixed ticks a render/input
    // update spans, and a press during braking is not a queued reverse command.
    for (float dt : {1.0f / 30, 1.0f / 60, 1.0f / 120})
    {
        World frameWorld = floor(); Locomotion frameController;
        frameController.reset({0, .006f, 0}, {0, 0, 20}, false);
        input = {}; input.wishMove = {0, 0, -1}; input.movePressed = true;
        run(frameController, frameWorld, input, static_cast<unsigned>(std::lround(2 / dt)), dt);
        require(glm::length(frameController.state().velocity) < .001f,
            "A substep replayed the braking press as a fresh reversal");
        run(frameController, frameWorld, {}, 1, dt);
        run(frameController, frameWorld, input, static_cast<unsigned>(std::lround(1 / dt)), dt);
        require(frameController.state().forward.z < -.999f && frameController.state().velocity.z < -6,
            "Fresh opposite input did not turn and accelerate normally at a different update frequency");
    }

    c.reset({0, .006f, 0}, {20, 0, 0}, false);
    input = {}; input.wishMove = {-1, 0, 0}; input.movePressed = true;
    run(c, world, input, 300);
    require(glm::length(c.state().velocity) < .001f,
        "A lateral brake resumed movement when physical velocity and visual facing differed");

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

void facingTracksTravel()
{
    auto error = [](const LocomotionState& state)
    {
        return glm::degrees(std::acos(std::clamp(glm::dot(state.forward,
            glm::normalize(horizontal(state.relativeVelocity))), -1.0f, 1.0f)));
    };
    for (const float dt : {1.0f / 30, 1.0f / 60, 1.0f / 120})
    {
        World world = floor(); Locomotion c;
        c.reset({0, .006f, 0}, {0, 0, 40}, false);
        LocomotionInput turn; turn.wishMove = {1, 0, 0};
        for (unsigned frame = 0; frame < unsigned(std::lround(1 / dt)); ++frame)
        {
            run(c, world, turn, 1, dt);
            require(near(glm::length(c.state().relativeVelocity), 40, .005f),
                "Following the body's heading must not alter ground turning momentum");
            if ((frame + 1) * dt >= .3f)
                require(error(c.state()) < 2.0f,
                    "The body visibly lags its actual travel direction during a sustained40m/s turn");
        }
        // A new direction from rest still turns progressively, rather than
        // snapping the visual model to the requested camera-relative heading.
        c.reset({0, .006f, 0}, {}, false);
        turn.wishMove = {0, 0, -1}; turn.movePressed = true;
        run(c, world, turn, 1, dt);
        require(c.state().forward.z > .97f && c.state().velocity.z < 0,
            "A low-speed half-turn snapped the body to its new heading");

        World slope; const glm::vec3 normal = glm::normalize(glm::vec3(0, 1, .15f));
        slope.add({0, 0, 0}, normal);
        c.reset({0, .01f, 0}, glm::normalize(glm::vec3(0, -.15f, 1)) * 40.0f, false);
        turn = {}; turn.wishMove = {1, 0, 0};
        run(c, slope, turn, unsigned(std::lround(1 / dt)), dt);
        require(c.state().grounded && error(c.state()) < 2.0f &&
            std::abs(glm::dot(c.state().relativeVelocity, normal)) < .001f,
            "Ground-facing correction lost slope tangency or followed the inclined3D velocity instead of yaw");

        World wall = floor(); wall.add({.5f, 0, 0}, {-1, 0, 0});
        c.reset({0, .006f, 0}, {20, 0, 30}, false);
        turn.wishMove = glm::normalize(glm::vec3(-20, 0, -30)); turn.movePressed = true;
        run(c, wall, turn, unsigned(std::lround(.35f / dt)), dt);
        require(c.state().braking && std::abs(c.state().velocity.x) < .01f &&
            c.state().velocity.z > 10 && error(c.state()) < 2.0f,
            "Braking against an oblique wall must face the surviving tangent velocity, not the reverse input");
        run(c, wall, turn, unsigned(std::lround(2 / dt)), dt);
        const auto stoppedForward = c.state().forward;
        turn.movePressed = false; run(c, wall, turn, unsigned(std::lround(.5f / dt)), dt);
        require(glm::length(c.state().velocity) < .001f &&
            glm::length(c.state().forward - stoppedForward) < .0001f,
            "A held brake rotated the idle body after its velocity reached zero");
    }
}

void airSteeringAndMomentum()
{
    glm::vec3 referencePosition(0), referenceVelocity(0);
    for (const float dt : {1.0f / 30, 1.0f / 60, 1.0f / 120})
    {
        World world; Locomotion c, ballistic;
        c.reset({0, 1000, 0}, {0, 12, 40}, false);
        ballistic.reset({0, 1000, 0}, {0, 12, 40}, false);
        LocomotionInput turn; turn.wishMove = {1, 0, 0};
        const unsigned seconds = unsigned(std::lround(1 / dt));
        for (unsigned frame = 0; frame < seconds; ++frame)
        {
            const auto before = horizontal(c.state().velocity);
            run(c, world, turn, 1, dt); run(ballistic, world, {}, 1, dt);
            require(glm::length(horizontal(c.state().velocity) - before) <= 18 * dt + .001f,
                "Air steering exceeded its lateral acceleration bound");
            require(near(glm::length(horizontal(c.state().velocity)), 40, .005f) &&
                near(c.state().position.y, ballistic.state().position.y, .001f) &&
                near(c.state().velocity.y, ballistic.state().velocity.y, .001f),
                "Air steering boosted horizontal energy or changed the ballistic vertical arc");
        }
        const float bearing = std::atan2(c.state().velocity.x, c.state().velocity.z);
        require(bearing > .43f && bearing <= .451f && !c.state().braking,
            "High-speed air control failed to offer the expected bounded lateral correction");
        if (dt == 1.0f / 30) { referencePosition = c.state().position; referenceVelocity = c.state().velocity; }
        else require(glm::length(c.state().position - referencePosition) < .002f &&
            glm::length(c.state().velocity - referenceVelocity) < .002f,
            "Air steering depends on render/input frame rate rather than fixed physics time");
        const auto steered = horizontal(c.state().velocity);
        run(c, world, {}, seconds, dt);
        require(glm::length(horizontal(c.state().velocity) - steered) < .001f,
            "Releasing air control did not preserve the chosen flight momentum");

        for (const float initialSpeed : {40.0f, 70.0f})
        {
            c.reset({0, 1000, 0}, {0, 0, initialSpeed}, false);
            turn.wishMove = {0, 0, -1}; run(c, world, turn, seconds, dt);
            require(near(glm::length(horizontal(c.state().velocity)), initialSpeed, .005f) &&
                c.state().velocity.z > .89f * initialSpeed && !c.state().braking,
                "Opposite air input braked, snapped a half-turn or clamped existing overspeed");
        }
        c.reset({0, 1000, 0}, {0, 0, 40}, false);
        turn.wishMove = {.25f, 0, 0}; run(c, world, turn, seconds, dt);
        require(near(std::atan2(c.state().velocity.x, c.state().velocity.z), .1125f, .001f),
            "Partial analog input did not scale air turning authority");
        c.reset({0, 1000, 0}, {}, false);
        turn.wishMove = {1, 0, 1}; run(c, world, turn, seconds, dt);
        require(near(glm::length(horizontal(c.state().velocity)), 4, .002f),
            "Jumping from rest did not retain gentle air acceleration or diagonal input boosted it");
        run(c, world, turn, seconds * 2, dt);
        require(near(glm::length(horizontal(c.state().velocity)), 6, .002f),
            "Low-speed air control escaped its gentle horizontal speed cap");
        c.reset({0, 1000, 0}, {}, false);
        turn.wishMove = {0, 0, .5f}; run(c, world, turn, seconds * 3, dt);
        require(near(c.state().velocity.z, 3, .002f),
            "Partial analog air acceleration did not respect its scaled speed cap");

        // A real takeoff must retain exactly the same20m vertical trajectory
        // while the player bends its high-speed horizontal path.
        World flat = floor(); Locomotion jump, straight;
        jump.reset({0, .006f, 0}, {0, 0, 40}, false);
        straight.reset({0, .006f, 0}, {0, 0, 40}, false);
        turn = {}; turn.wishMove = {1, 0, 0}; turn.jumpPressed = true;
        LocomotionInput untouched; untouched.jumpPressed = true;
        float apex = .006f;
        for (unsigned frame = 0; frame < seconds * 2; ++frame)
        {
            jump.step(dt, turn, flat); straight.step(dt, untouched, flat);
            turn.jumpPressed = untouched.jumpPressed = false;
            apex = (std::max)(apex, jump.state().position.y);
            require(near(jump.state().position.y, straight.state().position.y, .001f) &&
                near(jump.state().velocity.y, straight.state().velocity.y, .001f),
                "Directional correction changed the intentional jump's ascent or descent");
        }
        require(near(apex - .006f, 20, .012f), "Air control altered the20m jump height");
    }
    World world; Locomotion disabled;
    disabled.settings.airTurnAcceleration = 0;
    disabled.reset({0, 1000, 0}, {0, 0, 40}, false);
    LocomotionInput input; input.wishMove = {1, 0, 0}; run(disabled, world, input, 120);
    require(near(disabled.state().velocity.x, 0, .001f) && near(disabled.state().velocity.z, 40, .001f),
        "Disabling air turning still redirected high-speed momentum");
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

void permissiveGroundSupport()
{
    for (const float dt : {1.0f / 30, 1.0f / 60, 1.0f / 120})
    {
        Locomotion c;
        World smallDrop;
        smallDrop.add({0, 0, 0}, {0, 1, 0}).hi.z = 0;
        smallDrop.add({0, -.22f, 0}, {0, 1, 0}).lo.z = 0;
        c.reset({0, .006f, -.4f}, {0, 0, 6}, false);
        for (int frame = 0; frame < int(std::round(.25f / dt)); ++frame)
        {
            run(c, smallDrop, {}, 1, dt);
            require(c.state().grounded, "A small downward terrain step unnecessarily entered airborne animation");
        }
        require(c.state().position.z > .4f && near(c.state().position.y, -.214f, .002f),
            "The capsule failed to follow a nearby support within the permissive snap distance");

        World deepDrop;
        deepDrop.add({0, 0, 0}, {0, 1, 0}).hi.z = 0;
        deepDrop.add({0, -1, 0}, {0, 1, 0}).lo.z = 0;
        c.reset({0, .006f, -.4f}, {0, 0, 6}, false);
        run(c, deepDrop, {}, static_cast<unsigned>(std::round(.25f / dt)), dt);
        require(!c.state().grounded && c.state().position.y > -.75f,
            "Permissive ground support snapped down a real ledge beyond its bounded reach");

        World edge = floor(); edge.planes[0].hi.x = 0;
        c.reset({.27f, .006f, 0}, {}, false);
        run(c, edge, {}, static_cast<unsigned>(std::round(.25f / dt)), dt);
        require(c.state().grounded && near(c.state().position.x, .27f, .0001f) &&
            near(c.state().position.y, .006f, .001f),
            "Footprint fallback failed to retain a nearby edge without shifting the body sideways");
        c.settings.groundSupportMargin = 0;
        c.reset({.27f, .006f, 0}, {}, false);
        run(c, edge, {}, static_cast<unsigned>(std::round(.25f / dt)), dt);
        require(!c.state().grounded && c.state().position.y < -.4f,
            "Ground support radius is not independently configurable from the collision capsule");
        c.settings.groundSupportMargin = .08f;
        c.reset({.33f, .006f, 0}, {}, false);
        run(c, edge, {}, static_cast<unsigned>(std::round(.25f / dt)), dt);
        require(!c.state().grounded && c.state().position.y < -.4f,
            "Footprint expansion invented support beyond its lateral margin");

        World flat = floor(); c.reset({0, .05f, 0}, {0, -.1f, 0}, false);
        run(c, flat, {}, 1, dt);
        require(c.state().grounded && near(c.state().position.y, .006f, .001f),
            "A descending foot close to the ground failed to reacquire support");
        // A slight normal change at speed is terrain roughness, while a strong
        // convex turn must still launch the character with its existing momentum.
        LocomotionInput ahead; ahead.wishMove = {0, 0, 1};
        c.reset({0, .006f, 0}, {0, 0, 40}, false); run(c, flat, ahead, 1, dt);
        flat.planes[0].point.z = c.state().position.z;
        flat.planes[0].normal = glm::normalize(glm::vec3(0, 1, .025f));
        run(c, flat, ahead, 1, dt);
        require(c.state().grounded,
            "A small ground-normal change at full speed incorrectly launched a running character");
        flat.planes[0].point = {0, c.state().position.y - .006f, c.state().position.z};
        flat.planes[0].normal = glm::normalize(glm::vec3(0, 1, .45f));
        run(c, flat, ahead, 1, dt);
        require(!c.state().grounded,
            "Ground-normal tolerance suppressed a real high-speed convex crest launch");

        // Reproduces the generated terrain's one-metre triangle transition at
        // x=15: macro heights .25119 -> .29859 -> .15137 at z=-1. Capsule contact
        // rounds the top before it meets the descending normal. The real Bullet
        // trace gives this incoming velocity, about 2.17 m/s normal separation.
        World smallCrest;
        smallCrest.add({0, 0, 0}, {-.545218f / 11.13366f, 1, 0});
        c.reset({0, .006f, 0}, {11.13366f, .545218f, -.208903f}, false);
        run(c, smallCrest, {}, 1, dt);
        require(c.state().grounded, "Small crest regression requires an initial running contact");
        const auto descendingNormal = glm::normalize(glm::vec3(.145570f, .987174f, -.065555f));
        const float separation = glm::dot(c.state().velocity, descendingNormal);
        require(separation > 2.1f && separation < 2.3f,
            "Small crest fixture no longer represents the generated terrain's measured separation");
        smallCrest.planes[0].point = c.state().position - glm::vec3(0, .006f, 0);
        smallCrest.planes[0].normal = descendingNormal;
        run(c, smallCrest, {}, 1, dt);
        require(c.state().grounded && c.state().airborneSeconds == 0,
            "A modest one-metre terrain facet change interrupted a running ground contact");
    }
}

void jumpHeightAndCeilings()
{
    for (float dt : {1.0f / 30, 1.0f / 60, 1.0f / 120})
        for (float gravity : {18.0f, 9.81f})
        {
            World world = floor(); Locomotion c;
            c.settings.gravity = gravity;
            c.reset({0, .006f, 0}, {12, 0, 0}, false);
            const float departure = c.state().position.y;
            float apex = departure;
            bool sawAir = false, sawPredictedLanding = false;
            LocomotionInput input; input.jumpPressed = true;
            for (unsigned frame = 0; frame < static_cast<unsigned>(std::lround(8 / dt)); ++frame)
            {
                world.advance(dt); c.step(dt, input, world); input.jumpPressed = false;
                apex = (std::max)(apex, c.state().position.y);
                sawAir |= !c.state().grounded;
                sawPredictedLanding |= !c.state().grounded && c.state().velocity.y < 0 &&
                    c.state().landingPredicted && c.state().predictedLandingSeconds < 1.0f;
                if (sawAir && c.state().grounded) break;
            }
            require(near(apex - departure, 20.0f, .012f),
                "Jump apex does not reach its configured20m above departure independently of gravity/update rate");
            require(sawAir && sawPredictedLanding && c.state().grounded && c.state().landingSequence == 1 &&
                c.state().lastLandingImpact > 15.0f && near(c.state().position.y, departure, .02f),
                "High jump failed to predict and physically complete its descent and landing");
            require(c.state().velocity.x > 11.5f && c.state().position.x > 30,
                "Vertical jump-height setting replaced the character's existing horizontal momentum");
        }

    World ceiling = floor(); ceiling.add({0, 6, 0}, {0, -1, 0});
    Locomotion c; c.reset({0, .006f, 0}, {}, false);
    LocomotionInput input; input.jumpPressed = true;
    float apex = 0; bool hitCeiling = false, sawAir = false;
    for (unsigned frame = 0; frame < 600; ++frame)
    {
        c.step(1.0f / 120, input, ceiling); input.jumpPressed = false;
        apex = (std::max)(apex, c.state().position.y);
        sawAir |= !c.state().grounded;
        hitCeiling |= c.state().wallNormal.y < -.5f && c.state().wallImpact > 5;
        if (sawAir && c.state().grounded) break;
    }
    require(hitCeiling && apex > 4.1f && apex < 4.31f && c.state().grounded && c.state().landingSequence == 1,
        "20m jump bypassed a low ceiling or failed to fall after the collision");

    World platform = floor(); platform.planes[0].velocity = {5, 2, 0};
    c.reset({0, 0, 0}); run(c, platform, {}, 1);
    input.jumpPressed = true; c.step(1.0f / 120, input, platform);
    const float expectedVertical = std::sqrt(2.0f * c.settings.gravity * c.settings.jumpHeight) + 2.0f -
        .5f * c.settings.gravity / 120.0f;
    require(!c.state().grounded && near(c.state().velocity.x, 5, .001f) &&
        near(c.state().velocity.y, expectedVertical, .001f),
        "Jump-height conversion discarded the moving platform's inherited velocity");

    c.settings.jumpHeight = 0;
    c.reset({0, .006f, 0}, {}, false); c.step(1.0f / 120, input, ceiling);
    require(c.state().grounded && c.state().jumpSequence == 0,
        "A disabled zero-height jump still published a takeoff event");
}

void airborneTelemetryAndPrediction()
{
    World flat = floor(); Locomotion c;
    c.settings.jumpHeight = 1.5625f; // Short-jump fixture: legacy 7.5 m/s ballistic height.
    c.reset({0, .006f, 0}, {8, 0, 0}, false);
    LocomotionInput jump; jump.jumpPressed = true;
    c.step(1.0f / 120, jump, flat);
    require(c.state().jumpSequence == 1 && !c.state().grounded &&
        c.state().airborneSeconds > 0 && near(c.state().takeoffSpeed, 8),
        "Intentional takeoff did not publish its persistent event and horizontal speed");
    require(c.state().velocity.y > 0 && c.state().landingPredicted &&
        c.state().predictedLandingSeconds > .7f && c.state().predictedLandingSeconds < .9f,
        "A short ascending jump did not announce its future ground early enough for animation planning");
    run(c, flat, {}, 42);
    require(c.state().jumpSequence == 1 && c.state().airborneSeconds > .35f &&
        c.state().fallDistance < .01f, "Rising flight was mistaken for a fall or repeated a jump event");
    run(c, flat, {}, 25);
    require(c.state().velocity.y < 0 && c.state().fallDistance > .1f &&
        c.state().landingPredicted && c.state().predictedLandingSeconds > 0 &&
        c.state().predictedLandingSeconds < .4f && c.state().groundDistance > 0,
        "Descending jump did not predict its nearby physical landing");
    run(c, flat, {}, 80);
    require(c.state().grounded && c.state().airborneSeconds == 0 && !c.state().landingPredicted &&
        c.state().predictedLandingSeconds < 0 && c.state().groundDistance < 0 && c.state().landingSequence == 1,
        "Landing retained stale airborne prediction data or lost its event");

    // A future floor on the ballistic path can be absent directly beneath the
    // current feet. Prediction must follow the flight rather than one down ray.
    World ahead;
    auto& shelf = ahead.add({0, 0, 0}, {0, 1, 0}); shelf.lo.x = 3.5f; shelf.hi.x = 8;
    c.reset({0, 3, 0}, {12, -4, 0}, false); c.step(1.0f / 120, {}, ahead);
    require(c.state().landingPredicted && c.state().predictedLandingSeconds > .3f &&
        c.state().predictedLandingSeconds < .5f && c.state().jumpSequence == 0,
        "Ballistic landing prediction missed an approaching shelf or invented an intentional jump");

    World blocked = floor(); blocked.add({1, 0, 0}, {-1, 0, 0});
    c.reset({0, 6, 0}, {20, -10, 0}, false); c.step(1.0f / 120, {}, blocked);
    require(!c.state().landingPredicted,
        "Landing prediction looked through a wall to an unreachable future floor");
    World ceiling = floor(); ceiling.add({0, 2.5f, 0}, {0, -1, 0});
    c.reset({0, .3f, 0}, {0, 7.5f, 0}, false); c.step(1.0f / 120, {}, ceiling);
    require(!c.state().landingPredicted, "A ceiling was accepted as a landing surface");

    c.reset({0, 3, 0}, {0, -8, 0}, false); c.step(1.0f / 120, {}, flat);
    require(c.state().landingPredicted, "Expected a near-floor landing forecast before streaming test");
    const auto beforePause = c.state();
    LocomotionInput waiting; waiting.collisionReady = false; c.step(.1f, waiting, flat);
    require(!c.state().landingPredicted && c.state().predictedLandingSeconds < 0 &&
        c.state().airborneSeconds == beforePause.airborneSeconds && c.state().position == beforePause.position,
        "Streaming pause left a stale landing forecast or advanced the flight clock");
    c.step(1.0f / 120, {}, flat);
    require(c.state().landingPredicted, "Fresh collision data did not restore the landing forecast");
    flat.planes[0].alive = false;
    run(c, flat, {}, 4);
    require(!c.state().landingPredicted && c.state().predictedLandingSeconds < 0,
        "A removed terrain surface survived beyond the bounded prediction refresh interval");
    c.reset({0, 100, 0}, {0, 0, 0}, false);
    require(!c.state().landingPredicted && c.state().airborneSeconds == 0 && c.state().fallDistance == 0,
        "Teleport/reset retained an earlier fall or upcoming landing");

    World empty; run(c, empty, {}, 120);
    require(empty.sweeps <= 740 && !c.state().landingPredicted &&
        near(c.state().airborneSeconds, 1, .0001f) && c.state().fallDistance > 8.9f,
        "Empty-space prediction exceeded its fixed query budget or lost fall telemetry");
    for (float dt : {1.0f / 30, 1.0f / 60, 1.0f / 120})
    {
        World frameWorld = floor(); Locomotion frameController;
        frameController.reset({0, 12, 0}, {0, -10, 0}, false);
        run(frameController, frameWorld, {}, static_cast<unsigned>(std::lround(.5f / dt)), dt);
        require(near(frameController.state().airborneSeconds, .5f, .0001f) &&
            frameController.state().landingPredicted &&
            frameController.state().predictedLandingSeconds > .2f &&
            frameController.state().predictedLandingSeconds < .3f,
            "Air clock or approaching landing depends on the input frame rate");
    }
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
    c.settings.maximumRunSpeed = std::numeric_limits<float>::quiet_NaN();
    c.settings.jumpHeight = std::numeric_limits<float>::quiet_NaN(); input.collisionReady = true;
    input.wishMove = {std::numeric_limits<float>::infinity(), 0, 0}; c.step(1.0f / 60, input, empty);
    require(c.settings.maximumRunSpeed == 40 && c.settings.jumpHeight == 20 && c.state().velocity.x == 40,
        "Nonfinite settings/input escapedguards");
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

void externalHazardLaunch()
{
    World restoredWorld = floor(); Locomotion restored;
    restored.reset({12, .006f, 34}, {}, false, {-3, 5, 0});
    run(restored, restoredWorld, {}, 3);
    require(glm::length(restored.state().forward - glm::vec3(-1, 0, 0)) < .00001f && restored.state().grounded,
        "Respawn did not retain the checkpoint's normalized horizontal heading");
    const auto restoredPosition = restored.state().position;
    restored.reset(restored.state().position, restored.state().velocity, false, restored.state().forward);
    require(restored.state().position == restoredPosition &&
        glm::length(restored.state().forward - glm::vec3(-1, 0, 0)) < .00001f,
        "Reset arguments referencing the current state were cleared before being captured");
    for (const auto& invalid : {glm::vec3(0), glm::vec3(0, 10, 0),
        glm::vec3(std::numeric_limits<float>::quiet_NaN(), 0, 0),
        glm::vec3(std::numeric_limits<float>::infinity(), 0, 1)})
    {
        restored.reset({12, .006f, 34}, {}, false, invalid);
        require(restored.state().forward == glm::vec3(0, 0, 1),
            "Invalid/vertical-only respawn heading escaped the finite normalized fallback");
    }
    // At every supported input rate, an impact interrupts a grounded sprint
    // without replacing its momentum, clocks or ordinary capsule collisions.
    for (float dt : {1.0f / 30, 1.0f / 60, 1.0f / 120})
    {
        World world = floor(); Locomotion c;
        c.reset({0, .006f, 0}, {0, 0, 40}, false);
        LocomotionInput input; input.wishMove = {0, 0, 1};
        run(c, world, input, 2, dt);
        const auto before = c.state();
        require(before.grounded && c.launch({12, 24, 0}), "A grounded sprint refused a valid shockwave");
        require(c.state().position == before.position && c.state().seconds == before.seconds &&
            glm::length(c.state().velocity - before.velocity - glm::vec3(12, 24, 0)) < .0001f &&
            c.state().relativeVelocity == c.state().velocity,
            "Shockwave teleported the capsule, reset its clock or replaced existing momentum");
        require(!c.state().grounded && c.state().externallyLaunched && !c.state().support.anchor.id &&
            !c.state().footProbes[0].valid && !c.state().footProbes[1].valid &&
            c.state().externalLaunchSequence == 1 && c.state().jumpSequence == before.jumpSequence,
            "Shockwave retained support or was incorrectly published as a voluntary jump");
        run(c, world, {}, 1, dt);
        require(!c.state().grounded && c.state().position.y > before.position.y + .15f &&
            c.state().externallyLaunched && c.state().externalLaunchSequence == 1,
            "Permissive ground adhesion cancelled the launch or a substep replayed it");
        bool predicted = false;
        for (unsigned frame = 0; frame < unsigned(std::lround(5 / dt)) && !c.state().grounded; ++frame)
        {
            run(c, world, {}, 1, dt);
            predicted |= c.state().velocity.y < 0 && c.state().landingPredicted &&
                c.state().predictedLandingSeconds > 0 && c.state().predictedLandingSeconds < .65f;
        }
        require(predicted && c.state().grounded && !c.state().externallyLaunched &&
            c.state().externalLaunchSequence == 1 && c.state().landingSequence == before.landingSequence + 1,
            "Launched flight did not predict landing, land once and clear the temporary launch state");
        require(c.state().velocity.z > 39.5f && c.state().position.z > 100,
            "Launched flight lost the preceding sprint's horizontal momentum");
        run(c, world, {}, 2, dt);
        require(c.state().landingSequence == 1 && c.state().externalLaunchSequence == 1,
            "A finished launch replayed its impact after landing");
    }

    World world = floor(); Locomotion c;
    c.reset({0, 10, 0}, {5, -4, 0}, false);
    run(c, world, {}, 1);
    require(c.launch({10, 20, 0}), "Airborne character refused an additional impulse");
    const auto launched = c.state();
    LocomotionInput missing; missing.collisionReady = false;
    run(c, world, missing, 120);
    require(c.state().position == launched.position && c.state().velocity == launched.velocity &&
        c.state().seconds == launched.seconds && c.state().externalLaunchSequence == 1 &&
        c.state().externallyLaunched,
        "Missing collision geometry advanced or discarded a pending airborne impulse");
    run(c, world, {}, 1);
    require(c.state().position.y > launched.position.y && c.state().externalLaunchSequence == 1,
        "Streaming resumption failed to resume the same launch exactly once");
    require(c.launch({-2, 8, 3}) && c.state().externalLaunchSequence == 2,
        "A subsequent real impact did not produce its own persistent launch event");
    const auto valid = c.state();
    require(!c.launch({0, 0, 0}) && !c.launch({std::numeric_limits<float>::quiet_NaN(), 1, 0}) &&
        !c.launch({std::numeric_limits<float>::infinity(), 1, 0}) &&
        !c.launch({std::numeric_limits<float>::max(), 1, 0}) &&
        c.state().velocity == valid.velocity && c.state().externalLaunchSequence == valid.externalLaunchSequence,
        "Invalid/zero/overflowing impulses corrupted state or published false events");
    c.reset({0, 0, 0});
    require(!c.launch({1, 20, 0}) && c.state().spawnPending && !c.state().externallyLaunched,
        "A launch bypassed the initial valid-terrain spawn gate");

    World wall = floor(); wall.add({1, 0, 0}, {-1, 0, 0});
    c.reset({0, .006f, 0}, {}, false); run(c, wall, {}, 1);
    require(c.launch({120, 20, 30}), "Wall fixture launch failed");
    run(c, wall, {}, 1, 1.0f / 30);
    require(c.state().position.x < .781f && std::abs(c.state().velocity.x) < .001f &&
        c.state().velocity.z > 29.9f && c.state().externallyLaunched,
        "Shockwave bypassed swept wall collision or discarded surviving tangential momentum");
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
    Locomotion launched = c;
    require(launched.launch({0, 15, -12}) && !launched.state().hands[0].valid &&
        !launched.state().hands[1].valid && launched.state().mode == LocomotionMode::Airborne,
        "Shockwave failed to detach a hanging character from both hand anchors");
    run(launched, world, input, 1);
    require(!launched.state().hands[0].valid && !launched.state().hands[1].valid &&
        launched.state().externallyLaunched,
        "A held grab immediately reattached the launched character");
    Locomotion steered = c, untouched = c;
    World steeredWorld = world, untouchedWorld = world;
    LocomotionInput handInput = input; handInput.wishMove = {1, 0, 0};
    run(steered, steeredWorld, handInput, 30); run(untouched, untouchedWorld, input, 30);
    require(glm::length(steered.state().position - untouched.state().position) < .0001f &&
        glm::length(steered.state().velocity - untouched.state().velocity) < .0001f,
        "Free-flight steering changed the motion of a hand-constrained hanging character");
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
        accelerationAndMomentum(); collisionAndNoCharge(); brakingAndSmoothTurning(); facingTracksTravel(); airSteeringAndMomentum();
        slopesAirAndPlatforms(); permissiveGroundSupport(); jumpHeightAndCeilings(); airborneTelemetryAndPrediction(); streamingAndInvalidInputs(); externalHazardLaunch(); hands();
        std::cout << "Character locomotion passed: 40m/s in 15s, responsive start, braking and turn-to-run, velocity-facing, bounded air steering, CCD/sliding, permissive ground support, slopes, 20m jump apex/ceilings, bounded landing prediction, hazard launches and recovery, platforms, streaming, hands, finite guards\n";
    }
    catch (const std::exception& e) { std::cerr << "Character locomotion failed: " << e.what() << '\n'; return 1; }
}
