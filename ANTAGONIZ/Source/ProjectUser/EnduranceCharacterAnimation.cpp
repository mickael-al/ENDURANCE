#include "EnduranceCharacterAnimation.hpp"
#include "ShapeBufferSkeleton.hpp"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <functional>
#include <limits>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtx/matrix_decompose.hpp>

namespace EnduranceCharacter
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
bool finite(const glm::vec3& value) { return finite(value.x) && finite(value.y) && finite(value.z); }
float smooth(float start, float end, float value)
{
    const float x = std::clamp((value - start) / (std::max)(end - start, .0001f), 0.0f, 1.0f);
    return x * x * (3.0f - 2.0f * x);
}
double wrap(double value, double duration)
{
    if (!(duration > 0)) return 0;
    const double result = std::fmod(value, duration);
    return result < 0 ? result + duration : result;
}
std::string key(const std::string& name)
{
    const auto split = name.find_last_of("|:");
    std::string result;
    for (std::size_t i = split == std::string::npos ? 0 : split + 1; i < name.size(); ++i)
        if (std::isalnum(static_cast<unsigned char>(name[i])))
            result += static_cast<char>(std::tolower(static_cast<unsigned char>(name[i])));
    return result;
}
bool gait(CharacterAnimationMode mode)
{
    return mode == CharacterAnimationMode::Walk || mode == CharacterAnimationMode::Run ||
        mode == CharacterAnimationMode::Sprint;
}
bool sliding(CharacterAnimationMode mode)
{
    return mode == CharacterAnimationMode::SlideEntry || mode == CharacterAnimationMode::SlideHold ||
        mode == CharacterAnimationMode::SlideRecovery;
}
bool idleMode(CharacterAnimationMode mode)
{ return mode == CharacterAnimationMode::Idle || mode == CharacterAnimationMode::LookAround; }
bool aerialMode(CharacterAnimationMode mode)
{
    return mode == CharacterAnimationMode::Takeoff || mode == CharacterAnimationMode::Flip ||
        mode == CharacterAnimationMode::Fall || mode == CharacterAnimationMode::FallTuck ||
        mode == CharacterAnimationMode::DiveTransition || mode == CharacterAnimationMode::Dive ||
        mode == CharacterAnimationMode::LandingPrepare || mode == CharacterAnimationMode::Landing;
}
glm::vec3 horizontal(glm::vec3 value) { value.y = 0; return value; }
glm::mat4 localTransform(const glm::vec3& position, const glm::quat& rotation, const glm::vec3& scale)
{
    // T * R * S: scale the rotation columns and write the translation directly.
    // Avoid two general matrix products for every sampled bone.
    glm::mat4 result = glm::scale(glm::mat4_cast(rotation), scale);
    result[3] = glm::vec4(position, 1.0f);
    return result;
}
}

