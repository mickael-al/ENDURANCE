#include "EnduranceSpeedTrailHistory.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <limits>
#include <new>
#include <stdexcept>

namespace { std::size_t allocations = 0; }
void* operator new(std::size_t bytes)
{
    ++allocations;
    if (void* p = std::malloc(bytes ? bytes : 1)) return p;
    throw std::bad_alloc();
}
void* operator new[](std::size_t bytes) { return ::operator new(bytes); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }

using namespace EnduranceCharacter;
namespace
{
void require(bool condition, const char* message) { if (!condition) throw std::runtime_error(message); }
bool near(double a, double b, double epsilon = 1.0e-5) { return std::abs(a - b) < epsilon; }
bool finite(double value)
{
    std::uint64_t bits;
    std::memcpy(&bits, &value, sizeof bits);
    return (bits & UINT64_C(0x7ff0000000000000)) != UINT64_C(0x7ff0000000000000);
}
SpeedTrailInput active(glm::dvec3 position = {})
{ SpeedTrailInput input; input.position = position; input.speed = 40; return input; }
void inspect(const SpeedTrailHistory& history)
{
    require(history.size() <= SpeedTrailHistory::MaxPoints, "Fixed capacity exceeded");
    if (history.size()) require(!history.point(0).connectedToPrevious, "Oldest sample connects outside history");
    for (std::size_t i = 0; i < history.size(); ++i)
    {
        const auto& p = history.point(i);
        require(finite(p.position.x) && finite(p.position.y) && finite(p.position.z), "Nonfinite position");
        require(finite(p.birthSeconds) && finite(p.distance), "Nonfinite time/distance");
        require(finite(p.strength) && p.strength >= 0 && p.strength <= 1, "Invalid strength");
        require(near(glm::length(p.right), 1, 1.0e-4) && near(glm::length(p.up), 1, 1.0e-4), "Invalid sample frame");
        require(near(glm::dot(p.right, p.up), 0, 1.0e-4), "Nonorthogonal sample frame");
        require(history.seconds() - p.birthSeconds < history.settings.lifetime + 1.0e-5, "Expired point retained");
        require(history.newestDistance() - p.distance < history.settings.maxLength + 1.0e-5, "Overlong tail retained");
        if (i)
        {
            const auto& previous = history.point(i - 1);
            require(p.birthSeconds >= previous.birthSeconds - 1.0e-9, "Time order changed");
            require(p.distance >= previous.distance - 1.0e-9, "Arc distance order changed");
            if (p.connectedToPrevious)
                require(glm::length(p.position - previous.position) > 1.0e-7, "Zero-length geometry emitted");
        }
    }
}
void thresholds()
{
    SpeedTrailHistory history;
    auto input = active();
    for (float maximum : {20.0f, 40.0f, 80.0f})
    {
        history.clear(); input.maximumSpeed = maximum;
        input.speed = maximum * .95f;
        history.update(input, .01f);
        require(history.size() == 0 && history.currentStrength() == 0, "95 percent threshold emits");
        input.speed = maximum * .975f;
        history.update(input, .01f);
        require(near(history.currentStrength(), .5, 2.0e-5), "Threshold midpoint must be smoothstep half strength");
        input.position.x += .4; input.speed = maximum;
        history.update(input, .01f);
        require(near(history.currentStrength(), 1), "Maximum speed must fully emit");
        input.position.x += .4; input.speed = maximum * 2;
        history.update(input, .01f);
        require(history.currentStrength() == 1, "Overspeed must saturate");
        input.speed = 0;
        history.update(input, .01f);
        require(history.currentStrength() == 0 && history.size() > 1, "Stopping cleared old tail");
        inspect(history);
    }
}
void stopAndRestart()
{
    for (bool disabled : {false, true})
    {
        SpeedTrailHistory history;
        auto input = active(); history.update(input, .01f);
        for (unsigned i = 1; i <= 20; ++i) { input.position.x = i * .4; history.update(input, .01f); }
        const auto last = history.point(history.size() - 1);
        const std::size_t oldCount = history.size();
        input.speed = disabled ? 40 : 38; input.emit = !disabled;
        input.position.x += 100; history.update(input, .01f);
        require(history.size() == oldCount, "Inactive movement discarded live tail");
        const auto stopped = history.point(history.size() - 1);
        require(stopped.position == last.position && stopped.birthSeconds == last.birthSeconds &&
            stopped.strength == last.strength, "Stopped trail moved or refreshed its lifetime");
        input.emit = true; input.speed = 40; history.update(input, .01f);
        require(history.size() == oldCount + 1 && !history.point(oldCount).connectedToPrevious,
            "New run bridged an inactive gap");
        input.position.x += .4; history.update(input, .01f);
        require(history.point(history.size() - 1).connectedToPrevious, "New run cannot make segments");
        input.emit = false;
        for (unsigned i = 0; i < 13; ++i) history.update(input, .05f);
        require(history.size() == 0, "Inactive history failed to expire");
        require(history.currentStrength() == 0, "Disabled emitter retained current strength");
    }
}
void worldTrajectoryAndFrames()
{
    SpeedTrailHistory history;
    auto input = active({1.0e9, 20, -1.0e9}); history.update(input, .01f);
    const glm::dvec3 origin = input.position;
    for (unsigned i = 1; i <= 10; ++i) { input.position.x = origin.x + i * .4; history.update(input, .01f); }
    const auto fixed = history.point(3);
    for (unsigned i = 1; i <= 10; ++i)
    {
        input.position.z = origin.z + i * .4;
        input.right = {-1, 0, 0}; input.up = {0, -1, 0};
        history.update(input, .01f);
    }
    require(history.point(3).position == fixed.position && history.point(3).right == fixed.right &&
        history.point(3).birthSeconds == fixed.birthSeconds, "Turning dragged an old world sample");
    bool outgoing = false, incoming = false;
    for (std::size_t i = 0; i < history.size(); ++i)
    {
        const auto p = history.point(i).position - origin;
        require(std::abs(p.y) < 1.0e-8, "World height drifted");
        require(std::abs(p.z) < .001 || std::abs(p.x - 4) < .001, "Corner history left the sampled trajectory");
        outgoing = outgoing || p.z > 1;
        incoming = incoming || p.x < 2;
    }
    require(incoming && outgoing, "Turn lost either side of trajectory");
    require(history.point(history.size() - 1).position == input.position, "Live head is detached");
    inspect(history);

    // Opposing basis vectors cross zero during interpolation and must still
    // produce finite, orthonormal filament attachment frames.
    history.clear(); input = active(); history.update(input, .01f);
    input.position.x = .6; input.right = {-1, 0, 0}; input.up = {0, -1, 0};
    history.update(input, .01f); inspect(history);
    input.position.x = 0; history.update(input, .01f); inspect(history);
}
void stationaryAndLiveHead()
{
    SpeedTrailHistory history;
    auto input = active(); history.update(input, .01f);
    for (unsigned i = 1; i <= 8; ++i)
    {
        input.position.x = i * .02; history.update(input, .01f);
        require(history.size() == 2, "Subspacing motion grew one point per frame");
        require(history.point(history.size() - 1).position == input.position, "Subspacing source detached");
    }
    const auto last = history.point(history.size() - 1);
    history.update(input, .01f);
    require(history.point(history.size() - 1).birthSeconds == last.birthSeconds, "Stationary live head was refreshed");
    for (unsigned i = 0; i < 100; ++i) { history.update(input, .01f); require(history.size() <= 2, "Stationary stack accumulated"); }
    input.position.x += .4; history.update(input, .01f); inspect(history);
    require(!history.point(0).connectedToPrevious, "Movement after expiry reconnects vanished history");
}
void invalidInputsAndTeleport()
{
    SpeedTrailHistory history;
    auto input = active(); history.update(input, .01f);
    input.position.x = .4; history.update(input, .01f);
    const auto count = history.size(); const auto seconds = history.seconds();
    input.position.x = 100; history.update(input, 0);
    require(history.size() == count && history.seconds() == seconds, "Zero dt changed history");
    history.update(input, .01f);
    require(history.size() == 1 && !history.point(0).connectedToPrevious && history.point(0).position == input.position,
        "Teleport produced a long bridge");
    history.clear();
    require(history.size() == 0 && history.seconds() == 0 && history.newestDistance() == 0, "Explicit reset incomplete");
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float infinity = std::numeric_limits<float>::infinity();
    for (float dt : {-1.0f, .251f, nan, infinity})
    {
        history.update(active(), .01f); history.update(active(), dt);
        require(history.size() == 0 && history.currentStrength() == 0, "Invalid dt did not clear");
    }
    for (unsigned variant = 0; variant < 8; ++variant)
    {
        history.update(active(), .01f); input = active();
        if (variant == 0) input.position.x = std::numeric_limits<double>::quiet_NaN();
        if (variant == 1) input.position.z = std::numeric_limits<double>::infinity();
        if (variant == 2) input.right.y = nan;
        if (variant == 3) input.up.z = infinity;
        if (variant == 4) input.speed = nan;
        if (variant == 5) input.maximumSpeed = infinity;
        if (variant == 6) input.maximumSpeed = 0;
        if (variant == 7) input.speed = -1;
        history.update(input, .01f);
        require(history.size() == 0, "Nonfinite/invalid input retained geometry under fast-math");
    }
    for (unsigned variant = 0; variant < 3; ++variant)
    {
        history.settings = {}; history.update(active(), .01f);
        if (variant == 0) history.settings.lifetime = nan;
        if (variant == 1) history.settings.maxLength = infinity;
        if (variant == 2) history.settings.sampleSpacing = 0;
        history.update(active(), .01f);
        require(history.size() == 0, "Invalid settings retained geometry");
    }
}
SpeedTrailHistory straight(unsigned frequency, float speed = 40)
{
    SpeedTrailHistory history;
    auto input = active(); input.speed = speed;
    const float dt = 1.0f / frequency;
    history.update(input, dt);
    for (unsigned i = 1; i <= frequency; ++i)
    { input.position.z = static_cast<double>(speed) * i / frequency; history.update(input, dt); }
    inspect(history);
    return history;
}
SpeedTrailHistory corner(unsigned frequency)
{
    SpeedTrailHistory history;
    history.settings.lifetime = 2;
    auto input = active();
    const float dt = 1.0f / frequency;
    history.update(input, dt);
    for (unsigned i = 1; i <= frequency; ++i)
    {
        const double seconds = static_cast<double>(i) / frequency;
        input.position = {40.0 * (std::min)(seconds, .4), 0, 40.0 * (std::max)(seconds - .4, 0.0)};
        history.update(input, dt);
    }
    inspect(history);
    return history;
}
void frameRateIndependenceAndBounds()
{
    const auto reference = straight(120);
    const auto turnReference = corner(120);
    for (unsigned frequency : {15u, 30u, 60u, 120u})
    {
        const auto history = straight(frequency);
        require(history.size() == reference.size(), "Frame rate changed spatial sample count");
        for (std::size_t i = 0; i < history.size(); ++i)
        {
            const auto& a = history.point(i); const auto& b = reference.point(i);
            require(glm::length(a.position - b.position) < 1.0e-7, "Frame rate changed spatial samples");
            require(near(history.seconds() - a.birthSeconds, reference.seconds() - b.birthSeconds, 1.0e-6),
                "Frame rate changed point ages");
            require(near(a.distance, b.distance, 1.0e-7), "Frame rate changed accumulated distance");
        }
        const auto overspeed = straight(frequency, 100);
        require(overspeed.size() > 50, "Legitimate overspeed repeatedly triggered teleport");
        const auto turning = corner(frequency);
        require(turning.size() == turnReference.size(), "Frame rate changed corner sample count");
        for (std::size_t i = 0; i < turning.size(); ++i)
            require(glm::length(turning.point(i).position - turnReference.point(i).position) < 1.0e-6,
                "Frame rate changed a turn's retained world trajectory");
    }
    SpeedTrailHistory history;
    history.settings.sampleSpacing = 1.0e-8f;
    auto input = active(); input.speed = 1000;
    history.update(input, .01f);
    input.position.x = 100; history.update(input, .1f);
    require(history.size() > 100, "Bounded insertion skipped visible high-speed tail");
    inspect(history);

    history.clear(); history.settings = {}; history.settings.lifetime = 10;
    history.settings.maxLength = .8f;
    input = active(); history.update(input, .01f);
    for (unsigned i = 1; i <= 60; ++i) { input.position.x = i * .2; history.update(input, .01f); inspect(history); }
    require(history.size() <= 4, "Maximum length did not trim history");

    history.clear(); history.settings = {};
    history.settings.lifetime = 2; history.settings.maxLength = 60;
    input = active(); history.update(input, .1f);
    for (unsigned i = 1; i <= 30; ++i) { input.position.x = i * 4.0; history.update(input, .1f); inspect(history); }
    require(history.size() > 120 && history.newestDistance() - history.point(0).distance > 59,
        "Longer trails must adapt spacing instead of truncating to 128 default-spaced points");
}
void allocationAndLongSession()
{
    SpeedTrailHistory history;
    auto input = active();
    const auto before = allocations;
    for (unsigned i = 0; i < 50000; ++i)
    {
        input.position.x = i * 4.0;
        history.update(input, .1f);
        inspect(history);
    }
    require(allocations == before, "History update allocated heap memory");
    require(history.seconds() < 4096 && history.newestDistance() < 4100, "Long-session values were not rebased");
    require(history.size() > 50 && near(history.seconds() - history.point(history.size() - 1).birthSeconds, 0),
        "Rebasing interrupted a continuous live trail");
    const glm::dvec3 frozen = history.point(0).position;
    require(frozen.x > 199960, "Long-session history lost world position precision");
}

void emitterSmoothingAndBounds()
{
    SpeedTrailEmitter emitter;
    const glm::vec3 base(0, 1.5f, 0);
    require(glm::length(emitter.update(base, .01f) - base) == 0, "Emitter first sample did not snap to head");
    double rawEnergy = 0, filteredEnergy = 0;
    const auto before = allocations;
    for (unsigned i = 1; i <= 240; ++i)
    {
        glm::vec3 raw = base;
        raw.x = .012f * std::sin(float(i) * 6.28318530718f * 12.f / 120.f);
        const auto filtered = emitter.update(raw, 1.f / 120);
        require(glm::length(filtered - raw) <= .020001f, "Emitter escaped its head attachment bound");
        if (i > 120)
        {
            rawEnergy += double(raw.x) * raw.x;
            filteredEnergy += double(filtered.x) * filtered.x;
        }
    }
    require(filteredEnergy < rawEnergy * .20, "Emitter failed to attenuate rapid head jitter");
    for (unsigned i = 0; i < 1000; ++i)
    {
        const glm::vec3 raw = base + glm::vec3(i % 2 ? .4f : -.4f, .05f, -.1f);
        require(glm::length(emitter.update(raw, 1.f / 120) - raw) <= .020001f,
            "Abrupt head poses pulled the emitter outside its 2 cm bound");
    }
    require(allocations == before, "Emitter update allocated heap memory");

    for (unsigned frequency : {15u, 30u, 60u, 120u})
    {
        emitter.reset(); emitter.update(base, 0);
        glm::vec3 filtered;
        const glm::vec3 target = base + glm::vec3(.01f, 0, 0);
        for (unsigned frame = 0; frame < frequency / 5; ++frame)
            filtered = emitter.update(target, 1.f / frequency);
        require(near(filtered.x, .01 * (1 - std::exp(-4.0)), 1.0e-6),
            "Emitter response changed with frame rate");
    }
}

void emitterPauseResetAndInvalidInputs()
{
    SpeedTrailEmitter emitter;
    const glm::vec3 base(0, 1.5f, 0), nearby(.01f, 1.5f, 0), moved(.4f, 1.7f, -.2f);
    emitter.update(base, .01f);
    require(glm::length(emitter.update(nearby, 0) - base) == 0, "Paused emitter advanced its smoothing clock");
    const auto paused = emitter.update(moved, 0);
    require(glm::length(paused - moved) <= .020001f, "Paused pose change escaped the head attachment bound");
    require(glm::length(emitter.update(moved, 0) - paused) < 1.0e-6f, "Paused emitter drifted with repeated calls");
    emitter.reset();
    require(glm::length(emitter.update(nearby, .01f) - nearby) == 0, "Emitter reset retained a previous attachment");

    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float infinity = std::numeric_limits<float>::infinity();
    for (float dt : {-.01f, .251f, infinity, nan})
    {
        emitter.reset(); emitter.update(base, .01f);
        require(glm::length(emitter.update(moved, dt) - moved) == 0,
            "Invalid time or hitch did not snap the emitter to its current head");
    }
    for (unsigned axis = 0; axis < 3; ++axis)
        for (float invalid : {nan, infinity, -infinity})
        {
            emitter.update(base, .01f);
            glm::vec3 raw = base; raw[axis] = invalid;
            const auto cleared = emitter.update(raw, .01f);
            require(finite(cleared.x) && finite(cleared.y) && finite(cleared.z) && glm::length(cleared) == 0,
                "Invalid head position leaked nonfinite emitter state");
            require(glm::length(emitter.update(moved, .01f) - moved) == 0,
                "Invalid position failed to reset the emitter");
        }
    emitter.reset();
    const float extreme = std::numeric_limits<float>::max();
    emitter.update(glm::vec3(extreme), .01f);
    const auto bounded = emitter.update(glm::vec3(-extreme), .01f);
    require(finite(bounded.x) && finite(bounded.y) && finite(bounded.z),
        "Extreme finite head positions overflowed the emitter");
}
}

int main()
{
    try
    {
        thresholds(); stopAndRestart(); worldTrajectoryAndFrames(); stationaryAndLiveHead();
        invalidInputsAndTeleport(); frameRateIndependenceAndBounds(); allocationAndLongSession();
        emitterSmoothingAndBounds(); emitterPauseResetAndInvalidInputs();
        std::cout << "Character speed-trail history and emitter tests passed\n";
    }
    catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
