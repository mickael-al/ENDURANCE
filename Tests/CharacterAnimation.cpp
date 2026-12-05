#include "EnduranceCharacterAnimation.hpp"
#include "EnduranceCharacterAsset.hpp"
#include "EnduranceFootstepContact.hpp"
#include "ModelManager.hpp"
#include "ShapeBufferSkeleton.hpp"
#include "ShapeBufferBase.hpp"
#include "Debug.hpp"
#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <limits>
#include <set>
#include <stdexcept>
#include <glm/gtc/matrix_transform.hpp>

namespace Ge
{
void Debug::Warn(const char* format, ...)
{
    va_list arguments; va_start(arguments, format);
    std::vfprintf(stderr, format, arguments); va_end(arguments); std::fputc('\n', stderr);
}
void Debug::Info(const char*, ...) {}
ShapeBufferBase::ShapeBufferBase(std::vector<Vertex>&, std::vector<std::uint32_t>&, GraphicsDataMisc*)
{ throw std::runtime_error("Animation fixture must not allocate GPU meshes"); }
ShapeBufferBase::~ShapeBufferBase() = default;
void ShapeBufferBase::SetupVAO(unsigned int) {}
unsigned int ShapeBufferBase::getIndiceSize() const { return 0; }
}

using namespace EnduranceCharacter;
namespace
{
void require(bool success, const char* message)
{ if (!success) throw std::runtime_error(message); }
LocomotionState ground(float speed = 0)
{
    LocomotionState state;
    state.grounded = true; state.waitingForCollision = state.spawnPending = false;
    state.mode = LocomotionMode::Grounded;
    state.velocity = state.relativeVelocity = {0, 0, speed};
    state.inputAmount = speed > 0 ? 1 : 0;
    return state;
}
void step(CharacterAnimation& player, LocomotionState state, float duration, float fps = 120)
{
    const int frames = static_cast<int>(std::lround(duration * fps));
    for (int i = 0; i < frames; ++i) require(player.update(state, 1 / fps), "Animation update failed");
}
float difference(const std::vector<glm::mat4>& a, const std::vector<glm::mat4>& b)
{
    float maximum = 0;
    for (std::size_t i = 0; i < a.size(); ++i)
        for (unsigned col = 0; col < 4; ++col)
            for (unsigned row = 0; row < 4; ++row)
                maximum = std::max(maximum, std::abs(a[i][col][row] - b[i][col][row]));
    return maximum;
}
void validate(const CharacterAnimation& player, const Skeleton& skeleton)
{
    require(player.pose().size() == skeleton.bones.size(), "Pose lost skeleton bones");
    for (const auto& matrix : player.pose())
        for (unsigned col = 0; col < 4; ++col)
            for (unsigned row = 0; row < 4; ++row)
                require(std::isfinite(matrix[col][row]), "Non-finite authored pose");
    for (const auto* name : {"J_Bip_L_LowerLeg", "J_Bip_L_Foot", "J_Bip_R_LowerLeg", "J_Bip_R_Foot"})
    {
        const auto found = skeleton.nameToID.find(name);
        if (found == skeleton.nameToID.end()) continue;
        const int bone = found->second, parent = skeleton.bones[bone].parent;
        if (parent < 0) continue;
        const float reference = glm::distance(glm::vec3(skeleton.bones[bone].bindPose[3]),
            glm::vec3(skeleton.bones[parent].bindPose[3]));
        const float length = glm::distance(glm::vec3(player.pose()[bone][3]), glm::vec3(player.pose()[parent][3]));
        require(std::abs(length - reference) < (std::max)(.02f, reference * .002f),
            "Aerial sampling or transition stretched a leg");
    }
}

void footsteps(const Skeleton& skeleton, const std::vector<Animation>& clips)
{
    struct Contact { unsigned foot; double seconds; };
    auto collect = [](const CharacterAnimation& player, float dt, double now,
        std::vector<Contact>& contacts, std::uint64_t& previousSequence,
        std::array<double, 2>& previousContact)
    {
        const auto& diagnostic = player.diagnostics();
        require(diagnostic.footstepCount <= diagnostic.footsteps.size(),
            "Footstep producer exceeded its bounded event queue");
        for (unsigned i = 0; i < diagnostic.footstepCount; ++i)
        {
            const auto& event = diagnostic.footsteps[i];
            require(event.foot < 2 && event.sequence > previousSequence,
                "Footstep identity was repeated or lost its left/right side");
            require(std::isfinite(event.ageSeconds) && event.ageSeconds >= 0 && event.ageSeconds <= dt + .00001f,
                "Footstep age refers outside the animation interval that produced it");
            const double seconds = now - event.ageSeconds;
            require(seconds - previousContact[event.foot] > .08,
                "A contact or gait transition emitted the same foot twice without another stride");
            if (!contacts.empty()) require(seconds >= contacts.back().seconds - .00001,
                "Footstep queue is not in contact-time order");
            previousSequence = event.sequence; previousContact[event.foot] = seconds;
            contacts.push_back({event.foot, seconds});
        }
    };
    // A whole short sprint contact can pass between15Hz renders. Counts and
    // timestamps must still agree with high-rate sampling for both feet.
    for (float speed : {2.0f, 8.0f, 40.0f})
    {
        std::vector<Contact> reference;
        for (float fps : {120.0f, 60.0f, 30.0f, 15.0f})
        {
            CharacterAnimation player; require(player.bind(skeleton, clips), "Footstep fixture bind failed");
            const float dt = 1 / fps;
            std::vector<Contact> contacts;
            std::uint64_t previousSequence = 0;
            std::array<double, 2> previousContact{{-1, -1}};
            for (unsigned frame = 0; frame < unsigned(8 * fps); ++frame)
            {
                require(player.update(ground(speed), dt), "Footstep gait update failed");
                collect(player, dt, (frame + 1) / double(fps), contacts, previousSequence, previousContact);
            }
            std::array<unsigned, 2> counts{{0, 0}};
            for (const auto& contact : contacts) ++counts[contact.foot];
            require(counts[0] >= 5 && counts[1] >= 5 && std::abs(int(counts[0]) - int(counts[1])) <= 1,
                "An authored walking/running/sprint gait did not publish alternating foot contacts");
            if (reference.empty()) reference = contacts;
            else
            {
                require(contacts.size() == reference.size(),
                    "Low render frequency skipped or duplicated authored foot contacts");
                for (std::size_t i = 0; i < contacts.size(); ++i)
                    require(contacts[i].foot == reference[i].foot &&
                        std::abs(contacts[i].seconds - reference[i].seconds) < .015,
                        "Footstep timing changed with render frequency instead of following the authored phase");
            }
        }
    }

    // A low-stance interval begins before the sole actually reaches the
    // ground. The exported run previously fired its dust67–75ms too early.
    // Observe settled authored poses at120Hz, independent of source units:
    // each reported impact must lie in the lowest tenth of that foot's lift.
    const std::array<int, 2> footBones{{skeleton.nameToID.at("J_Bip_L_Foot"),
        skeleton.nameToID.at("J_Bip_R_Foot")}};
    for (float speed : {2.0f, 8.0f})
    {
        CharacterAnimation contactPose;
        require(contactPose.bind(skeleton, clips), "Footstep height fixture bind failed");
        step(contactPose, ground(speed), 1);
        std::array<float, 2> low{{1e20f, 1e20f}}, high{{-1e20f, -1e20f}}, impactHigh{{-1e20f, -1e20f}};
        std::array<unsigned, 2> impactCount{{0, 0}};
        for (unsigned frame = 0; frame < 6 * 120; ++frame)
        {
            require(contactPose.update(ground(speed), 1.0f / 120), "Footstep height update failed");
            for (unsigned side = 0; side < 2; ++side)
            {
                const float y = contactPose.pose()[footBones[side]][3].y;
                low[side] = std::min(low[side], y); high[side] = std::max(high[side], y);
            }
            const auto& d = contactPose.diagnostics();
            for (unsigned i = 0; i < d.footstepCount; ++i)
            {
                const auto side = d.footsteps[i].foot;
                ++impactCount[side];
                impactHigh[side] = std::max(impactHigh[side], contactPose.pose()[footBones[side]][3].y);
            }
        }
        for (unsigned side = 0; side < 2; ++side)
        {
            require(impactCount[side] >= 4 && high[side] - low[side] > .001f,
                "Footstep height fixture did not observe complete strides and contact events");
            require((impactHigh[side] - low[side]) / (high[side] - low[side]) < .10f,
                "Walk/run footstep fired while the authored foot was still descending above its low contact range");
        }
    }

    CharacterAnimation player; require(player.bind(skeleton, clips), "Footstep transition fixture bind failed");
    std::vector<Contact> contacts;
    std::uint64_t previousSequence = 0;
    std::array<double, 2> previousContact{{-1, -1}};
    // Cross both gait blends repeatedly while the common stride phase runs.
    // Neither selecting another clip nor changing its contact window is a new
    // impact for a foot that is already in its current stance.
    for (unsigned frame = 0; frame < 120 * 10; ++frame)
    {
        const float seconds = frame / 120.0f;
        const float speed = 9 + 7 * std::sin(seconds * 1.8f);
        require(player.update(ground(speed), 1.0f / 120), "Footstep blend update failed");
        collect(player, 1.0f / 120, (frame + 1) / 120.0, contacts, previousSequence, previousContact);
    }
    require(contacts.size() > 15, "Gait blends permanently disarmed footstep events");

    auto noEvents = [&](LocomotionState state, float dt, const char* message)
    {
        require(player.update(state, dt), "Footstep exclusion update failed");
        require(player.diagnostics().footstepCount == 0, message);
    };
    // First obtain a nonempty queue so each exclusion also proves that the
    // previous frame's events cannot leak through an early-return branch.
    auto prime = [&]()
    {
        for (unsigned frame = 0; frame < 240; ++frame)
        {
            require(player.update(ground(40), 1.0f / 120), "Footstep prime update failed");
            if (player.diagnostics().footstepCount) return;
        }
        require(false, "Footstep fixture could not produce a contact before an exclusion");
    };
    prime(); noEvents(ground(40), 0, "Zero elapsed simulation time replayed a footstep");
    prime(); require(!player.update(ground(40), std::numeric_limits<float>::quiet_NaN()) &&
        player.diagnostics().footstepCount == 0, "Rejected frame time left stale footstep events queued");
    prime(); noEvents(ground(), 1.0f / 120, "Idle or stopping into idle emitted footstep dust");
    prime(); auto paused = ground(40); paused.waitingForCollision = true;
    noEvents(paused, 1.0f / 120, "Waiting for collision replayed a stale footstep");
    prime(); auto air = ground(40); air.grounded = false; air.mode = LocomotionMode::Airborne;
    air.velocity.y = -2;
    for (unsigned frame = 0; frame < 60; ++frame)
    {
        air.airborneSeconds = (frame + 1) / 120.0f;
        noEvents(air, 1.0f / 120, "A live running-to-fall blend emitted footstep dust in mid-air");
    }
    prime(); auto hanging = air; hanging.mode = LocomotionMode::Hanging;
    noEvents(hanging, 1.0f / 120, "Hanging emitted a ground footstep");
    prime(); player.reset();
    require(player.diagnostics().footstepCount == 0, "Reset left old footstep events queued");
    noEvents(ground(40), 0, "Reset/zero-delta initialization invented a footstep");
    prime(); require(player.update(ground(40), 1.0f / 120, true), "Forced footstep reset failed");
    require(player.diagnostics().footstepCount == 0,
        "Forced reset published an initial stance as a new impact");
}

void audibleFootsteps(const Skeleton& skeleton, const std::vector<Animation>& clips,
    const FBXSkinnedData& asset)
{
    std::vector<AssetMeshView> views;
    for (std::size_t i = 0; i < asset.meshVertexList.size(); ++i)
        views.push_back({classify(asset.meshMetadata[i].meshName, asset.meshMetadata[i].materialName),
            &asset.meshVertexList[i]});
    const auto normalization = normalizeCharacter(views, skeleton.bindTransform, 1.7f);
    require(normalization.valid, "Footstep audio fixture failed to normalize the actual character");
    // Physics probes the preceding displayed pose, rebased to its latest root.
    // Rendering interpolates a root up to one 60Hz physics tick behind it.
    // At 40m/s this is 0.667m, before the authored foot's own movement. The old
    // dust-plane gate silently rejected most sounds even with valid terrain.
    for (float speed : {2.0f, 8.0f, 25.0f, 40.0f})
        for (float fps : {120.0f, 60.0f, 30.0f, 15.0f})
            for (float physicsAhead : {0.0f, 1.0f / 60})
            {
                CharacterAnimation animation;
                LocomotionPose pose;
                require(animation.bind(skeleton, clips) && pose.bind(skeleton),
                    "Unable to bind animation and IK for footstep audio");
                auto state = ground(speed);
                std::array<glm::vec3, 2> previousOffsets{{{.1f, 0, 0}, {-.1f, 0, 0}}};
                std::array<unsigned, 2> authored{{0, 0}}, audible{{0, 0}};
                for (unsigned frame = 0; frame < unsigned(8 * fps); ++frame)
                {
                    state.seconds = (frame + 1) / double(fps);
                    state.position = {0, 0, speed * float(state.seconds)};
                    for (unsigned side = 0; side < 2; ++side)
                    {
                        auto& probe = state.footProbes[side];
                        probe.valid = true;
                        probe.surface.anchor.id = 1;
                        probe.surface.kind = Ge::SurfaceKind::ProceduralTerrain;
                        probe.surface.normal = {0, 1, 0};
                        probe.surface.point = state.position + previousOffsets[side] +
                            glm::vec3(0, 0, speed * physicsAhead);
                        probe.surface.point.y = 0;
                    }
                    require(animation.update(state, 1 / fps), "High-speed authored gait update failed");
                    const auto& diagnostic = animation.diagnostics();
                    pose.setFootContactWeights(diagnostic.contactWeights, diagnostic.hasContactWeights);
                    require(pose.update(animation.pose(), state,
                        glm::translate(glm::mat4(1), state.position) * normalization.meshToCharacter, 1 / fps),
                        "High-speed ground IK update failed");
                    for (unsigned side = 0; side < 2; ++side)
                        previousOffsets[side] = pose.footProbePositions()[side] - state.position;
                    if (frame < unsigned(fps)) continue; // Allow idle-to-gait blending to settle.
                    for (unsigned i = 0; i < diagnostic.footstepCount; ++i)
                    {
                        const auto& event = diagnostic.footsteps[i];
                        ++authored[event.foot];
                        FootstepContact contact;
                        if (!footstepAudioContact(event, state, contact)) continue;
                        ++audible[event.foot];
                        require(glm::length(contact.point - (state.footProbes[event.foot].surface.point +
                            glm::vec3(0, .012f, 0))) < .00001f,
                            "Audio extrapolated its contact beyond the validated terrain probe");
                    }
                }
                require(authored[0] >= 5 && authored[1] >= 5,
                    "High-speed audio regression did not exercise both feet");
                require(audible == authored,
                    "Valid high-speed authored steps were silenced by render/physics pose disagreement");
            }
}
}