bool CharacterAnimation::bind(const Skeleton& skeleton, const std::vector<Animation>& animations)
{
    const auto savedSettings = settings;
    *this = CharacterAnimation{};
    settings = savedSettings;
    if (skeleton.bones.empty()) return false;
    m_skeleton = &skeleton; m_animations = &animations;
    const std::size_t count = skeleton.bones.size();
    m_bind.resize(count); m_parents.resize(count);
    for (std::size_t i = 0; i < count; ++i)
    {
        const auto& bone = skeleton.bones[i];
        m_parents[i] = bone.parent;
        if (bone.parent >= static_cast<int>(count) || bone.parent == static_cast<int>(i)) return false;
        const glm::mat4 local = bone.parent < 0 ? bone.bindPose :
            glm::inverse(skeleton.bones[bone.parent].bindPose) * bone.bindPose;
        glm::vec3 skew; glm::vec4 perspective;
        if (!glm::decompose(local, m_bind[i].scale, m_bind[i].rotation,
            m_bind[i].position, skew, perspective)) return false;
        m_bind[i].rotation = glm::normalize(m_bind[i].rotation);
        if (bone.parent < 0) m_roots.push_back(i);
        const auto name = key(bone.name);
        if (name == "jbipchips" || name == "hips") m_hips = static_cast<int>(i);
        if (name == "jbiplfoot" || name == "leftfoot") m_feet[0] = static_cast<int>(i);
        if (name == "jbiprfoot" || name == "rightfoot") m_feet[1] = static_cast<int>(i);
    }
    std::vector<unsigned char> visited(count, 0);
    std::function<bool(std::size_t)> visit = [&](std::size_t i)
    {
        if (visited[i] == 2) return true;
        if (visited[i] == 1) return false;
        visited[i] = 1;
        if (m_parents[i] >= 0 && !visit(static_cast<std::size_t>(m_parents[i]))) return false;
        visited[i] = 2; m_order.push_back(i); return true;
    };
    for (std::size_t i = 0; i < count; ++i) if (!visit(i)) return false;
    // Contact measurements only consume the two foot transforms. Retain the
    // same parent-first order and arithmetic, without sampling unrelated bones.
    std::vector<unsigned char> contactBones(count, 0);
    for (int foot : m_feet)
        for (int bone = foot; bone >= 0; bone = m_parents[bone]) contactBones[bone] = 1;
    std::vector<std::size_t> contactOrder;
    for (std::size_t bone : m_order) if (contactBones[bone]) contactOrder.push_back(bone);
    if (m_hips >= 0) m_bindHip = glm::vec3(skeleton.bones[m_hips].bindPose[3]);
    if (m_feet[0] >= 0 && m_feet[1] >= 0)
        m_bindFootHeight = (std::min)(skeleton.bones[m_feet[0]].bindPose[3].y,
            skeleton.bones[m_feet[1]].bindPose[3].y);
    const std::array<std::vector<std::string>, ClipCount> names{{
        {"idle6"}, {"idle7"}, {"longbreatheandlookaround"},
        {"quickwalk"}, {"running"},
        {"leanforwardsprintinplace", "leanforwardsprint"},
        {"runtowalktransitioninplace", "runtowalktransition"},
        {"slidestop", "slidelight"}, {"barhangidle"}, {"ropehangidle", "ropehangigle"},
        {"leapoffaith"}, {"divedownandland0"}, {"divedownandland1"}
    }};
    const char* labels[] = {"Idle_6", "Idle_7", "Long_Breathe_and_Look_Around",
        "Quick_Walk", "Running", "Lean_Forward_Sprint",
        "Run_to_Walk_Transition", "slide_stop", "Bar_Hang_Idle", "Rope_Hang_Idle",
        "Leap_of_Faith", "Dive_Down_and_Land_0", "Dive_Down_and_Land_1"};
    for (std::size_t slot = 0; slot < ClipCount; ++slot)
    {
        auto& entry = m_clips[slot];
        for (std::size_t i = 0; i < animations.size(); ++i)
        {
            const auto& animation = animations[i];
            const auto normalized = key(animation.name);
            if (std::find(names[slot].begin(), names[slot].end(), normalized) == names[slot].end()) continue;
            if (!animation.sampleCount || animation.samples.size() != count * animation.sampleCount ||
                !finite(animation.sampleRate) || animation.sampleRate <= 0 ||
                !finite(animation.duration()) || animation.duration() < 0 ||
                animation.duration() * animation.sampleRate > animation.sampleCount + .001) continue;
            bool valid = true;
            for (const auto& pose : animation.samples)
                if (!finite(pose.translation) || !finite(pose.scale) || !finite(pose.rotation.x) ||
                    !finite(pose.rotation.y) || !finite(pose.rotation.z) || !finite(pose.rotation.w) ||
                    glm::dot(pose.rotation, pose.rotation) < 1e-8f)
                { valid = false; break; }
            if (!valid) continue;
            entry.index = static_cast<int>(i); entry.duration = animation.duration();
            entry.cycleDuration = entry.duration; entry.fps = animation.sampleRate;
            break;
        }
        if (entry.index < 0) { m_missing.emplace_back(labels[slot]); continue; }
        sampleRaw(entry, 0, m_a);
        std::vector<glm::mat4> first, last;
        globals(m_a, first);
        entry.rootStart.resize(m_roots.size());
        for (std::size_t r = 0; r < m_roots.size(); ++r) entry.rootStart[r] = m_a[m_roots[r]].position;
        sampleRaw(entry, entry.duration, m_b); globals(m_b, last);
        if (m_hips >= 0)
        {
            entry.hipStart = glm::vec3(first[m_hips][3]);
            entry.hipTravel = glm::vec3(last[m_hips][3]) - entry.hipStart;
            int root = m_hips;
            while (m_parents[root] >= 0) root = m_parents[root];
            entry.hipTravel -= m_b[root].position - m_a[root].position;
        }

        if (slot == static_cast<unsigned>(ClipId::Sprint))
        {
            // This exported sprint has 35 unique frames, not 34 plus a
            // duplicate endpoint. Preserve its final interval across the seam.
            float orientationDifference = 0, positionDifference = 0;
            for (std::size_t bone = 0; bone < count; ++bone)
            {
                orientationDifference = (std::max)(orientationDifference,
                    1.0f - std::abs(glm::dot(m_a[bone].rotation, m_b[bone].rotation)));
                positionDifference = (std::max)(positionDifference,
                    glm::length(m_a[bone].position - m_b[bone].position));
            }
            entry.loopSeam = orientationDifference > .00001f || positionDifference > .0001f;
            if (entry.loopSeam)
            {
                entry.cycleDuration = entry.duration + 1.0 / entry.fps;
                entry.hipTravel = glm::vec3(0);
            }
        }
        if (slot == static_cast<unsigned>(ClipId::DiveLoop))
        {
            // The supplied short dive loop has different endpoint poses. Add
            // a crossfade interval instead of jumping from its last to first.
            entry.loopSeam = true;
            entry.cycleDuration = entry.duration + (std::max)(settings.diveLoopBlendSeconds, 1.0f / entry.fps);
            entry.hipTravel = glm::vec3(0);
        }
        if (slot >= static_cast<unsigned>(ClipId::Leap)) continue;

        // Derive contact intervals from the actual exported clip when authoring
        // frame ranges cannot be represented. This runs once, never per frame.
        const auto& animation = animations[entry.index];
        const unsigned intervals = animation.sampleCount > 1 ? animation.sampleCount - (entry.loopSeam ? 0 : 1) : 0;
        if (!intervals || m_feet[0] < 0 || m_feet[1] < 0) continue;
        std::vector<std::array<glm::vec3, 2>> feet(intervals);
        std::array<float, 2> low{{1e20f, 1e20f}}, high{{-1e20f, -1e20f}};
        for (unsigned frame = 0; frame < intervals; ++frame)
        {
            sampleRaw(entry, frame / double(entry.fps), m_a, &contactOrder);
            globals(m_a, first, &contactOrder);
            for (unsigned side = 0; side < 2; ++side)
            {
                feet[frame][side] = glm::vec3(first[m_feet[side]][3]);
                low[side] = (std::min)(low[side], feet[frame][side].y);
                high[side] = (std::max)(high[side], feet[frame][side].y);
            }
        }
        // A walk file can contain several repeats. Find a repeated complete
        // left/right cycle rather than playing three steps per phase interval.
        if (slot == static_cast<unsigned>(ClipId::Walk) && intervals >= 40)
        {
            float best = (std::numeric_limits<float>::max)(); unsigned period = intervals;
            const float excursion = (std::max)(high[0] - low[0] + high[1] - low[1], .001f);
            for (unsigned candidate = 12; candidate <= intervals / 2; ++candidate)
            {
                if (intervals % candidate > 1 && candidate - intervals % candidate > 1) continue;
                double error = 0; unsigned observations = 0;
                for (unsigned frame = 0; frame + candidate < intervals; ++frame)
                    for (unsigned side = 0; side < 2; ++side)
                    {
                        const glm::vec3 difference = feet[frame][side] - feet[frame + candidate][side];
                        error += glm::dot(difference, difference); ++observations;
                    }
                const float relative = float(std::sqrt(error / (std::max)(observations, 1u))) / excursion;
                if (relative < best) { best = relative; period = candidate; }
            }
            if (best < .06f) entry.cycleDuration = period / double(entry.fps);
        }
        const unsigned cycleFrames = (std::min)(intervals,
            static_cast<unsigned>(std::lround(entry.cycleDuration * entry.fps)));
        for (unsigned side = 0; side < 2; ++side)
        {
            const float threshold = low[side] + (high[side] - low[side]) * .20f;
            unsigned bestStart = 0, bestLength = 0;
            for (unsigned start = 0; start < cycleFrames; ++start)
            {
                if (feet[start][side].y > threshold) continue;
                if (feet[(start + cycleFrames - 1) % cycleFrames][side].y <= threshold) continue;
                unsigned length = 0;
                while (length < cycleFrames && feet[(start + length) % cycleFrames][side].y <= threshold) ++length;
                if (length > bestLength) { bestStart = start; bestLength = length; }
            }
            if (!bestLength) { entry.measuredContactFrames[side] = {0, 0}; continue; }
            entry.measuredContactFrames[side] = {float(bestStart + 1), float((bestStart + bestLength - 1) % cycleFrames + 1)};
            if (slot == static_cast<unsigned>(ClipId::Walk) || slot == static_cast<unsigned>(ClipId::Run))
            {
                // The broad20% interval is useful to fade IK, but its entry
                // can precede the real footfall by70ms in the supplied run.
                // Effects get a separate low-foot crossing; authored poses,
                // contact weights and the shared gait alignment stay unchanged.
                float stanceLow = high[side];
                for (unsigned offset = 0; offset < bestLength; ++offset)
                    stanceLow = (std::min)(stanceLow, feet[(bestStart + offset) % cycleFrames][side].y);
                const float impactHeight = stanceLow + (high[side] - stanceLow) * .05f;
                for (unsigned offset = 0; offset < bestLength; ++offset)
                {
                    const unsigned frame = (bestStart + offset) % cycleFrames;
                    if (feet[frame][side].y > impactHeight) continue;
                    const unsigned previous = (frame + cycleFrames - 1) % cycleFrames;
                    const float descent = feet[previous][side].y - feet[frame][side].y;
                    const float fraction = descent > 1.e-8f ?
                        std::clamp((feet[previous][side].y - impactHeight) / descent, 0.0f, 1.0f) : 1.0f;
                    entry.footstepFrames[side] = 1.0f + float(wrap(previous + double(fraction), cycleFrames));
                    break;
                }
            }
            if (side == 0) entry.phaseOffset = float(bestStart) / float(cycleFrames);
        }
    }
    if (!available(ClipId::IdleA) && !available(ClipId::IdleB) && !available(ClipId::Walk) && !available(ClipId::Run)) return false;
    reset();
    return true;
}

