#include "EnduranceCameraEffects.hpp"
#include "ColossusFootEffects.hpp"
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace
{
void require(bool ok, const char* message) { if (!ok) throw std::runtime_error(message); }
float amount(const Endurance::CameraEffectOffset& offset)
{ return glm::length(glm::vec3(offset.rotation.x, offset.rotation.y, offset.rotation.z)) + glm::length(offset.translation); }
}

int main()
{
    using namespace Endurance;
    const glm::quat identity(1, 0, 0, 0);
    CameraEffects effects;
    require(effects.liveCount() == 0 && amount(effects.sample({}, identity)) == 0, "Empty mixer changed camera");
    CameraImpact impact;
    impact.radius = 1000;
    require(effects.emitImpact(impact), "Valid impact rejected");
    require(amount(effects.sample({}, identity)) == 0, "Birth is not continuous");
    effects.advance(.25f);
    const auto near = effects.sample(glm::dvec3(0, 0, 100), identity);
    const auto far = effects.sample(glm::dvec3(0, 0, 800), identity);
    require(amount(near) > amount(far) && amount(far) > 0, "Distance attenuation failed");
    require(amount(effects.sample(glm::dvec3(0, 0, 1000), identity)) == 0, "Radius boundary was not silent");
    const auto repeat = effects.sample(glm::dvec3(0, 0, 100), identity);
    require(near.rotation == repeat.rotation && near.translation == repeat.translation, "Sampling accumulated drift");
    CameraEffects translated;
    impact.position = glm::dvec3(1.e10, 4.e8, -9.e9);
    require(translated.emitImpact(impact), "Distant impact rejected");
    translated.advance(.25f);
    const auto shifted = translated.sample(impact.position + glm::dvec3(0, 0, 100), identity);
    require(glm::length(near.translation - shifted.translation) < 1.e-7f &&
        glm::length(near.rotation - shifted.rotation) < 1.e-7f, "World precision changed camera response");
    const auto before = effects.sample({}, identity);
    effects.advance(.00001f);
    const auto after = effects.sample({}, identity);
    require(glm::length(before.rotation - after.rotation) < .00001f &&
        glm::length(before.translation - after.translation) < .00001f, "Camera shake contains temporal discontinuity");
    effects.advance(10);
    require(effects.liveCount() == 0 && amount(effects.sample({}, identity)) == 0, "Impulse outlived envelope");
    for (unsigned i = 0; i < CameraEffects::MaxImpacts; ++i)
    { impact.position = {}; require(effects.emitImpact(impact), "Pool rejected available slot"); }
    require(!effects.emitImpact(impact), "Pool exceeded fixed budget");
    effects.advance(.1f);
    const auto combined = effects.sample({}, identity);
    require(glm::length(combined.translation) <= .02501f &&
        glm::length(glm::vec3(combined.rotation.x, combined.rotation.y, combined.rotation.z)) <= .01310f,
        "Combined impacts exceeded comfort cap");
    effects.clear();
    impact.position.x = std::numeric_limits<double>::quiet_NaN();
    require(!effects.emitImpact(impact), "Invalid position accepted");
    impact.position = {}; impact.duration = std::numeric_limits<float>::infinity();
    require(!effects.emitImpact(impact), "Invalid duration accepted");
    impact.duration = 2.4f;
    CameraEffects slow, fast;
    slow.emitImpact(impact); fast.emitImpact(impact);
    for (int i = 0; i < 30; ++i) slow.advance(1.0f / 60.0f);
    for (int i = 0; i < 60; ++i) fast.advance(1.0f / 120.0f);
    require(glm::length(slow.sample({}, identity).rotation - fast.sample({}, identity).rotation) < 1.e-6f,
        "Shake depends on frame cadence");

    // A meteor's gain must double the visible response even when its size
    // already saturates the legacy strength cap. No effect on other callers.
    CameraImpact strong;
    strong.radius = 70000;
    strong.duration = 18.4f;
    strong.strength = 10.0f;
    CameraEffects baseMeteor, amplifiedMeteor;
    require(baseMeteor.emitImpact(strong), "Base meteor refused");
    strong.intensityMultiplier = 2.0f;
    require(amplifiedMeteor.emitImpact(strong), "Amplified meteor refused");
    baseMeteor.advance(.25f); amplifiedMeteor.advance(.25f);
    const auto baseMotion = baseMeteor.sample({}, identity);
    const auto amplifiedMotion = amplifiedMeteor.sample({}, identity);
    require(glm::length(amplifiedMotion.translation - 2.0f * baseMotion.translation) < 1.e-7f &&
        glm::length(glm::eulerAngles(amplifiedMotion.rotation) - 2.0f * glm::eulerAngles(baseMotion.rotation)) < 1.e-6f,
        "Meteor multiplier was lost to the original strength/offset limits");
    require(amount(amplifiedMeteor.sample(glm::dvec3(50000, 0, 0), identity)) > 0 &&
        amount(amplifiedMeteor.sample(glm::dvec3(70000, 0, 0), identity)) == 0,
        "Long-range meteor radius was truncated or leaked past its boundary");
    baseMeteor.advance(13.0f); amplifiedMeteor.advance(13.0f);
    require(amplifiedMeteor.liveCount() == 1 && amount(amplifiedMeteor.sample({}, identity)) > 0,
        "Long meteor shake was cut at the former 12-second cap");
    amplifiedMeteor.advance(6.0f);
    require(amplifiedMeteor.liveCount() == 0, "Long meteor shake did not drain");
    CameraEffects amplifiedPool;
    for (unsigned i = 0; i < CameraEffects::MaxImpacts; ++i)
        require(amplifiedPool.emitImpact(strong), "Amplified pool rejected available slot");
    require(!amplifiedPool.emitImpact(strong), "Amplified pool exceeded its bound");
    amplifiedPool.advance(.1f);
    const auto amplifiedCombined = amplifiedPool.sample({}, identity);
    require(glm::length(amplifiedCombined.translation) <= .05001f &&
        glm::length(glm::eulerAngles(amplifiedCombined.rotation)) <= .05237f &&
        glm::length(amplifiedCombined.translation) > .025f,
        "Amplified overlap did not use the bounded doubled offset cap");
    CameraEffects invalidGain;
    for (float gain : {0.0f, -1.0f, std::numeric_limits<float>::infinity(),
            std::numeric_limits<float>::quiet_NaN()})
    { strong.intensityMultiplier = gain; require(!invalidGain.emitImpact(strong), "Invalid multiplier accepted"); }

    using namespace EnduranceColossus;
    FootImpactPolicy policy;
    FootImpactEffect step;
    FootEffectRecipe recipe;
    step.lod = 0;
    require(policy.accept(step, {}, recipe) && recipe.count == 3, "Close impact missing dust");
    const auto small = recipe;
    require(std::abs(small.camera.radius - 4320.0f) < .001f && small.camera.strength == 1.5f,
        "Colossus camera reach/intensity multipliers were not applied");
    CameraEffects baseFootfall, strongerFootfall;
    auto oldCamera = small.camera;
    oldCamera.strength = 1.0f;
    baseFootfall.emitImpact(oldCamera); strongerFootfall.emitImpact(small.camera);
    baseFootfall.advance(.25f); strongerFootfall.advance(.25f);
    require(glm::length(strongerFootfall.sample({}, identity).translation -
        1.5f * baseFootfall.sample({}, identity).translation) < 1.e-7f,
        "Camera mixer lost the 1.5x footfall amplitude");
    require(!policy.accept(step, {}, recipe), "Duplicate planting emitted twice");
    step.sequence++;
    step.lod = 2;
    require(policy.accept(step, glm::dvec3(3000, 0, 0), recipe) && recipe.count == 0,
        "LOD2 footfall did not reach a distant camera without particles");
    CameraEffects distantFootfall;
    distantFootfall.emitImpact(recipe.camera); distantFootfall.advance(.25f);
    require(amount(distantFootfall.sample(glm::dvec3(3000, 0, 0), identity)) > 0,
        "Extended camera range had no actual shake");
    step.lod = 0;
    require(!policy.accept(step, {}, recipe), "Hidden impact replayed on LOD change");
    step.sequence++;
    step.lod = 1;
    require(policy.accept(step, {}, recipe) && recipe.count == 2, "LOD1 budget not reduced");
    step.sequence++;
    step.lod = 0;
    step.footRadius *= 2;
    require(policy.accept(step, {}, recipe), "Larger valid sole rejected");
    for (unsigned i = 0; i < recipe.count; ++i)
    {
        require(recipe.bursts[i].density == small.bursts[i].density && recipe.bursts[i].grains == 0,
            "Giant size increased particle count");
        require(std::abs(recipe.bursts[i].spatialScale - 2 * small.bursts[i].spatialScale) < 1.e-5f,
            "Giant dust shape did not scale");
        require(glm::length(recipe.bursts[i].point - glm::vec3(step.position)) > step.footRadius * .90f,
            "Dust starts inside the buried sole");
    }
    step.sequence++;
    step.footRadius = 400;
    require(policy.accept(step, {}, recipe), "Very large valid sole rejected");
    require(glm::length(recipe.bursts[0].point - glm::vec3(step.position)) > 360 &&
        recipe.bursts[0].spatialScale == 128,
        "Cloud size budget shrank the emission rim back inside a large sole");
    step.sequence++;
    require(policy.accept(step, glm::dvec3(5000, 0, 0), recipe) && recipe.count == 0 &&
        recipe.camera.radius == 5400.0f, "Extended shake range changed the particle budget");
    require(!policy.accept(step, {}, recipe), "Distant event replayed after camera moved");
    step.sequence++;
    require(!policy.accept(step, glm::dvec3(5400, 0, 0), recipe), "Camera reach boundary emitted effects");
    require(!policy.accept(step, {}, recipe), "Out-of-range event replayed after camera moved");
    step.sequence++;
    require(policy.accept(step, glm::dvec3(1800, 0, 0), recipe) && recipe.count == 0,
        "Dust escaped its original distance cutoff");
    policy.clear();
    step.sequence = 1; step.normal = glm::vec3(0);
    require(!policy.accept(step, {}, recipe), "Zero normal produced invalid cone");
    std::cout << "PASS camera envelopes/distance/cadence/pool and colossus extended shake range/intensity with unchanged dust budgets\n";
}