namespace
{
void externalLaunchRecovery(const Skeleton& skeleton, const std::vector<Animation>& clips)
{
    for (float fps : {30.0f, 60.0f, 120.0f})
    {
        const float dt = 1.0f / fps;
        CharacterAnimation player;
        require(player.bind(skeleton, clips), "External launch fixture bind failed");
        step(player, ground(40), 1, fps);
        auto launched = ground(40);
        launched.grounded = false; launched.mode = LocomotionMode::Airborne;
        launched.velocity.y = 25; launched.relativeVelocity = launched.velocity;
        launched.externallyLaunched = true; launched.externalLaunchSequence = 1;
        player.update(launched, dt);
        require(!player.diagnostics().offGroundTransition &&
            player.diagnostics().mode == CharacterAnimationMode::FallTuck &&
            player.diagnostics().footstepCount == 0,
            "A sprint shockwave retained the outgoing running fade or started a voluntary leap");
        step(player, launched, .25f, fps);
        require(player.diagnostics().authoringFrame > 10,
            "An ongoing external launch restarted the aerial clip every frame");
        validate(player, skeleton);

        auto waiting = launched; waiting.waitingForCollision = true;
        const auto held = player.pose();
        step(player, waiting, .25f, fps);
        require(difference(held, player.pose()) < .00001f,
            "Streaming wait advanced the launched authored pose");
        launched.velocity.y = -10; launched.relativeVelocity = launched.velocity;
        launched.landingPredicted = true; launched.predictedLandingSeconds = .45f;
        player.update(launched, dt);
        require(player.diagnostics().mode == CharacterAnimationMode::LandingPrepare,
            "A launched character did not prepare feet-down before the forecast landing");

        // A second impact during recovery must return to the airborne segment,
        // even though the character was already airborne before this hit.
        launched.velocity.y = 25; launched.landingPredicted = false;
        launched.predictedLandingSeconds = -1; ++launched.externalLaunchSequence;
        player.update(launched, dt);
        require(player.diagnostics().mode == CharacterAnimationMode::FallTuck &&
            player.diagnostics().authoringFrame <= dt * 60 + .01f,
            "Repeated airborne impact retained a stale landing preparation");
        auto landed = ground(8); landed.externalLaunchSequence = launched.externalLaunchSequence;
        landed.landingSequence = 1;
        step(player, landed, .1f, fps);
        require(player.diagnostics().mode == CharacterAnimationMode::Run &&
            player.diagnostics().blendWeight > .999f,
            "Ragdoll landing delayed the ordinary moving recovery");
        validate(player, skeleton);

        player.reset(); step(player, ground(8), .5f, fps);
        auto crest = launched; crest.externallyLaunched = false;
        crest.externalLaunchSequence = 0; crest.velocity.y = -1;
        player.update(crest, dt);
        require(player.diagnostics().offGroundTransition,
            "Ordinary terrain crest no longer uses its grace fade");
        player.update(launched, dt);
        require(!player.diagnostics().offGroundTransition,
            "A shockwave did not cancel an already-running terrain-crest fade");

        player.reset(); step(player, ground(8), .5f, fps);
        auto jumping = crest; jumping.velocity.y = 20; jumping.jumpSequence = 1;
        jumping.takeoffSpeed = 8;
        player.update(jumping, dt);
        require(player.diagnostics().mode == CharacterAnimationMode::Takeoff,
            "Voluntary jump no longer starts its authored takeoff");
        jumping.externallyLaunched = true; jumping.externalLaunchSequence = 3;
        player.update(jumping, dt);
        require(player.diagnostics().mode == CharacterAnimationMode::FallTuck &&
            !player.diagnostics().offGroundTransition,
            "External hit during voluntary takeoff kept the intentional jump sequence");
        validate(player, skeleton);
    }
}
}