void CharacterAnimation::reset()
{
    m_local = m_bind; m_from = m_bind; m_target = m_bind; m_transitionPose = m_bind;
    m_offGroundPose = m_bind; m_offGroundFrom = m_bind;
    globals(m_local, m_global);
    m_active = fallbackIdle(); m_mode = CharacterAnimationMode::Idle;
    m_time = m_phase = m_idleSeconds = 0;
    m_nextLook = (std::max)(settings.idleLookDelay, 1.0f);
    m_blendAge = m_previousSpeed = m_slowAge = 0;
    m_blendDuration = settings.blendSeconds;
    m_landingAge = m_predictionLostAge = 0;
    m_lastJumpSequence = m_lastLandingSequence = m_lastExternalLaunchSequence = 0;
    m_contactDown = {{false, false}};
    m_gaitCycle = m_footstepSequence = 0;
    m_lastFootstepCycle = {{UINT64_MAX, UINT64_MAX}};
    m_lastFootstepPhase = {{-1.0, -1.0}};
    m_publishFootsteps = false;
    m_initialized = m_wasBraking = m_slideRecoverRequested = false;
    m_wasAirborne = m_wasGrounded = m_offGroundActive = false;
    m_offGroundAge = 0; m_offGroundTime = 0;
    m_offGroundSourceBlendAge = 0; m_offGroundSourceBlendDuration = settings.blendSeconds;
    m_offGroundClip = m_active; m_offGroundMode = CharacterAnimationMode::Idle;
    m_diagnostics = {};
}

CharacterAnimation::ClipId CharacterAnimation::fallbackIdle() const
{
    for (auto id : {ClipId::IdleA, ClipId::IdleB, ClipId::Walk, ClipId::Run}) if (available(id)) return id;
    return ClipId::IdleA;
}
float CharacterAnimation::randomUnit()
{
    m_random ^= m_random << 13; m_random ^= m_random >> 17; m_random ^= m_random << 5;
    return float(m_random & 0xffffffu) / float(0x1000000u);
}
CharacterAnimation::ClipId CharacterAnimation::chooseIdle()
{
    if (available(ClipId::IdleA) && available(ClipId::IdleB)) return randomUnit() < .5f ? ClipId::IdleA : ClipId::IdleB;
    return fallbackIdle();
}
void CharacterAnimation::switchTo(CharacterAnimationMode mode, ClipId id, bool resetTime)
{
    // During a soft loss of ground, aerial transitions have their own pose.
    // Capturing the already mixed running/falling result here would feed the
    // running layer back into the fall and create a pop when its weight ends.
    m_from = m_offGroundActive && aerialMode(mode) && aerialMode(m_mode) ? m_transitionPose : m_local;
    m_blendAge = 0;
    m_blendDuration = aerialMode(mode) || aerialMode(m_mode) ? settings.aerialBlendSeconds : settings.blendSeconds;
    if (idleMode(mode) && idleMode(m_mode))
        m_blendDuration *= (std::max)(settings.idleBlendMultiplier, 1.0f);
    m_mode = mode; m_active = id;
    if (resetTime) m_time = 0;
}

void CharacterAnimation::sampleRaw(const Clip& entry, double time, std::vector<LocalPose>& output,
    const std::vector<std::size_t>* selectedBones) const
{
    if (entry.index < 0 || !m_animations) { output = m_bind; return; }
    const auto& animation = (*m_animations)[entry.index];
    const std::size_t count = m_bind.size();
    // A bound clip has a complete, validated sample for every bone. All three
    // components below are overwritten, so no bind-pose copy is needed.
    output.resize(count);
    const double frame = std::clamp(time, 0.0, entry.duration) * entry.fps;
    const auto first = static_cast<unsigned>((std::min)(frame, double(animation.sampleCount - 1)));
    const auto second = (std::min)(first + 1, animation.sampleCount - 1);
    const float alpha = std::clamp(float(frame - first), 0.0f, 1.0f);
    const auto interpolate = [&](std::size_t bone)
    {
        const auto& a = animation.samples[first * count + bone];
        const auto& b = animation.samples[second * count + bone];
        output[bone].position = glm::mix(a.translation, b.translation, alpha);
        output[bone].rotation = glm::normalize(glm::slerp(a.rotation, b.rotation, alpha));
        output[bone].scale = glm::mix(a.scale, b.scale, alpha);
    };
    if (selectedBones)
        for (std::size_t bone : *selectedBones) interpolate(bone);
    else
        for (std::size_t bone = 0; bone < count; ++bone) interpolate(bone);
}
void CharacterAnimation::sample(ClipId id, double time, std::vector<LocalPose>& output,
    CharacterAnimationMode poseMode) const
{
    const auto& entry = clip(id);
    sampleRaw(entry, time, output);
    if (entry.index < 0) return;
    if (entry.loopSeam && time > entry.duration)
    {
        const auto& animation = (*m_animations)[entry.index];
        float blend = std::clamp(float((time - entry.duration) /
            (std::max)(entry.cycleDuration - entry.duration, .0001)), 0.0f, 1.0f);
        if (id == ClipId::DiveLoop) blend = smooth(0, 1, blend);
        for (std::size_t bone = 0; bone < output.size(); ++bone)
        {
            const auto& first = animation.samples[bone];
            output[bone].position = glm::mix(output[bone].position, first.translation, blend);
            output[bone].rotation = glm::normalize(glm::slerp(output[bone].rotation, first.rotation, blend));
            output[bone].scale = glm::mix(output[bone].scale, first.scale, blend);
        }
    }
    // Remove dedicated root travel exactly, and only the linear horizontal
    // drift of Hips. Its vertical bounce and local lateral sway stay authored.
    const float fraction = entry.duration > 0 ? float(std::clamp(time / entry.duration, 0.0, 1.0)) : 0;
    const glm::vec3 drift = m_hips >= 0 ? horizontal(entry.hipStart - m_bindHip + entry.hipTravel * fraction) : glm::vec3(0);
    for (std::size_t r = 0; r < m_roots.size(); ++r)
    {
        auto& root = output[m_roots[r]];
        root.position -= horizontal(root.position - entry.rootStart[r]) + drift;
    }
    if ((id == ClipId::Leap || id == ClipId::DiveStart || id == ClipId::DiveLoop) && m_hips >= 0)
    {
        // The capsule owns all travel, including vertical motion. An aerial
        // clip may have a moving pelvis even after its root was made in-place.
        // Translate the whole hierarchy, preserving every local articulation.
        const glm::vec3 hip(boneGlobal(output, m_hips)[3]);
        glm::vec3 correction = hip - m_bindHip;
        if ((poseMode == CharacterAnimationMode::LandingPrepare || poseMode == CharacterAnimationMode::Landing) &&
            m_feet[0] >= 0 && m_feet[1] >= 0)
        {
            // Upright crouch fragments become a grounded preparation pose.
            // This keeps the crouched pelvis low without burying the feet.
            correction.y = (std::min)(boneGlobal(output, m_feet[0])[3].y,
                boneGlobal(output, m_feet[1])[3].y) - m_bindFootHeight;
        }
        for (std::size_t root : m_roots) output[root].position -= correction;
    }
}
glm::mat4 CharacterAnimation::boneGlobal(const std::vector<LocalPose>& pose, int bone) const
{
    glm::mat4 result(1);
    for (; bone >= 0; bone = m_parents[bone])
    {
        const auto& p = pose[bone];
        result = localTransform(p.position, p.rotation, p.scale) * result;
    }
    return result;
}
void CharacterAnimation::globals(const std::vector<LocalPose>& input, std::vector<glm::mat4>& output,
    const std::vector<std::size_t>* selectedOrder) const
{
    output.resize(input.size());
    for (std::size_t bone : selectedOrder ? *selectedOrder : m_order)
    {
        const auto& p = input[bone];
        const glm::mat4 local = localTransform(p.position, p.rotation, p.scale);
        output[bone] = m_parents[bone] >= 0 ? output[m_parents[bone]] * local : local;
    }
}
void CharacterAnimation::mixPoses(const std::vector<LocalPose>& first, const std::vector<LocalPose>& second,
    float amount, std::vector<LocalPose>& output) const
{
    output.resize(first.size());
    for (std::size_t i = 0; i < first.size(); ++i)
    {
        output[i].position = glm::mix(first[i].position, second[i].position, amount);
        output[i].rotation = glm::normalize(glm::slerp(first[i].rotation, second[i].rotation, amount));
        output[i].scale = glm::mix(first[i].scale, second[i].scale, amount);
    }
}
double CharacterAnimation::cycleTime(ClipId id, double phase) const
{
    const auto& entry = clip(id);
    return entry.cycleStart + wrap(phase + entry.phaseOffset, 1) * entry.cycleDuration;
}

