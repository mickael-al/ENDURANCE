#include "EnduranceFootstepContact.hpp"
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

using namespace EnduranceCharacter;
namespace
{
void require(bool condition, const char* message)
{ if (!condition) throw std::runtime_error(message); }

struct Fixture
{
    FootstepEvent event;
    LocomotionState state;
    LocomotionPoseDiagnostics pose;
    Fixture()
    {
        event.sequence = 1;
        state.grounded = true;
        state.spawnPending = state.waitingForCollision = false;
        state.mode = LocomotionMode::Grounded;
        state.velocity = state.relativeVelocity = {0, 0, 8};
        for (unsigned side = 0; side < 2; ++side)
        {
            auto& probe = state.footProbes[side];
            probe.valid = true;
            probe.surface.anchor.id = side + 1;
            probe.surface.kind = Ge::SurfaceKind::ProceduralTerrain;
            probe.surface.point = {side == 0 ? .12f : -.12f, 0, 0};
            pose.footClearance[side] = .08f;
            pose.feetWorld[side] = probe.surface.point + glm::vec3(0, .08f, 0);
        }
    }
};

void reject(const Fixture& f, const char* message)
{
    FootstepContact result;
    require(!footstepContact(f.event, f.state, f.pose, result), message);
}

void geometry()
{
    Fixture f; FootstepContact result;
    for (unsigned side = 0; side < 2; ++side)
    {
        f.event.foot = side;
        require(footstepContact(f.event, f.state, f.pose, result), "Low terrain foot was rejected");
        require(glm::length(result.point - (f.state.footProbes[side].surface.point + glm::vec3(0, .012f, 0))) < .00001f &&
            glm::length(result.normal - glm::vec3(0, 1, 0)) < .00001f,
            "Left/right event did not use its own sole and terrain plane");
    }
    // Projection must happen along the measured normal, not worldY. The ankle
    // clearance is vertical and remains separate from the small surface bias.
    f.event.foot = 0;
    const glm::vec3 normal = glm::normalize(glm::vec3(.3f, 1, -.2f));
    const glm::vec3 tangent = glm::normalize(glm::cross(normal, glm::vec3(0, 0, 1)));
    auto& hit = f.state.footProbes[0].surface;
    hit.point = {4, 2, 8}; hit.normal = normal * 1.1f;
    f.pose.feetWorld[0] = hit.point + tangent * .25f + normal * .06f + glm::vec3(0, .08f, 0);
    require(footstepContact(f.event, f.state, f.pose, result), "Nearby sloped terrain contact was rejected");
    require(glm::length(result.point - (hit.point + tangent * .25f + normal * .012f)) < .00001f &&
        glm::length(result.normal - normal) < .00001f,
        "Slope contact was not projected and biased along a normalized surface normal");

    Fixture raised; raised.pose.feetWorld[0].y += .161f;
    reject(raised, "Raised swing foot emitted a ground effect");
    Fixture sunk; sunk.pose.feetWorld[0].y -= .141f;
    reject(sunk, "Deeply penetrating foot emitted a surface effect");
    Fixture remote; remote.pose.feetWorld[0].x += .801f;
    reject(remote, "Old foot probe was extrapolated across more than one stride");
    Fixture steep; steep.state.footProbes[0].surface.normal = glm::normalize(glm::vec3(1, .3f, 0));
    reject(steep, "Wall-like surface emitted a terrain footstep");
    Fixture normalMissing; normalMissing.state.footProbes[0].surface.normal = glm::vec3(0);
    reject(normalMissing, "Zero surface normal entered contact projection");
}

void eligibility()
{
    Fixture idle; idle.state.relativeVelocity = glm::vec3(0);
    idle.state.velocity = {12, 0, 0}; // Idle while carried by a moving support.
    reject(idle, "World velocity emitted footsteps while idle relative to the support");
    Fixture slow; slow.state.relativeVelocity = {0, 0, .34f};
    reject(slow, "Subthreshold idle drift emitted a footstep");
    Fixture air; air.state.grounded = false; air.state.mode = LocomotionMode::Airborne;
    reject(air, "Airborne animation contact emitted a terrain effect");
    Fixture hanging; hanging.state.mode = LocomotionMode::Hanging;
    reject(hanging, "Hand-constrained hanging emitted a footstep");
    Fixture waiting; waiting.state.waitingForCollision = true;
    reject(waiting, "Streaming pause emitted a stale footstep");
    Fixture spawn; spawn.state.spawnPending = true;
    reject(spawn, "Unplaced character emitted a terrain footstep");
    Fixture generic; generic.state.footProbes[0].surface.kind = Ge::SurfaceKind::Generic;
    reject(generic, "Generic prop or creature inherited the ground biome's dust");
    Fixture missing; missing.state.footProbes[0].valid = false;
    reject(missing, "Missing surface probe emitted a footstep");
    Fixture removed; removed.state.footProbes[0].surface.anchor.id = 0;
    reject(removed, "Surface without a live identity emitted a footstep");
    Fixture stale; stale.event.ageSeconds = .101f;
    reject(stale, "A stale authored contact was replayed against current geometry");
    Fixture future; future.event.ageSeconds = -.001f;
    reject(future, "Negative event age was accepted");
    Fixture badIndex; badIndex.event.foot = 2;
    reject(badIndex, "Out-of-range foot index was accepted");
    Fixture badClearance; badClearance.pose.footClearance[0] = -.01f;
    reject(badClearance, "Negative ankle-to-sole clearance was accepted");
    badClearance.pose.footClearance[0] = .31f;
    reject(badClearance, "Unnormalized ankle-to-sole clearance was accepted");
}

void finiteGuards()
{
    for (float value : {std::numeric_limits<float>::quiet_NaN(),
        std::numeric_limits<float>::infinity(), -std::numeric_limits<float>::infinity()})
    {
        Fixture age; age.event.ageSeconds = value;
        reject(age, "Non-finite event age was accepted");
        Fixture clearance; clearance.pose.footClearance[0] = value;
        reject(clearance, "Non-finite ankle clearance was accepted");
        for (unsigned axis = 0; axis < 3; ++axis)
        {
            Fixture velocity; velocity.state.relativeVelocity[axis] = value;
            reject(velocity, "Non-finite relative velocity was accepted");
            Fixture ankle; ankle.pose.feetWorld[0][axis] = value;
            reject(ankle, "Non-finite corrected ankle was accepted");
            Fixture point; point.state.footProbes[0].surface.point[axis] = value;
            reject(point, "Non-finite surface point was accepted");
            Fixture normal; normal.state.footProbes[0].surface.normal[axis] = value;
            reject(normal, "Non-finite surface normal was accepted");
        }
    }
}

void audioContacts()
{
    Fixture f; FootstepContact result;
    f.state.relativeVelocity = {0, 0, 40};
    f.event.ageSeconds = .04f;
    // Both samples are plausible, but they describe different instants. Dust
    // keeps its visual restriction; sound anchors to the existing terrain hit.
    f.state.footProbes[0].surface.point.z = .65f;
    f.pose.feetWorld[0].z = -.65f;
    require(!footstepContact(f.event, f.state, f.pose, result), "Dust unexpectedly extrapolated its sole");
    require(footstepAudioContact(f.event, f.state, result), "Physics/render offset suppressed an authored sprint sound");
    require(glm::length(result.point - (f.state.footProbes[0].surface.point + glm::vec3(0, .012f, 0))) < .00001f,
        "Audio did not use the already queried terrain point");
    f.pose.feetWorld[0].y += .8f;
    require(footstepAudioContact(f.event, f.state, result), "Later swing pose vetoed an already crossed sound contact");
    for (unsigned side = 0; side < 2; ++side)
    {
        f.event.foot = side;
        auto& hit = f.state.footProbes[side].surface;
        hit.normal = glm::normalize(glm::vec3(.2f, 1, -.3f));
        require(footstepAudioContact(f.event, f.state, result) &&
            glm::length(result.point - hit.point - hit.normal * .012f) < .00001f,
            "Audio lost its foot identity or slope normal");
    }
    for (unsigned invalid = 0; invalid < 13; ++invalid)
    {
        Fixture bad;
        if (invalid == 0) bad.event.sequence = 0;
        if (invalid == 1) bad.event.foot = 2;
        if (invalid == 2) bad.event.ageSeconds = -.01f;
        if (invalid == 3) bad.event.ageSeconds = .101f;
        if (invalid == 4) bad.state.grounded = false;
        if (invalid == 5) bad.state.mode = LocomotionMode::Hanging;
        if (invalid == 6) bad.state.spawnPending = true;
        if (invalid == 7) bad.state.waitingForCollision = true;
        if (invalid == 8) bad.state.relativeVelocity = glm::vec3(0);
        if (invalid == 9) bad.state.footProbes[0].valid = false;
        if (invalid == 10) bad.state.footProbes[0].surface.anchor.id = 0;
        if (invalid == 11) bad.state.footProbes[0].surface.kind = Ge::SurfaceKind::Generic;
        if (invalid == 12) bad.state.footProbes[0].surface.point.x = 100;
        require(!footstepAudioContact(bad.event, bad.state, result), "Invalid/remote ground emitted an authored sound");
    }
    for (float value : {std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(),
        -std::numeric_limits<float>::infinity()})
        for (unsigned invalid = 0; invalid < 5; ++invalid)
        {
            Fixture bad;
            if (invalid == 0) bad.event.ageSeconds = value;
            if (invalid == 1) bad.state.position.x = value;
            if (invalid == 2) bad.state.relativeVelocity.x = value;
            if (invalid == 3) bad.state.footProbes[0].surface.point.x = value;
            if (invalid == 4) bad.state.footProbes[0].surface.normal.x = value;
            require(!footstepAudioContact(bad.event, bad.state, result), "Non-finite contact entered audio");
        }
}

void scrapeCadenceAndGates()
{
    Fixture f;
    f.state.braking = true;
    f.state.velocity = f.state.relativeVelocity = {0, 0, 40};
    const auto countAt = [&](CharacterAnimationMode mode, int rate)
    {
        FootstepScrapeEmitter emitter;
        unsigned count = 0, sides[2]{};
        std::uint64_t lastSequence = 0;
        for (int frame = 0; frame < 2 * rate; ++frame)
        {
            const auto batch = emitter.update(mode, f.state, f.pose, 1.f / rate);
            require(batch.count <= 2, "Scrape exceeded its per-frame budget");
            for (unsigned i = 0; i < batch.count; ++i)
            {
                const auto& emission = batch.emissions[i];
                require(emission.event.sequence > lastSequence && emission.event.foot < 2,
                    "Scrape events reused seeds or invalid foot indices");
                lastSequence = emission.event.sequence;
                ++sides[emission.event.foot]; ++count;
                require(emission.strength >= 0 && emission.strength <= 1 &&
                    std::abs(emission.contact.point.y - .012f) < 1.e-5f,
                    "Scrape intensity or projected surface was not bounded");
            }
        }
        require(std::abs(int(sides[0]) - int(sides[1])) <= 1,
            "Continuous scraping did not alternate available contact feet");
        return count;
    };
    unsigned smallest = 10000, largest = 0;
    for (int rate : {15, 30, 60, 120})
    {
        const unsigned slide = countAt(CharacterAnimationMode::SlideHold, rate);
        const unsigned slow = countAt(CharacterAnimationMode::RunToWalk, rate);
        require(slide > slow * 1.8f && slide >= 30 && slide <= 40,
            "Fast sliding did not sustain a stronger, bounded emission than slow braking");
        smallest = (std::min)(smallest, slide); largest = (std::max)(largest, slide);
    }
    require(largest - smallest <= 1, "Scrape density depended on presentation frame rate");

    // One lifted foot must never emit just because the other is scraping.
    auto raised = f; raised.pose.feetWorld[0].y += .3f;
    FootstepScrapeEmitter oneFoot;
    for (int frame = 0; frame < 120; ++frame)
    {
        const auto batch = oneFoot.update(CharacterAnimationMode::SlideHold, raised.state, raised.pose, 1.f / 60);
        for (unsigned i = 0; i < batch.count; ++i)
            require(batch.emissions[i].event.foot == 1, "A lifted slide foot emitted a grounded scrape");
    }

    for (int blocked = 0; blocked < 10; ++blocked)
    {
        FootstepScrapeEmitter emitter;
        require(emitter.update(CharacterAnimationMode::SlideHold, f.state, f.pose, .016f).count > 0,
            "Scrape failed to begin immediately on contact");
        auto invalid = f;
        auto mode = CharacterAnimationMode::SlideHold;
        if (blocked == 0) invalid.state.braking = false;
        if (blocked == 1) mode = CharacterAnimationMode::Sprint;
        if (blocked == 2) { invalid.state.grounded = false; invalid.state.mode = LocomotionMode::Airborne; }
        if (blocked == 3) invalid.state.waitingForCollision = true;
        if (blocked == 4) invalid.state.spawnPending = true;
        if (blocked == 5) invalid.state.relativeVelocity = glm::vec3(0);
        if (blocked == 6) invalid.state.relativeVelocity = {0, 0, .7f};
        if (blocked == 7) for (auto& p : invalid.state.footProbes) p.surface.kind = Ge::SurfaceKind::Generic;
        if (blocked == 8) for (auto& p : invalid.state.footProbes) p.valid = false;
        if (blocked == 9) for (auto& p : invalid.pose.feetWorld) p.y += .3f;
        for (int frame = 0; frame < 60; ++frame)
            require(emitter.update(mode, invalid.state, invalid.pose, .1f).count == 0,
                "Ineligible idle/air/prop/raised-foot state emitted continuous dust");
        const auto resumed = emitter.update(CharacterAnimationMode::SlideHold, f.state, f.pose, .001f);
        require(resumed.count == 1, "Scraping replayed a backlog after missing terrain or pause");
    }
    FootstepScrapeEmitter times;
    for (float dt : {0.f, -1.f, std::numeric_limits<float>::quiet_NaN(),
        std::numeric_limits<float>::infinity()})
        require(times.update(CharacterAnimationMode::SlideHold, f.state, f.pose, dt).count == 0,
            "Invalid or paused simulation time emitted scrape particles");
    require(times.update(CharacterAnimationMode::SlideHold, f.state, f.pose, 1000.f).count <= 2,
        "A stalled frame produced an unbounded scrape catch-up");
    times.reset();
    require(times.update(CharacterAnimationMode::SlideHold, f.state, f.pose, .001f).count == 1,
        "Reset retained scraping cadence from before a teleport");
}
}

int main()
{
    try
    {
        geometry(); eligibility(); finiteGuards(); audioContacts(); scrapeCadenceAndGates();
        std::cout << "Footstep contacts passed: both feet, flat/slope projection, terrain provenance, low-foot validation, state/age exclusions, finite guards and bounded contact-only scraping at 15/30/60/120Hz\n";
    }
    catch (const std::exception& error)
    { std::cerr << "Footstep contacts failed: " << error.what() << '\n'; return 1; }
}