int main()
{
    try
    {
        const char* path = "ENDURANCE/Ressources/Model/Character/Endurance.fbx";
        Skeleton skeleton;
        const auto asset = Ge::ModelManager::loadFBXSkinnedData(skeleton, path, false);
        require(!asset.meshVertexList.empty(), "Character FBX missing");
        std::vector<std::vector<Vertex>> vertices;
        std::vector<std::vector<std::uint32_t>> indices;
        Ge::ShapeBufferSkeleton buffer(vertices, indices, skeleton, nullptr);
        require(buffer.loadAnimation(path), "FBX clips missing");
        const auto& clips = buffer.getAnimations();
        CharacterAnimation player;
        require(player.bind(skeleton, clips), "Unable to bind shipped authored clips");
        require(player.missingClips().empty(), "Required named clip not recognized");
        require(!player.update(ground(), std::numeric_limits<float>::infinity()) &&
            !player.update(ground(), std::numeric_limits<float>::quiet_NaN()),
            "Non-finite frame time entered the animation clock");
        player.settings.maximumRunSpeed = std::numeric_limits<float>::quiet_NaN();
        require(!player.update(ground(40), .01f), "Invalid animation settings entered the sampler");
        player.settings = {};
        player.settings.landingMoveBlendSeconds = std::numeric_limits<float>::quiet_NaN();
        require(!player.update(ground(20), .01f), "Invalid moving-landing blend entered the sampler");
        player.settings = {};

        footsteps(skeleton, clips);
        audibleFootsteps(skeleton, clips, asset);
        externalLaunchRecovery(skeleton, clips);

        // Idle selection happens only at cycle boundaries, and a long idle
        // eventually gives way to the authored look-around before returning.
        std::set<std::string> idleClips;
        bool sawLook = false, returnedFromLook = false;
        for (int i = 0; i < 120 * 65; ++i)
        {
            require(player.update(ground(), 1.0f / 120), "Idle update failed");
            const auto& d = player.diagnostics();
            if (d.mode == CharacterAnimationMode::Idle)
            { idleClips.insert(d.activeClip); returnedFromLook |= sawLook; }
            sawLook |= d.mode == CharacterAnimationMode::LookAround;
            require(d.activeClip.find("Arise") == std::string::npos, "Unused Arise was selected");
        }
        require(idleClips.size() == 2 && sawLook && returnedFromLook, "Random idle / delayed look-around incomplete");
        CharacterAnimation idleBlend;
        idleBlend.settings.idleLookDelay = 1.0f;
        require(idleBlend.bind(skeleton, clips), "Idle blend fixture bind failed");
        step(idleBlend, ground(), 1.22f);
        require(idleBlend.diagnostics().mode == CharacterAnimationMode::LookAround &&
            idleBlend.diagnostics().blendWeight < .6f, "Idle transition did not last 2.5 times longer");
        step(idleBlend, ground(), .36f);
        require(idleBlend.diagnostics().blendWeight > .99f, "Idle transition did not finish");
        step(idleBlend, ground(8), .23f);
        require(idleBlend.diagnostics().mode == CharacterAnimationMode::Run &&
            idleBlend.diagnostics().blendWeight > .99f, "Long idle blend slowed the response to movement");

        for (const auto& example : std::vector<std::pair<float, const char*>>{{2, "Quick_Walk"}, {8, "Running"}, {22, "Lean_Forward_Sprint"}})
        {
            player.reset(); step(player, ground(example.first), 1);
            require(player.diagnostics().activeClip.find(example.second) != std::string::npos, "Wrong authored speed tier");
            validate(player, skeleton);
        }
        // Walk_Backward may remain in the exported asset, but it is no longer
        // part of locomotion. Removing it must change neither required clips
        // nor selected actions, playback timing, or the resulting poses.
        auto forwardClips = clips;
        forwardClips.erase(std::remove_if(forwardClips.begin(), forwardClips.end(), [](const Animation& clip) {
            return clip.name.find("Walk_Backward") != std::string::npos;
        }), forwardClips.end());
        require(forwardClips.size() < clips.size(), "Unused-action fixture did not remove the backward asset");
        CharacterAnimation fullAsset, forwardOnly;
        require(fullAsset.bind(skeleton, clips) && forwardOnly.bind(skeleton, forwardClips) &&
            forwardOnly.missingClips().empty(), "Unused backward action is still required");
        for (float speed : {0.0f, 2.0f, 8.0f, 22.0f, 40.0f, 8.0f, 0.0f})
            for (unsigned frame = 0; frame < 30; ++frame)
            {
                fullAsset.update(ground(speed), 1.0f / 60);
                forwardOnly.update(ground(speed), 1.0f / 60);
                require(fullAsset.diagnostics().activeClip.find("Walk_Backward") == std::string::npos &&
                    fullAsset.diagnostics().activeClip == forwardOnly.diagnostics().activeClip &&
                    difference(fullAsset.pose(), forwardOnly.pose()) < .001f,
                    "Unused backward asset affected forward locomotion");
            }

        // Rotating the character or camera does not restart the running clock.
        CharacterAnimation turned, straight;
        require(turned.bind(skeleton, clips) && straight.bind(skeleton, clips), "Clock fixture bind failed");
        for (int i = 0; i < 240; ++i)
        {
            auto state = ground(18);
            straight.update(state, 1.0f / 120);
            state.forward = {std::sin(i * .03f), 0, std::cos(i * .03f)};
            state.aimDirection = -state.forward;
            turned.update(state, 1.0f / 120);
        }
        require(std::abs(turned.diagnostics().normalizedPhase - straight.diagnostics().normalizedPhase) < 1e-6f,
            "Turning restarted or altered the animation clock");

        // The confirmed right-foot range crosses 35 -> 0. Contact timing and
        // fast playback must remain active on both sides of this seam.
        player.reset(); bool rightBefore = false, rightAfter = false, fastContact = false, normalFlight = false;
        for (int i = 0; i < 1200; ++i)
        {
            player.update(ground(40), 1.0f / 240);
            const auto& d = player.diagnostics();
            require(!d.sprintContactRangeMismatch && !d.measuredSprintContacts, "Valid wrapped sprint range was rejected");
            if (d.sprintReferenceFrame > 33.5f && d.contactWeights[1] > .3f) rightBefore = true;
            if (d.sprintReferenceFrame < 4.5f && d.contactWeights[1] > .3f) rightAfter = true;
            fastContact |= d.playbackRate > 2.4f;
            normalFlight |= std::abs(d.playbackRate - 1.0f) < .01f &&
                d.sprintReferenceFrame > 26 && d.sprintReferenceFrame < 30;
            validate(player, skeleton);
        }
        require(rightBefore && rightAfter && fastContact && normalFlight,
            "Sprint must accelerate only contact phases and preserve normal flight speed");

        // The sprint export contains 35 unique frames. Its missing duplicate
        // endpoint is supplied by interpolation, not a pose discontinuity.
        player.reset(); step(player, ground(22), .5f);
        const int leftFoot = skeleton.nameToID.at("J_Bip_L_Foot");
        const int rightFoot = skeleton.nameToID.at("J_Bip_R_Foot");
        float previousFrame = player.diagnostics().sprintReferenceFrame;
        auto previousPose = player.pose(); bool crossedSeam = false;
        for (int i = 0; i < 1200; ++i)
        {
            player.update(ground(22), 1.0f / 1200);
            const float frame = player.diagnostics().sprintReferenceFrame;
            if (previousFrame > 34 && frame < 1)
            {
                crossedSeam = true;
                for (int foot : {leftFoot, rightFoot})
                    require(glm::length(glm::vec3(player.pose()[foot][3] - previousPose[foot][3])) < 2.0f,
                        "Sprint last-to-first seam causes a foot teleport");
            }
            previousFrame = frame; previousPose = player.pose();
        }
        require(crossedSeam, "Sprint seam fixture did not cross the loop boundary");

        CharacterAnimation lowFps, highFps;
        lowFps.bind(skeleton, clips); highFps.bind(skeleton, clips);
        step(lowFps, ground(40), 3, 30); step(highFps, ground(40), 3, 120);
        require(std::abs(lowFps.diagnostics().normalizedPhase - highFps.diagnostics().normalizedPhase) < .02f,
            "Contact time warping depends too strongly on render frame rate");

        // An explicit mismatch can be inspected/fixed, or use measured contacts;
        // it must never silently wrap a malformed authoring frame reference.
        player.settings.sprintContactFrames[1] = {300, 400};
        player.settings.allowMeasuredSprintContacts = false;
        player.update(ground(40), .01f);
        require(player.diagnostics().sprintContactRangeMismatch && !player.diagnostics().hasContactWeights,
            "Out-of-range contact timing was silently accepted");
        player.settings.allowMeasuredSprintContacts = true;
        player.update(ground(40), .01f);
        require(player.diagnostics().measuredSprintContacts && player.diagnostics().hasContactWeights,
            "Measured contact fallback was not available");
        player.settings = {};

        // Crossing a small terrain crest keeps the authored running cycle
        // alive during the half-second fall fade. Its phase survives contact
        // returning early, without playing a crouched landing on every bump.
        for (float fps : {30.0f, 60.0f, 120.0f})
        {
            const float dt = 1.0f / fps;
            CharacterAnimation crest, continuous, sourceOnly, falling, directFall;
            sourceOnly.settings.offGroundBlendSeconds = 1000;
            directFall.settings.offGroundBlendSeconds = 0;
            for (auto* subject : {&crest, &continuous, &sourceOnly, &falling, &directFall})
            {
                require(subject->bind(skeleton, clips), "Ground-loss fixture failed to bind");
                step(*subject, ground(8), 1, fps);
            }
            auto airborne = ground(8);
            airborne.grounded = false; airborne.mode = LocomotionMode::Airborne;
            airborne.velocity.y = -1;
            for (int i = 0; i < int(std::lround(.2f * fps)); ++i)
            {
                airborne.airborneSeconds = (i + 1) * dt;
                crest.update(airborne, dt); sourceOnly.update(airborne, dt);
                continuous.update(ground(8), dt);
                require(std::abs(crest.diagnostics().locomotionPhase -
                    continuous.diagnostics().locomotionPhase) < .00001f,
                    "Running phase froze or restarted during loss of ground");
                require(difference(sourceOnly.pose(), continuous.pose()) < .002f,
                    "Outgoing ground-loss pose froze instead of playing its gait");
                require(crest.diagnostics().mode != CharacterAnimationMode::Takeoff,
                    "An ordinary loss of ground was treated as a jump");
                validate(crest, skeleton);
            }
            require(crest.diagnostics().offGroundTransition &&
                std::abs(crest.diagnostics().offGroundBlendWeight - .352f) < .002f,
                "Loss-of-ground transition did not use the half-second fade");
            auto contact = ground(8); contact.landingSequence = 1;
            for (int i = 0; i < int(std::lround(.3f * fps)); ++i)
            {
                crest.update(contact, dt); continuous.update(ground(8), dt);
                require(crest.diagnostics().mode == CharacterAnimationMode::Run &&
                    !crest.diagnostics().offGroundTransition,
                    "A brief terrain bump forced a crouched landing");
                require(std::abs(crest.diagnostics().locomotionPhase -
                    continuous.diagnostics().locomotionPhase) < .00001f,
                    "Returning from a brief ground loss restarted the running phase");
                if ((i + 1) * dt >= .06f)
                    require(crest.diagnostics().blendWeight > .9999f,
                        "Brief ground loss did not use the short moving-contact blend");
            }
            require(difference(crest.pose(), continuous.pose()) < .002f,
                "Brief ground loss did not blend back to the uninterrupted gait");

            crest.reset(); step(crest, ground(8), .3f, fps);
            float lostGroundSeconds = 0;
            while (lostGroundSeconds < .49f)
            {
                const float advance = (std::min)(dt, .49f - lostGroundSeconds);
                crest.update(airborne, advance); lostGroundSeconds += advance;
            }
            crest.update(contact, dt);
            require(crest.diagnostics().mode == CharacterAnimationMode::Run,
                "Recontact near the grace deadline inserted crouched recovery");
            float contactBlendSeconds = dt;
            while (crest.diagnostics().blendWeight < .9999f && contactBlendSeconds <= .08f)
            {
                crest.update(contact, dt); contactBlendSeconds += dt;
            }
            require(contactBlendSeconds <= .08001f && crest.diagnostics().blendWeight > .9999f,
                "Recontact near the grace deadline did not resume gait within .08 seconds");

            // A late landing forecast starts an internal aerial transition
            // just before the outer fade ends. Ending that fade must not
            // reintroduce a frozen or partially running transition source.
            for (int i = 0; i < int(std::lround(.8f * fps)); ++i)
            {
                airborne.airborneSeconds = (i + 1) * dt;
                airborne.landingPredicted = airborne.airborneSeconds >= .45f;
                airborne.predictedLandingSeconds = airborne.landingPredicted ? .55f : -1;
                falling.update(airborne, dt); directFall.update(airborne, dt);
                if (airborne.airborneSeconds >= .5f)
                    require(difference(falling.pose(), directFall.pose()) < .003f,
                        "Aerial transition popped when the outgoing gait fade ended");
                validate(falling, skeleton);
            }
            require(falling.diagnostics().mode == CharacterAnimationMode::LandingPrepare &&
                !falling.diagnostics().offGroundTransition,
                "Landing forecast failed during a running-to-fall transition");

            falling.reset(); step(falling, ground(8), .3f, fps);
            airborne.landingPredicted = false; airborne.predictedLandingSeconds = -1;
            step(falling, airborne, .6f, fps);
            require(falling.diagnostics().mode == CharacterAnimationMode::DiveTransition &&
                falling.diagnostics().authoringFrame > 34 && !falling.diagnostics().offGroundTransition,
                "Fall clip restarted when its half-second running fade ended");

            // An explicit jump, including a coyote jump during the fade, has
            // priority. Waiting for streamed collision freezes both clocks.
            falling.reset(); step(falling, ground(8), .3f, fps);
            step(falling, airborne, .1f, fps);
            auto waiting = airborne; waiting.waitingForCollision = true;
            const auto heldPose = falling.pose();
            const auto heldDiagnostics = falling.diagnostics();
            step(falling, waiting, .3f, fps);
            require(difference(heldPose, falling.pose()) < .00001f &&
                falling.diagnostics().locomotionPhase == heldDiagnostics.locomotionPhase &&
                falling.diagnostics().offGroundBlendWeight == heldDiagnostics.offGroundBlendWeight,
                "Waiting for collision advanced the ground-loss fade or gait");
            airborne.jumpSequence = 1; airborne.velocity.y = 20; airborne.takeoffSpeed = 8;
            falling.update(airborne, dt);
            require(falling.diagnostics().mode == CharacterAnimationMode::Takeoff &&
                !falling.diagnostics().offGroundTransition,
                "A coyote jump was delayed by the running-to-fall fade");
            falling.reset(); step(falling, ground(8), .3f, fps);
            falling.update(airborne, dt);
            require(falling.diagnostics().mode == CharacterAnimationMode::Takeoff &&
                !falling.diagnostics().offGroundTransition,
                "An intentional grounded jump did not start Takeoff immediately");
            airborne.jumpSequence = 0; airborne.velocity.y = -1;
            falling.update(airborne, dt, true);
            require(!falling.diagnostics().offGroundTransition &&
                falling.diagnostics().locomotionPhase == 0,
                "Reset in mid-air reused an old outgoing running cycle");

            // A landing can briefly find a surface and lose it again. Its
            // outgoing crouch must keep the foot-aligned pelvis height while
            // a new fall fades in, rather than instantly recentering Hips.
            contact = ground(); contact.landingSequence = 1;
            step(falling, contact, .2f, fps);
            require(falling.diagnostics().mode == CharacterAnimationMode::Landing,
                "Repeated-contact fixture did not reach landing recovery");
            const auto crouchedLanding = falling.pose();
            CharacterAnimation continuedLanding = falling;
            falling.settings.offGroundBlendSeconds = 1000;
            falling.update(airborne, 0);
            require(falling.diagnostics().offGroundTransition &&
                difference(crouchedLanding, falling.pose()) < .001f,
                "Losing contact during landing changed the outgoing pelvis height");
            falling.update(airborne, dt); continuedLanding.update(contact, dt);
            require(difference(falling.pose(), continuedLanding.pose()) < .002f,
                "Outgoing landing source did not preserve the evolving grounded crouch");

            falling.reset(); falling.update(ground(8), .04f);
            const auto partiallyBlendedRun = falling.pose();
            falling.update(airborne, 0);
            require(difference(partiallyBlendedRun, falling.pose()) < .001f,
                "Loss of ground interrupted an unfinished ground transition with a pop");
        }

        // High-speed opposing input plays entry once, holds the slide at 45,
        // then recovers only to 91 before returning to the normal locomotion.
        player.reset(); step(player, ground(30), .5f);
        auto braking = ground(25); braking.braking = true;
        step(player, braking, 1.4f);
        require(player.diagnostics().mode == CharacterAnimationMode::SlideHold &&
            std::abs(player.diagnostics().frame - 45) < .01f, "Slide did not hold authored frame45");
        const auto slidePose = player.pose(); step(player, braking, .5f);
        require(difference(slidePose, player.pose()) < .001f, "Held slide pose kept moving");
        bool sawRecovery = false;
        for (int i = 0; i < 240; ++i)
        {
            player.update(ground(), 1.0f / 120);
            if (player.diagnostics().mode == CharacterAnimationMode::SlideRecovery)
            {
                sawRecovery = true;
                require(player.diagnostics().frame <= 91.001f, "Slide played into the running tail");
            }
        }
        require(sawRecovery && player.diagnostics().mode == CharacterAnimationMode::Idle,
            "Slide did not recover into idle");

        player.reset(); step(player, ground(8), .3f);
        auto mediumBrake = ground(7); mediumBrake.braking = true;
        player.update(mediumBrake, .01f);
        require(player.diagnostics().mode == CharacterAnimationMode::RunToWalk, "Medium brake skipped run-to-walk");
        player.reset(); step(player, ground(5), .3f);
        player.update(ground(4.6f), .01f);
        require(player.diagnostics().mode == CharacterAnimationMode::RunToWalk, "Coasting through walk tier skipped transition");

        // A short physical jump is interruptible: takeoff comes from Leap,
        // but the controller prepares feet-down instead of forcing its full
        // 3-second acrobatic sequence into a sub-second flight.
        player.reset(); step(player, ground(3), .5f);
        auto air = ground(3); air.grounded = false; air.mode = LocomotionMode::Airborne;
        air.jumpSequence = 1; air.takeoffSpeed = 3;
        bool sawTakeoff = false, sawPrepare = false, sawFlip = false;
        for (int i = 0; i < 100; ++i)
        {
            air.airborneSeconds = float(i) / 120;
            air.velocity.y = 7.5f - 18 * air.airborneSeconds;
            air.landingPredicted = true;
            air.predictedLandingSeconds = (std::max)(0.0f, 5.0f / 6 - air.airborneSeconds);
            player.update(air, 1.0f / 120);
            sawTakeoff |= player.diagnostics().mode == CharacterAnimationMode::Takeoff;
            sawPrepare |= player.diagnostics().mode == CharacterAnimationMode::LandingPrepare;
            sawFlip |= player.diagnostics().mode == CharacterAnimationMode::Flip;
            validate(player, skeleton);
        }
        require(sawTakeoff && sawPrepare && !sawFlip, "Short jump missed takeoff or attempted a full backflip");
        auto landed = ground(3); landed.jumpSequence = 1; landed.landingSequence = 1;
        player.update(landed, 1.0f / 120);
        require(player.diagnostics().mode == CharacterAnimationMode::Walk,
            "Moving physical landing did not resume walking immediately");
        step(player, landed, .6f);
        require(player.diagnostics().mode == CharacterAnimationMode::Walk, "Landing did not return to locomotion");

        // Physics already owns the impact. A moving character must resume its
        // gait in that update, completing the short visual blend in <= .08 s.
        // Held opposing input instead selects the appropriate braking action.
        for (float fps : {30.0f, 60.0f, 120.0f})
        {
            const float dt = 1.0f / fps;
            struct ImpactCase { float speed; bool braking; CharacterAnimationMode mode; };
            for (const auto& impact : std::vector<ImpactCase>{
                {3, false, CharacterAnimationMode::Walk},
                {8, false, CharacterAnimationMode::Run},
                {20, false, CharacterAnimationMode::Sprint},
                {8, true, CharacterAnimationMode::RunToWalk},
                {20, true, CharacterAnimationMode::SlideEntry}})
            {
                CharacterAnimation landingPlayer;
                require(landingPlayer.bind(skeleton, clips), "Moving impact fixture failed to bind");
                step(landingPlayer, ground(20), .3f, fps);
                auto falling = ground(20); falling.grounded = false;
                falling.mode = LocomotionMode::Airborne; falling.velocity.y = -20;
                falling.braking = impact.braking;
                step(landingPlayer, falling, 1.0f, fps);
                auto contact = ground(impact.speed); contact.landingSequence = 1;
                contact.braking = impact.braking;
                landingPlayer.update(contact, dt);
                require(landingPlayer.diagnostics().mode == impact.mode,
                    "Moving impact did not select its gait/brake in the same update");
                float blendElapsed = dt;
                while (landingPlayer.diagnostics().blendWeight < .9999f && blendElapsed <= .08f)
                {
                    landingPlayer.update(contact, dt); blendElapsed += dt;
                    require(landingPlayer.diagnostics().mode == impact.mode,
                        "Moving landing blend inserted idle or crouched recovery");
                    validate(landingPlayer, skeleton);
                }
                require(blendElapsed <= .08001f && landingPlayer.diagnostics().blendWeight > .9999f,
                    "Moving impact took longer than .08 seconds to blend into locomotion");
            }

            CharacterAnimation stationaryLanding;
            require(stationaryLanding.bind(skeleton, clips), "Stationary impact fixture failed to bind");
            auto falling = ground(); falling.grounded = false;
            falling.mode = LocomotionMode::Airborne; falling.velocity.y = -20;
            step(stationaryLanding, falling, .5f, fps);
            auto contact = ground(); contact.landingSequence = 1;
            step(stationaryLanding, contact, .1f, fps);
            require(stationaryLanding.diagnostics().mode == CharacterAnimationMode::Landing,
                "Stationary impact lost its crouched recovery");
            CharacterAnimation resumed = stationaryLanding;
            contact = ground(20); contact.landingSequence = 1;
            resumed.update(contact, dt);
            require(resumed.diagnostics().mode == CharacterAnimationMode::Sprint,
                "Movement started during Landing waited for recovery to finish");
            step(resumed, contact, .06f, fps);
            require(resumed.diagnostics().mode == CharacterAnimationMode::Sprint &&
                resumed.diagnostics().blendWeight > .9999f,
                "Departure during Landing did not use the short movement blend");
            contact = ground(); contact.landingSequence = 1;
            step(stationaryLanding, contact, .15f, fps);
            require(stationaryLanding.diagnostics().mode == CharacterAnimationMode::Landing,
                "Stationary recovery was shortened by the moving-impact rule");
            step(stationaryLanding, contact, .2f, fps);
            require(stationaryLanding.diagnostics().mode == CharacterAnimationMode::Idle,
                "Stationary recovery failed to return to idle");
        }

        // Open-air running leaps can complete the backflip and fall flat;
        // falling from a ledge uses the crouch/dive sequence directly.
        player.reset(); step(player, ground(20), .3f);
        air = ground(20); air.grounded = false; air.mode = LocomotionMode::Airborne;
        air.jumpSequence = 2; air.takeoffSpeed = 20; air.velocity.y = 7.5f;
        sawFlip = false; bool sawFlat = false;
        const int hipsIndex = skeleton.nameToID.at("J_Bip_C_Hips");
        for (int i = 0; i < 300; ++i)
        {
            air.airborneSeconds = float(i) / 120;
            air.velocity.y = 7.5f - 18 * air.airborneSeconds;
            player.update(air, 1.0f / 120);
            sawFlip |= player.diagnostics().mode == CharacterAnimationMode::Flip;
            sawFlat |= player.diagnostics().mode == CharacterAnimationMode::Fall;
            if (i > 30)
                require(glm::distance(glm::vec3(player.pose()[hipsIndex][3]),
                    glm::vec3(skeleton.bones[hipsIndex].bindPose[3])) < .01f,
                    "Authored aerial root travel was added to physical flight");
            validate(player, skeleton);
        }
        require(sawFlip && sawFlat, "Open running leap did not use its acrobatic/flat fall segments");

        player.reset(); step(player, ground(), .2f);
        air = ground(); air.grounded = false; air.mode = LocomotionMode::Airborne;
        bool sawDiveTransition = false, sawDive = false, crossedDiveSeam = false;
        float previousDiveFrame = 0;
        previousPose = player.pose();
        for (int i = 0; i < 600; ++i)
        {
            air.airborneSeconds = float(i) / 120;
            air.velocity.y = -18 * air.airborneSeconds;
            air.fallDistance = 9 * air.airborneSeconds * air.airborneSeconds;
            player.update(air, 1.0f / 120);
            const auto& d = player.diagnostics();
            sawDiveTransition |= d.mode == CharacterAnimationMode::DiveTransition;
            sawDive |= d.mode == CharacterAnimationMode::Dive;
            if (d.mode == CharacterAnimationMode::DiveTransition)
                require(d.authoringFrame <= 96.001f, "Dive transition sampled beyond the exported endpoint");
            if (d.mode == CharacterAnimationMode::Dive && previousDiveFrame > 20 && d.authoringFrame < 1)
            {
                crossedDiveSeam = true;
                for (int foot : {leftFoot, rightFoot})
                    require(glm::distance(glm::vec3(player.pose()[foot][3]), glm::vec3(previousPose[foot][3])) < 3.0f,
                        "Short dive loop jumps at its seam");
            }
            previousDiveFrame = d.authoringFrame;
            previousPose = player.pose();
            validate(player, skeleton);
        }
        require(sawDiveTransition && sawDive && crossedDiveSeam, "Long drop did not enter and smoothly loop the dive");
        air.landingPredicted = true; air.predictedLandingSeconds = .55f; air.groundDistance = 15;
        step(player, air, .25f);
        require(player.diagnostics().mode == CharacterAnimationMode::LandingPrepare &&
            player.diagnostics().authoringFrame <= 32.001f,
            "Approaching ground did not interrupt the head-first dive with an upright crouch");
        const int headIndex = skeleton.nameToID.at("J_Bip_C_Head");
        require(player.pose()[headIndex][3].y > player.pose()[hipsIndex][3].y,
            "Landing preparation is still head-first");
        air.landingPredicted = false; air.predictedLandingSeconds = -1;
        step(player, air, .5f);
        require(player.diagnostics().mode != CharacterAnimationMode::LandingPrepare,
            "A vanished landing surface left the fall permanently in preparation");
        landed = ground(); landed.landingSequence = 1;
        step(player, landed, .12f);
        require(player.diagnostics().mode == CharacterAnimationMode::Landing &&
            player.pose()[headIndex][3].y > player.pose()[hipsIndex][3].y,
            "An unexpected physical impact remained head-first");
        step(player, landed, .6f);
        require(player.diagnostics().mode == CharacterAnimationMode::Idle, "Landing recovery never ended");

        // The fallback is retained for characters which have no aerial clips.
        auto groundOnly = clips;
        groundOnly.erase(std::remove_if(groundOnly.begin(), groundOnly.end(), [](const Animation& clip) {
            return clip.name.find("Leap_of_Faith") != std::string::npos || clip.name.find("Dive_Down_and_Land") != std::string::npos;
        }), groundOnly.end());
        CharacterAnimation fallback;
        require(fallback.bind(skeleton, groundOnly), "Ground-only fixture failed");
        step(fallback, ground(12), .5f); const auto takeoff = fallback.pose();
        air = ground(12); air.grounded = false; air.mode = LocomotionMode::Airborne;
        step(fallback, air, 1);
        require(fallback.diagnostics().mode == CharacterAnimationMode::Airborne && difference(takeoff, fallback.pose()) < .0001f,
            "Missing airborne actions fabricated an unsupported pose");

        // Root movement can be nonlinear; remove it without deleting the
        // vertical Hips motion or changing the child limb's length.
        Skeleton travelSkeleton;
        travelSkeleton.bones.resize(3);
        travelSkeleton.bones[0].name = "Root";
        travelSkeleton.bones[1].name = "J_Bip_C_Hips";
        travelSkeleton.bones[1].parent = 0;
        travelSkeleton.bones[1].bindPose = glm::translate(glm::mat4(1), {0, 1, 0});
        travelSkeleton.bones[2].name = "Child"; travelSkeleton.bones[2].parent = 1;
        travelSkeleton.bones[2].bindPose = glm::translate(glm::mat4(1), {0, 2, 0});
        Animation travel;
        travel.name = "Idle_6"; travel.sampleRate = 2; travel.sampleCount = 3; travel.max_duration = 1;
        travel.samples.resize(9);
        for (unsigned frame = 0; frame < 3; ++frame)
        {
            travel.samples[frame * 3].translation = {float(frame * frame) * 5, 0, 0};
            travel.samples[frame * 3 + 1].translation = {float(frame) * 5, frame == 1 ? 1.2f : 1.0f, 0};
            travel.samples[frame * 3 + 2].translation = {0, 1, 0};
        }
        const std::vector<Animation> travelClips{travel}; CharacterAnimation travelPlayer;
        require(travelPlayer.bind(travelSkeleton, travelClips), "Travel normalization fixture bind failed");
        step(travelPlayer, ground(), .5f, 4);
        const glm::vec3 hips(travelPlayer.pose()[1][3]), child(travelPlayer.pose()[2][3]);
        require(std::abs(hips.x) < .0001f && std::abs(hips.y - 1.2f) < .0001f &&
            std::abs(glm::length(child - hips) - 1) < .0001f,
            "In-place conversion removed vertical bounce or altered limb lengths");
        std::puts("Authored animation: real FBX, per-foot contacts and 40m/s audio eligibility at15/30/60/120Hz without idle/air/replay events, longer idle blends, sprint contact/flight timing, live ground-loss fades, brief recontact, slide, short/long jumps, external-launch interruption/recovery, dive loop, anticipated landing, root-motion isolation and missing-clip fallback passed.");
        return 0;
    }
    catch (const std::exception& error)
    { std::fprintf(stderr, "Authored animation FAILED: %s\n", error.what()); return 1; }
}