std::array<glm::vec2, 2> CharacterAnimation::sprintContacts(bool& measured, bool& mismatch) const
{
    const auto& entry = clip(ClipId::Sprint);
    auto frames = settings.sprintContactFrames;
    const float fps = settings.sprintReferenceFps > 0 ? settings.sprintReferenceFps : entry.fps;
    mismatch = entry.index < 0 || !finite(fps) || fps <= 0;
    for (auto& interval : frames)
    {
        interval = (interval - glm::vec2(settings.sprintReferenceFirstFrame)) / (std::max)(fps, 1.0f);
        mismatch |= !finite(interval.x) || !finite(interval.y) || interval.x < 0 || interval.y < 0 ||
            interval.y == interval.x || interval.x > entry.cycleDuration + .00001 || interval.y > entry.cycleDuration + .00001;
        interval = interval * entry.fps + glm::vec2(1);
    }
    measured = mismatch && settings.allowMeasuredSprintContacts && entry.index >= 0 &&
        entry.measuredContactFrames[0].x > 0 && entry.measuredContactFrames[1].x > 0;
    if (measured) return entry.measuredContactFrames;
    if (mismatch) return {{{0, 0}, {0, 0}}};
    return frames;
}
float CharacterAnimation::contactWeight(float frame, const glm::vec2& interval, float lastFrame) const
{
    if (interval.x <= 0 || interval.y <= 0) return 0;
    const float period = (std::max)(lastFrame - 1.0f, 1.0f);
    const float width = interval.y >= interval.x ? interval.y - interval.x + 1 :
        period - interval.x + interval.y + 1;
    const float relative = float(wrap(frame - interval.x + .5f, period));
    if (relative > width) return 0;
    const float edge = (std::min)(1.5f, width * .3f);
    return smooth(0, edge, relative) * (1.0f - smooth(width - edge, width, relative));
}

void CharacterAnimation::evaluateGait(float speed, float dt, ClipId& dominant, double& dominantTime,
    CharacterAnimationMode mode, bool publishDiagnostics)
{
    ClipId first = ClipId::Walk, second = ClipId::Run;
    float blend = smooth(settings.walkToRunSpeed - settings.gaitBlendWidth,
        settings.walkToRunSpeed + settings.gaitBlendWidth, speed);
    if (speed >= settings.walkToRunSpeed + settings.gaitBlendWidth)
    {
        first = ClipId::Run; second = ClipId::Sprint;
        blend = smooth(settings.runToSprintSpeed - settings.gaitBlendWidth,
            settings.runToSprintSpeed + settings.gaitBlendWidth, speed);
    }
    if (!available(first)) first = available(second) ? second : fallbackIdle();
    if (!available(second)) second = first;
    dominant = blend < .5f ? first : second;
    const auto baseRate = [&](ClipId id)
    {
        if (id == ClipId::Walk) return .85f + .30f * smooth(0, settings.walkToRunSpeed, speed);
        if (id == ClipId::Run) return .90f + .20f * smooth(settings.walkToRunSpeed, settings.runToSprintSpeed, speed);
        return 1.0f;
    };
    bool measured, mismatch;
    const auto contacts = sprintContacts(measured, mismatch);
    const float burst = smooth(settings.fastContactStartSpeed, settings.maximumRunSpeed, speed);
    // Measure contact entry in the same continuous gait phase used by pose
    // blending. Counting crossings inside the bounded clock integration keeps
    // a short sprint stance from disappearing between two rendered frames.
    std::array<double, 2> footstepPhases{{-1.0, -1.0}};
    const bool publishFootsteps = publishDiagnostics && m_publishFootsteps && dt > 0 &&
        (dominant == ClipId::Walk || dominant == ClipId::Run || dominant == ClipId::Sprint);
    if (publishFootsteps)
    {
        const auto& entry = clip(dominant);
        const auto& intervals = dominant == ClipId::Sprint ? contacts : entry.measuredContactFrames;
        const double period = entry.cycleDuration * entry.fps;
        for (unsigned side = 0; side < 2; ++side)
        {
            const auto interval = intervals[side];
            if (period <= 0 || interval.x <= 0 || interval.y <= 0) continue;
            const float width = interval.y >= interval.x ? interval.y - interval.x + 1 :
                float(period) - interval.x + interval.y + 1;
            const float edge = (std::min)(1.5f, width * .3f);
            // Sprint follows its authored contact range. Walk/run use the
            // separately measured low-foot impact inside their broad IK range.
            const double frame = dominant == ClipId::Sprint ? interval.x - .5 + edge * .5 : entry.footstepFrames[side];
            if (frame <= 0) continue;
            footstepPhases[side] = wrap(((frame - 1) / entry.fps - entry.cycleStart) /
                entry.cycleDuration - entry.phaseOffset, 1);
        }
    }
    float lastRate = 1;
    // Bounded integration avoids skipping an entire short contact at low FPS.
    const unsigned steps = (std::max)(1u, static_cast<unsigned>(std::ceil(dt * 240.0f)));
    const float step = dt / steps;
    for (unsigned i = 0; i < steps; ++i)
    {
        const float frame = 1.0f + float(cycleTime(ClipId::Sprint, m_phase)) * clip(ClipId::Sprint).fps;
        const float contact = (std::max)(contactWeight(frame, contacts[0], 1 + float(clip(ClipId::Sprint).cycleDuration) * clip(ClipId::Sprint).fps),
            contactWeight(frame, contacts[1], 1 + float(clip(ClipId::Sprint).cycleDuration) * clip(ClipId::Sprint).fps));
        const float contactRate = 1 + ((std::max)(1.0f, settings.fastContactMultiplier) - 1) * burst;
        const float multiplier = glm::mix(1.0f, contactRate, contact);
        const auto rate = [&](ClipId id) { return baseRate(id) * (id == ClipId::Sprint ? multiplier : 1); };
        const double firstCadence = rate(first) / (std::max)(clip(first).cycleDuration, .1);
        const double secondCadence = rate(second) / (std::max)(clip(second).cycleDuration, .1);
        const double advance = step * ((1 - blend) * firstCadence + blend * secondCadence);
        if (publishFootsteps && advance > 0 && advance < 1)
        {
            std::array<FootstepEvent, 2> crossings{};
            unsigned count = 0;
            for (unsigned side = 0; side < 2; ++side)
            {
                if (footstepPhases[side] < 0) continue;
                double distance = wrap(footstepPhases[side] - m_phase, 1);
                if (distance <= 1.e-9) distance = 1; // Start is exclusive; end is inclusive.
                if (distance > advance + 1.e-9) continue;
                const double phase = double(m_gaitCycle) + m_phase + distance;
                const auto cycle = static_cast<std::uint64_t>(std::floor(phase + 1.e-9));
                // Clip blends may move an entry across the phase seam. The
                // shared cycle identity and minimum swing phase suppress a
                // second impact without tying effects to idle IK reanchoring.
                if (m_lastFootstepCycle[side] == cycle || phase - m_lastFootstepPhase[side] < .35) continue;
                m_lastFootstepCycle[side] = cycle;
                m_lastFootstepPhase[side] = phase;
                const float elapsed = step * (float(i) + float(distance / advance));
                crossings[count++] = {0, side, std::clamp(dt - elapsed, 0.0f, dt)};
            }
            if (count == 2 && crossings[1].ageSeconds > crossings[0].ageSeconds)
                std::swap(crossings[0], crossings[1]);
            for (unsigned crossing = 0; crossing < count; ++crossing)
            {
                crossings[crossing].sequence = ++m_footstepSequence;
                if (m_diagnostics.footstepCount < m_diagnostics.footsteps.size())
                    m_diagnostics.footsteps[m_diagnostics.footstepCount++] = crossings[crossing];
            }
        }
        // Normal playback crosses at most one cycle per240Hz substep. Treat
        // extreme custom rates as a new event epoch instead of accumulating a
        // huge backlog; this has no effect on the sampled animation phase.
        if (advance >= 0 && advance < 1)
            m_gaitCycle += m_phase + advance >= 1 ? 1 : 0;
        else
        {
            m_gaitCycle = 0;
            m_lastFootstepCycle = {{UINT64_MAX, UINT64_MAX}};
            m_lastFootstepPhase = {{-1.0, -1.0}};
        }
        m_phase = wrap(m_phase + advance, 1);
        lastRate = rate(dominant);
    }
    sample(first, cycleTime(first, m_phase), m_a, mode);
    sample(second, cycleTime(second, m_phase), m_b, mode);
    mixPoses(m_a, m_b, blend, m_target);
    dominantTime = cycleTime(dominant, m_phase);
    if (!publishDiagnostics) return;
    m_diagnostics.playbackRate = lastRate;
    m_diagnostics.normalizedPhase = float(m_phase);
    m_diagnostics.sprintContactFrames = contacts;
    m_diagnostics.measuredSprintContacts = measured;
    m_diagnostics.sprintContactRangeMismatch = mismatch;
    // Fade contact influence with the sprint blend; do not claim that the
    // walk/run clips have these same authored foot timings.
    const float sprintWeight = second == ClipId::Sprint ? blend : first == ClipId::Sprint ? 1 : 0;
    if (sprintWeight > .95f && (!mismatch || measured))
    {
        const float frame = 1 + float(cycleTime(ClipId::Sprint, m_phase)) * clip(ClipId::Sprint).fps;
        const float end = 1 + float(clip(ClipId::Sprint).cycleDuration) * clip(ClipId::Sprint).fps;
        m_diagnostics.hasContactWeights = true;
        for (unsigned side = 0; side < 2; ++side) m_diagnostics.contactWeights[side] = contactWeight(frame, contacts[side], end);
    }
}

void CharacterAnimation::evaluateOffGroundSource(float speed, float dt)
{
    if (gait(m_offGroundMode))
    {
        // Reuse the normal sampler and its continuous phase, without replacing
        // the airborne target or publishing ground-contact IK in mid-air.
        m_target.swap(m_offGroundPose);
        ClipId dominant = m_offGroundClip;
        evaluateGait(speed, dt, dominant, m_offGroundTime, m_offGroundMode, false);
        m_target.swap(m_offGroundPose);
        m_offGroundClip = dominant;
    }
    else
    {
        const auto& source = clip(m_offGroundClip);
        m_offGroundTime = idleMode(m_offGroundMode) ? wrap(m_offGroundTime + dt, source.duration) :
            (std::min)(m_offGroundTime + dt, source.duration);
        sample(m_offGroundClip, m_offGroundTime, m_offGroundPose, m_offGroundMode);
    }
    m_offGroundSourceBlendAge += dt;
    const float weight = smooth(0, (std::max)(m_offGroundSourceBlendDuration, .001f), m_offGroundSourceBlendAge);
    mixPoses(m_offGroundFrom, m_offGroundPose, weight, m_offGroundPose);
}

void CharacterAnimation::describe(ClipId active, double time, float speed)
{
    const auto& entry = clip(active);
    m_diagnostics.mode = m_mode;
    m_diagnostics.activeClip = entry.index >= 0 ? (*m_animations)[entry.index].name : "";
    m_diagnostics.frame = 1.0f + float(std::clamp(time, 0.0, entry.duration)) * entry.fps;
    const float authorFps = settings.aerialReferenceFps > 0 ? settings.aerialReferenceFps : entry.fps;
    m_diagnostics.authoringFrame = float(std::clamp(time, 0.0, entry.duration)) * authorFps + settings.aerialReferenceFirstFrame;
    if (active == ClipId::Sprint)
    {
        const float fps = settings.sprintReferenceFps > 0 ? settings.sprintReferenceFps : entry.fps;
        m_diagnostics.sprintReferenceFrame = float(time) * fps + settings.sprintReferenceFirstFrame;
    }
    m_diagnostics.speed = speed;
    m_diagnostics.locomotionPhase = float(m_phase);
    m_diagnostics.offGroundTransition = m_offGroundActive;
    m_diagnostics.offGroundBlendWeight = m_offGroundActive ?
        smooth(0, (std::max)(settings.offGroundBlendSeconds, .001f), m_offGroundAge) : 0.0f;
    m_diagnostics.missingClip = entry.index < 0;
    if (!gait(m_mode)) m_diagnostics.normalizedPhase = entry.duration > 0 ? float(time / entry.duration) : 0;
}

double CharacterAnimation::authorTime(ClipId id, float frame) const
{
    const auto& entry = clip(id);
    const float fps = settings.aerialReferenceFps > 0 ? settings.aerialReferenceFps : entry.fps;
    return std::clamp(double(frame - settings.aerialReferenceFirstFrame) / (std::max)(fps, 1.0f),
        0.0, entry.duration);
}
void CharacterAnimation::beginAerial(CharacterAnimationMode mode, ClipId id, float frame)
{
    const double time = authorTime(id, frame);
    // Adjacent pieces of one action already join exactly; keep their motion
    // continuous instead of restarting a crossfade at every frame marker.
    if (id == m_active && aerialMode(m_mode) && std::abs(m_time - time) < .0001)
        m_mode = mode;
    else switchTo(mode, id);
    m_time = time;
}
bool CharacterAnimation::evaluateAirborne(const LocomotionState& state, float dt, bool jumpEdge, bool launchEdge)
{
    if (!available(ClipId::Leap) && !available(ClipId::DiveStart)) return false;
    if (!m_wasAirborne || jumpEdge || launchEdge || !aerialMode(m_mode))
    {
        if (jumpEdge && !state.externallyLaunched && state.velocity.y > .1f && available(ClipId::Leap))
            beginAerial(CharacterAnimationMode::Takeoff, ClipId::Leap, settings.leapTakeoffStart);
        else if (available(ClipId::DiveStart))
            beginAerial(CharacterAnimationMode::FallTuck, ClipId::DiveStart, settings.aerialReferenceFirstFrame);
        else beginAerial(CharacterAnimationMode::Fall, ClipId::Leap, settings.leapFlipEnd);
        m_predictionLostAge = 0;
    }
    const bool predicted = state.landingPredicted && finite(state.predictedLandingSeconds) &&
        state.predictedLandingSeconds >= 0;
    const bool approaching = predicted && state.velocity.y <= .1f &&
        state.predictedLandingSeconds <= (std::max)(settings.landingLeadSeconds, .05f);
    m_predictionLostAge = predicted ? 0 : m_predictionLostAge + dt;
    if (approaching && m_mode != CharacterAnimationMode::LandingPrepare)
    {
        beginAerial(CharacterAnimationMode::LandingPrepare,
            available(ClipId::DiveStart) ? ClipId::DiveStart : ClipId::Leap,
            available(ClipId::DiveStart) ? settings.aerialReferenceFirstFrame : settings.leapTuckEnd);
        // A short fall can be shorter than a complete clip crossfade. Prepare
        // immediately enough to face feet-down before the physical impact.
        m_blendDuration = (std::max)(.04f, (std::min)(m_blendDuration, state.predictedLandingSeconds * .5f));
    }
    else if (m_mode == CharacterAnimationMode::LandingPrepare && m_predictionLostAge > .35f)
    {
        // The landing surface may move away. Resume the fall instead of
        // remaining permanently tucked for a contact that will not happen.
        beginAerial(CharacterAnimationMode::FallTuck,
            available(ClipId::DiveStart) ? ClipId::DiveStart : ClipId::Leap,
            available(ClipId::DiveStart) ? settings.aerialReferenceFirstFrame : settings.leapFlatEnd);
    }
    const auto advance = [&](double end)
    {
        m_time = (std::min)(m_time + dt, end);
        return m_time >= end - 1e-8;
    };
    switch (m_mode)
    {
        case CharacterAnimationMode::Takeoff:
            if (advance(authorTime(ClipId::Leap, settings.leapTakeoffEnd)))
            {
                const double flipSeconds = authorTime(ClipId::Leap, settings.leapFlipEnd) - m_time;
                // Ordinary low jumps do not have time to complete the flip.
                // A running leap or a long open drop can use its full arc.
                const bool roomForFlip = state.takeoffSpeed >= 8.0f &&
                    (!predicted || state.predictedLandingSeconds > flipSeconds + settings.landingLeadSeconds);
                beginAerial(roomForFlip ? CharacterAnimationMode::Flip : CharacterAnimationMode::Fall,
                    ClipId::Leap, roomForFlip ? settings.leapTakeoffEnd : settings.leapFlipEnd);
            }
            break;
        case CharacterAnimationMode::Flip:
            if (advance(authorTime(ClipId::Leap, settings.leapFlipEnd)))
                beginAerial(CharacterAnimationMode::Fall, ClipId::Leap, settings.leapFlipEnd);
            break;
        case CharacterAnimationMode::Fall:
            if (advance(authorTime(ClipId::Leap, settings.leapFlatEnd)))
                beginAerial(CharacterAnimationMode::FallTuck, ClipId::Leap, settings.leapFlatEnd);
            break;
        case CharacterAnimationMode::FallTuck:
            if (m_active == ClipId::Leap)
            {
                if (advance(authorTime(ClipId::Leap, settings.leapEnd)) && available(ClipId::DiveStart))
                    beginAerial(CharacterAnimationMode::FallTuck, ClipId::DiveStart, settings.aerialReferenceFirstFrame);
            }
            else if (advance(authorTime(ClipId::DiveStart, settings.diveCrouchEnd)))
                beginAerial(CharacterAnimationMode::DiveTransition, ClipId::DiveStart, settings.diveCrouchEnd);
            break;
        case CharacterAnimationMode::DiveTransition:
            if (advance(authorTime(ClipId::DiveStart, settings.diveTransitionEnd)) && available(ClipId::DiveLoop))
                beginAerial(CharacterAnimationMode::Dive, ClipId::DiveLoop, settings.aerialReferenceFirstFrame);
            break;
        case CharacterAnimationMode::Dive:
            m_time = wrap(m_time + dt, clip(ClipId::DiveLoop).cycleDuration);
            break;
        case CharacterAnimationMode::LandingPrepare:
            advance(authorTime(m_active, m_active == ClipId::DiveStart ? settings.diveCrouchEnd : settings.leapEnd));
            break;
        default: break;
    }
    sample(m_active, m_time, m_target, m_mode);
    m_idleSeconds = 0;
    return true;
}

bool CharacterAnimation::update(const LocomotionState& state, float deltaSeconds, bool forceReset)
{
    m_diagnostics.footstepCount = 0;
    m_diagnostics.footsteps = {};
    m_publishFootsteps = false;
    if (!m_skeleton || !m_animations || m_bind.empty() || !finite(deltaSeconds) || deltaSeconds < 0) return false;
    for (float value : {settings.maximumRunSpeed, settings.walkToRunSpeed, settings.runToSprintSpeed,
        settings.gaitBlendWidth, settings.blendSeconds, settings.idleBlendMultiplier, settings.idleSpeed, settings.idleLookDelay,
        settings.slideMinimumSpeed, settings.slideRecoverySpeed, settings.slideHoldFrame,
        settings.slideRecoveryEndFrame, settings.fastContactStartSpeed, settings.fastContactMultiplier,
        settings.sprintReferenceFps, settings.sprintReferenceFirstFrame, settings.aerialReferenceFps,
        settings.aerialReferenceFirstFrame, settings.aerialBlendSeconds, settings.offGroundBlendSeconds, settings.landingLeadSeconds,
        settings.landingRecoverySeconds, settings.landingMoveBlendSeconds, settings.diveLoopBlendSeconds, settings.leapTakeoffStart,
        settings.leapTakeoffEnd, settings.leapFlipEnd, settings.leapFlatEnd, settings.leapTuckEnd,
        settings.leapEnd, settings.diveCrouchEnd, settings.diveTransitionEnd})
        if (!finite(value)) return false;
    if (forceReset) reset();
    const float dt = (std::min)(deltaSeconds, .25f);
    const float speed = glm::length(horizontal(state.relativeVelocity));
    if (!finite(speed)) return false;
    if (!m_initialized)
    {
        m_active = chooseIdle(); m_mode = CharacterAnimationMode::Idle;
        sample(m_active, 0, m_local, m_mode); m_from = m_local; m_target = m_local; m_transitionPose = m_local;
        m_blendAge = settings.blendSeconds; m_initialized = true;
        m_lastLandingSequence = state.landingSequence;
        if (state.grounded) m_lastJumpSequence = state.jumpSequence;
    }
    if (available(ClipId::DiveLoop))
    {
        auto& dive = m_clips[static_cast<unsigned>(ClipId::DiveLoop)];
        const float frameSeconds = 1.0f / dive.fps;
        dive.cycleDuration = dive.duration + std::clamp(settings.diveLoopBlendSeconds, frameSeconds, (std::max)(frameSeconds, .5f));
    }
    m_diagnostics.hasContactWeights = false;
    m_diagnostics.contactWeights = {{0, 0}};
    m_diagnostics.playbackRate = 1;
    if (state.waitingForCollision)
    {
        globals(m_local, m_global); describe(m_active, m_time, speed); return true;
    }
    const bool moving = speed > (std::max)(settings.idleSpeed, .01f);
    const bool isHanging = state.mode == LocomotionMode::Hanging;
    const bool airborne = !state.grounded && !isHanging;
    m_publishFootsteps = !forceReset && dt > 0 && state.grounded && !state.spawnPending &&
        !isHanging && state.mode == LocomotionMode::Grounded;
    // A shockwave is not a voluntary leap or a brief terrain crest. Restart
    // the authored fall behind the physical ragdoll, including a second hit
    // while airborne; landing prediction can still select feet-down recovery.
    const bool launchEdge = state.externallyLaunched &&
        state.externalLaunchSequence != m_lastExternalLaunchSequence;
    const bool jumpEdge = !state.externallyLaunched && state.jumpSequence != m_lastJumpSequence;
    const bool justLanded = state.grounded && (m_wasAirborne || state.landingSequence != m_lastLandingSequence);
    const float offGroundSeconds = (std::max)(settings.offGroundBlendSeconds, 0.0f);
    const bool briefGroundLoss = justLanded && !jumpEdge && m_offGroundActive &&
        m_offGroundAge < offGroundSeconds - .00001f;
    if (jumpEdge || state.externallyLaunched || !airborne || m_offGroundAge >= offGroundSeconds)
        m_offGroundActive = false;
    const bool startedOffGround = airborne && !m_wasAirborne && m_wasGrounded &&
        !jumpEdge && !state.externallyLaunched && offGroundSeconds > 0;
    if (startedOffGround)
    {
        // A terrain crest is not an intentional jump. Keep evaluating the
        // running cycle while smoothly introducing the already-playing fall.
        m_offGroundActive = true; m_offGroundAge = 0;
        m_offGroundClip = m_active; m_offGroundMode = m_mode; m_offGroundTime = m_time;
        m_offGroundFrom = m_from;
        m_offGroundSourceBlendAge = m_blendAge; m_offGroundSourceBlendDuration = m_blendDuration;
    }
    // A brake held before impact must be honored on the first grounded frame,
    // even though it no longer has a fresh input edge at that instant.
    const bool brakeEdge = state.braking && (!m_wasBraking || justLanded || m_mode == CharacterAnimationMode::Landing);
    const bool crossingToWalk = m_previousSpeed > settings.walkToRunSpeed + .25f &&
        speed <= settings.walkToRunSpeed + .25f && speed < m_previousSpeed;
    const bool wantsSlide = !airborne && !isHanging && brakeEdge &&
        speed >= settings.slideMinimumSpeed && available(ClipId::Slide);
    const bool wantsSlow = !airborne && !isHanging && available(ClipId::Slow) &&
        ((brakeEdge && speed > settings.walkToRunSpeed) || (crossingToWalk && !justLanded));

    if (airborne)
    {
        if (!evaluateAirborne(state, dt, jumpEdge, launchEdge))
        {
            // Optional authored actions may be absent in another character.
            // Preserve the last pose rather than fabricating an airborne gait.
            m_mode = CharacterAnimationMode::Airborne;
            globals(m_local, m_global); describe(m_active, m_time, speed);
            m_previousSpeed = speed; m_wasBraking = state.braking; m_idleSeconds = 0;
            m_wasAirborne = true; m_lastJumpSequence = state.jumpSequence;
            m_wasGrounded = false; m_offGroundActive = false;
            m_lastLandingSequence = state.landingSequence;
            m_lastExternalLaunchSequence = state.externalLaunchSequence;
            return true;
        }
        if (startedOffGround)
        {
            // The outer half-second fade already handles departure from the
            // ground; start the fall clock now instead of applying a second
            // frozen-pose transition underneath it.
            m_from = m_target; m_blendAge = m_blendDuration;
        }
    }
    else if (isHanging)
    {
        if (available(ClipId::Hang) && m_mode != CharacterAnimationMode::Hanging)
            switchTo(CharacterAnimationMode::Hanging, ClipId::Hang);
        if (available(ClipId::Hang))
        { m_time = wrap(m_time + dt, clip(m_active).duration); sample(m_active, m_time, m_target, m_mode); }
        else m_target = m_local;
    }
    else
    {
        const bool resumeMoving = moving && (justLanded || m_mode == CharacterAnimationMode::Landing);
        if (justLanded && !moving && !briefGroundLoss && (available(ClipId::DiveStart) || available(ClipId::Leap)))
        {
            beginAerial(CharacterAnimationMode::Landing,
                available(ClipId::DiveStart) ? ClipId::DiveStart : ClipId::Leap,
                available(ClipId::DiveStart) ? settings.aerialReferenceFirstFrame : settings.leapTuckEnd);
            m_blendDuration = (std::min)(m_blendDuration, .08f);
            m_landingAge = 0;
        }
        if (m_mode == CharacterAnimationMode::Landing && !moving)
        {
            // A stationary impact can retain its crouched recovery. As soon
            // as motion resumes, the regular gait/braking path below takes
            // over in this same update, without waiting for this clip to end.
            m_landingAge += dt;
            m_time = (std::min)(m_time + dt, authorTime(m_active,
                m_active == ClipId::DiveStart ? settings.diveCrouchEnd : settings.leapEnd));
            sample(m_active, m_time, m_target, m_mode);
            if (m_landingAge >= (std::max)(settings.landingRecoverySeconds, .06f))
            {
                switchTo(CharacterAnimationMode::Idle, chooseIdle());
                sample(m_active, 0, m_target, m_mode);
            }
        }
        else
        {
            if (wantsSlide && !sliding(m_mode))
            { switchTo(CharacterAnimationMode::SlideEntry, ClipId::Slide); m_slideRecoverRequested = false; }
            else if (wantsSlow && !sliding(m_mode) && m_mode != CharacterAnimationMode::RunToWalk)
            { switchTo(CharacterAnimationMode::RunToWalk, ClipId::Slow); m_slowAge = 0; }

            if (sliding(m_mode))
            {
                const auto& slide = clip(ClipId::Slide);
                const double hold = std::clamp(double(settings.slideHoldFrame - 1) / slide.fps, 0.0, slide.duration);
                const double end = std::clamp(double(settings.slideRecoveryEndFrame - 1) / slide.fps, hold, slide.duration);
                m_slideRecoverRequested |= speed <= settings.slideRecoverySpeed ||
                    (!state.braking && state.inputAmount > .05f);
                if (m_mode == CharacterAnimationMode::SlideEntry)
                {
                    m_time = (std::min)(m_time + dt, hold);
                    if (m_time >= hold - 1e-8) m_mode = CharacterAnimationMode::SlideHold;
                }
                if (m_mode == CharacterAnimationMode::SlideHold && m_slideRecoverRequested)
                    m_mode = CharacterAnimationMode::SlideRecovery;
                else if (m_mode == CharacterAnimationMode::SlideRecovery) m_time = (std::min)(m_time + dt, end);
                sample(ClipId::Slide, m_time, m_target, m_mode);
                if (m_mode == CharacterAnimationMode::SlideRecovery && m_time >= end - 1e-8)
                {
                    // Publish the recovery endpoint before the next state's blend.
                    m_local = m_target;
                    switchTo(CharacterAnimationMode::Idle, chooseIdle());
                    m_target = m_from;
                }
            }
            else if (m_mode == CharacterAnimationMode::RunToWalk)
            {
                m_slowAge += dt;
                m_time = (std::min)(m_time + dt, clip(m_active).duration);
                const bool accelerateAgain = !state.braking && state.inputAmount > .05f && speed > m_previousSpeed + .01f;
                const bool stopped = !moving && m_slowAge >= .20f;
                if (m_time >= clip(m_active).duration || accelerateAgain || stopped)
                    switchTo(CharacterAnimationMode::Idle, chooseIdle());
                sample(m_active, m_time, m_target, m_mode);
            }
            else if (moving)
            {
                const auto mode = speed < settings.walkToRunSpeed ? CharacterAnimationMode::Walk :
                    speed < settings.runToSprintSpeed ? CharacterAnimationMode::Run : CharacterAnimationMode::Sprint;
                if (m_mode != mode)
                {
                    const ClipId id = mode == CharacterAnimationMode::Walk ? ClipId::Walk :
                        mode == CharacterAnimationMode::Run ? ClipId::Run : ClipId::Sprint;
                    switchTo(mode, id, false);
                }
                ClipId dominant = m_active; double sampleTime = 0;
                evaluateGait(speed, dt, dominant, sampleTime, m_mode);
                m_active = dominant; m_time = sampleTime;
                m_idleSeconds = 0; m_nextLook = (std::max)(settings.idleLookDelay, 1.0f);
            }
            else
            {
                m_idleSeconds += dt;
                if (m_mode != CharacterAnimationMode::Idle && m_mode != CharacterAnimationMode::LookAround)
                    switchTo(CharacterAnimationMode::Idle, chooseIdle());
                if (m_mode == CharacterAnimationMode::Idle && m_idleSeconds >= m_nextLook && available(ClipId::Look))
                    switchTo(CharacterAnimationMode::LookAround, ClipId::Look);
                m_time += dt;
                if (m_time >= clip(m_active).duration)
                {
                    const bool wasLook = m_mode == CharacterAnimationMode::LookAround;
                    switchTo(CharacterAnimationMode::Idle, chooseIdle());
                    if (wasLook) m_nextLook = m_idleSeconds + (std::max)(settings.idleLookDelay, 1.0f) + randomUnit() * 12;
                }
                sample(m_active, m_time, m_target, m_mode);
            }
        }
        if (resumeMoving)
            m_blendDuration = (std::max)(settings.landingMoveBlendSeconds, .001f);
    }
    m_blendAge += dt;
    float amount = smooth(0, (std::max)(m_blendDuration, .001f), m_blendAge);
    mixPoses(m_from, m_target, amount, m_transitionPose);
    if (airborne && m_offGroundActive)
    {
        const float sourceDt = (std::min)(dt, (std::max)(offGroundSeconds - m_offGroundAge, 0.0f));
        evaluateOffGroundSource(speed, sourceDt);
        m_offGroundAge += sourceDt;
        amount = smooth(0, (std::max)(offGroundSeconds, .001f), m_offGroundAge);
        mixPoses(m_offGroundPose, m_transitionPose, amount, m_local);
    }
    else m_local = m_transitionPose;
    globals(m_local, m_global);
    describe(m_active, m_time, speed);
    m_diagnostics.blendWeight = amount;
    for (unsigned side = 0; side < 2; ++side)
    {
        const bool down = m_diagnostics.hasContactWeights && m_diagnostics.contactWeights[side] > .5f;
        if (down && !m_contactDown[side]) ++m_diagnostics.footfallSequence;
        m_contactDown[side] = down;
    }
    m_previousSpeed = speed; m_wasBraking = state.braking;
    m_wasAirborne = airborne; m_lastJumpSequence = state.jumpSequence;
    m_wasGrounded = state.grounded && !isHanging;
    m_lastLandingSequence = state.landingSequence;
    m_lastExternalLaunchSequence = state.externalLaunchSequence;
    return true;
}
}
