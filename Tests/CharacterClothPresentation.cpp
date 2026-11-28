// Actual FBX, procedural idle pose, production cloth solver and trouser
// exclusion capsules. No GL context or asynchronous timing is needed.
#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <deque>
#include <iostream>
#include <map>
#include <queue>
#include <stdexcept>
#include "ModelManager.hpp"
#include "ShapeBufferSkeleton.hpp"
#include "Debug.hpp"
#include "ProjectUser/EnduranceCharacterAsset.hpp"
#include "ProjectUser/EnduranceCharacterPose.hpp"
#include "ProjectUser/EnduranceLocomotionPose.hpp"
#include "Physics/ClothSimulation.hpp"
#include "Rendering/Shape/ClothPresentation.hpp"

namespace Ge {
void Debug::Warn(const char* text, ...) {
    va_list args; va_start(args, text); std::vfprintf(stderr, text, args); va_end(args);
}
}
namespace {
void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}
struct Constraints {
    std::vector<Ge::ClothPresentationEdge> edges, tethers;
    explicit Constraints(const ClothTopology& topology) {
        const auto& rest = topology.restPositions();
        const auto& triangles = topology.triangles();
        std::vector<std::vector<std::pair<unsigned, float>>> neighbours(rest.size());
        std::map<std::pair<unsigned, unsigned>, bool> visited;
        for (std::size_t i = 0; i < triangles.size(); i += 3) for (unsigned j = 0; j < 3; ++j) {
            auto a = triangles[i + j], b = triangles[i + (j + 1) % 3];
            if (a > b) std::swap(a, b);
            if (a == b || !visited.emplace(std::make_pair(a, b), true).second) continue;
            const float length = glm::length(rest[a] - rest[b]);
            if (length * length <= 1e-12f) continue;
            edges.push_back({a, b, length});
            neighbours[a].push_back({b, length}); neighbours[b].push_back({a, length});
        }
        std::vector<float> distance(rest.size(), INFINITY);
        std::vector<unsigned> anchor(rest.size(), UINT32_MAX);
        using Candidate = std::pair<float, unsigned>;
        std::priority_queue<Candidate, std::vector<Candidate>, std::greater<Candidate>> queue;
        for (unsigned i = 0; i < rest.size(); ++i) if (topology.pinWeights()[i] >= ClothHardPinWeight) {
            distance[i] = 0; anchor[i] = i; queue.push({0, i});
        }
        while (!queue.empty()) {
            const auto [d, a] = queue.top(); queue.pop();
            if (d > distance[a]) continue;
            for (const auto& [b, length] : neighbours[a]) if (d + length < distance[b]) {
                distance[b] = d + length; anchor[b] = anchor[a]; queue.push({distance[b], b});
            }
        }
        for (unsigned i = 0; i < rest.size(); ++i)
            if (anchor[i] != UINT32_MAX && anchor[i] != i) tethers.push_back({i, anchor[i], distance[i]});
    }
};

std::vector<ClothCapsule> bodyCapsules(const Skeleton& skeleton,
    const std::vector<glm::mat4>& pose, const glm::mat4& model) {
    std::vector<ClothCapsule> result;
    const glm::mat4 world = model * skeleton.inverseBindTransform;
    const auto add = [&](const std::string& a, const std::string& b, float radius) {
        ClothCapsule capsule;
        capsule.a = glm::vec3(world * pose[skeleton.nameToID.at(a)][3]);
        capsule.b = glm::vec3(world * pose[skeleton.nameToID.at(b)][3]);
        capsule.radius = radius; capsule.response = ClothContactResponse::SeparationOnly;
        result.push_back(capsule);
    };
    add("J_Bip_C_Hips", "J_Bip_C_UpperChest", .105f);
    add("J_Bip_L_UpperLeg", "J_Bip_R_UpperLeg", .135f);
    for (const char* side : {"L", "R"}) {
        const std::string p = std::string("J_Bip_") + side + "_";
        add(p + "UpperLeg", p + "LowerLeg", .130f); add(p + "LowerLeg", p + "Foot", .043f);
        add(p + "UpperArm", p + "LowerArm", .040f); add(p + "LowerArm", p + "Hand", .032f);
    }
    return result;
}

// Linear skinning can be summed by proxy node and bone once. The dynamic test
// then evaluates the complete actual pose without repeatedly skinning UV seams.
struct ProxySkin {
    struct Term { unsigned particle, bone; glm::vec4 rest; };
    std::vector<Term> terms;
    explicit ProxySkin(const std::vector<Vertex>& vertices, const ClothTopology& topology) {
        std::vector<unsigned> counts(topology.particleCount(), 0);
        for (const auto node : topology.renderToParticle()) ++counts[node];
        std::map<std::pair<unsigned, unsigned>, glm::dvec4> sums;
        for (std::size_t i = 0; i < vertices.size(); ++i) {
            const auto node = topology.renderToParticle()[i];
            std::uint32_t packed[3]; std::memcpy(packed, &vertices[i].color, sizeof(packed));
            unsigned total = 0;
            for (unsigned j = 0; j < 4; ++j) total += (packed[1 + j / 2] >> (16 * (j % 2))) & 65535;
            for (unsigned j = 0; j < 4; ++j) {
                const auto bone = (packed[0] >> (8 * j)) & 255;
                const auto weight = (packed[1 + j / 2] >> (16 * (j % 2))) & 65535;
                if (weight == 0) continue;
                const auto term = sums.emplace(std::make_pair(node, bone), glm::dvec4(0)).first;
                term->second += glm::dvec4(vertices[i].pos, 1) * (double(weight) / double(total) / double(counts[node]));
            }
        }
        for (const auto& item : sums) terms.push_back({item.first.first, item.first.second, glm::vec4(item.second)});
    }
    std::vector<glm::vec3> targets(const Skeleton& skeleton, const std::vector<glm::mat4>& pose,
        const glm::mat4& model, std::size_t count) const {
        std::vector<glm::mat4> palette(pose.size());
        for (std::size_t i = 0; i < pose.size(); ++i)
            palette[i] = skeleton.inverseBindTransform * pose[i] * skeleton.bones[i].inverseBindPose * skeleton.bindTransform;
        std::vector<glm::vec3> result(count, glm::vec3(0));
        for (const auto& term : terms) result[term.particle] += glm::vec3(model * palette[term.bone] * term.rest);
        return result;
    }
};

void runningPresentation(const Skeleton& skeleton, const std::vector<glm::mat4>& relaxed,
    const glm::mat4& normalizedModel, const std::vector<Vertex>& vertices,
    const std::shared_ptr<const ClothTopology>& topology, const Constraints& constraints,
    const ClothSettings& settings, const ClothWind& wind, float scale, float margin,
    EnduranceCharacter::Part part, unsigned hz) {
    using namespace EnduranceCharacter;
    LocomotionPose gait; require(gait.bind(skeleton), "Running rig binding failed");
    LocomotionState state;
    state.grounded = true; state.waitingForCollision = false; state.mode = LocomotionMode::Grounded;
    state.support.anchor.id = 1;
    for (auto& foot : state.footProbes) { foot.valid = true; foot.surface = state.support; }
    require(gait.update(relaxed, state, normalizedModel, 0), "Running pose initialization failed");
    const ProxySkin skin(vertices, *topology);
    auto targets = skin.targets(skeleton, gait.pose(), normalizedModel, topology->particleCount());
    ClothSimulation simulation(topology, settings); simulation.reset(targets, scale);
    struct Sample { std::vector<glm::vec3> positions, velocities; };
    std::deque<Sample> history;
    history.push_back({simulation.renderPositions(targets), std::vector<glm::vec3>(targets.size(), glm::vec3(0))});
    struct Stats { unsigned frames = 0, accepted[3]{}; } stats[5];
    const char* phases[] = {"idle", "accelerate0to40", "cruise40", "boost40to110", "cruise110"};
    const float dt = 1.0f / float(hz);
    const unsigned delayedFrames = hz / 60;
    float previousSpeed = 0;
    std::vector<glm::vec3> scratch;
    for (unsigned frame = 1; frame <= unsigned(22.5f * hz); ++frame) {
        const double seconds = double(frame) / hz;
        const unsigned phase = seconds <= 1 ? 0 : seconds <= 16 ? 1 : seconds <= 19 ? 2 : seconds <= 19.5 ? 3 : 4;
        const float speed = phase == 0 ? 0 : phase == 1 ? float((seconds - 1) * (40.0 / 15)) :
            phase == 2 ? 40 : phase == 3 ? float(40 + (seconds - 19) * 140) : 110;
        state.position.z += (speed + previousSpeed) * .5f * dt;
        state.velocity = state.relativeVelocity = glm::vec3(0, 0, speed);
        state.acceleration = glm::vec3(0, 0, (speed - previousSpeed) / dt);
        previousSpeed = speed; state.seconds = seconds; ++state.sequence;
        for (unsigned foot = 0; foot < 2; ++foot) {
            state.footProbes[foot].surface.point = gait.footProbePositions()[foot];
            state.footProbes[foot].surface.point.y = 0;
        }
        const auto model = glm::translate(glm::mat4(1), state.position) * normalizedModel;
        require(gait.update(relaxed, state, model, dt), "Running pose evaluation failed");
        targets = skin.targets(skeleton, gait.pose(), model, topology->particleCount());
        const auto capsules = bodyCapsules(skeleton, gait.pose(), model);
        simulation.advance(dt, targets, capsules, {}, wind);
        Sample sample; sample.positions = simulation.renderPositions(targets);
        Ge::clothPresentationVelocities(sample.positions, history.back().positions, dt, sample.velocities);
        history.push_back(std::move(sample));
        if (history.size() > delayedFrames) {
            ++stats[phase].frames;
            const unsigned delays[] = {0, 1, delayedFrames};
            for (unsigned timing = 0; timing < 3; ++timing) {
                const auto& sample = history[history.size() - 1 - delays[timing]];
                stats[phase].accepted[timing] += Ge::coherentClothPresentation(sample.positions, sample.velocities,
                    targets, topology->pinWeights(), constraints.edges, float(delays[timing]) * dt,
                    scale, margin, scratch, constraints.tethers);
            }
        }
        while (history.size() > delayedFrames + 1) history.pop_front();
    }
    for (unsigned phase = 0; phase < 5; ++phase) {
        const auto& s = stats[phase];
        std::cout << "RUN " << partName(part) << " " << hz << "Hz " << phases[phase] << " frames=" << s.frames
            << " fresh=" << s.accepted[0] << " one-frame=" << s.accepted[1]
            << " 16.7ms=" << s.accepted[2] << '\n';
        // Single-frame presentation should remain physical almost throughout
        // ordinary travel. A rapid boost and two-frame-old120Hz samples may
        // reject short contact transients, but must never disable the garment.
        require(s.accepted[0] * 100 >= s.frames * (phase == 3 ? 90u : 95u),
            "Fresh running garment repeatedly failed presentation coherence");
        require(s.accepted[1] * 100 >= s.frames * (phase == 3 ? 85u : 95u),
            "One-frame-delayed running garment lost physical presentation");
        require(s.accepted[2] * 100 >= s.frames * (phase == 3 ? 85u : 90u),
            "16.7ms-delayed running garment lost physical presentation");
    }
}
}

int main() {
    std::cout << std::unitbuf;
    try {
        using namespace EnduranceCharacter;
        Skeleton skeleton;
        const auto data = Ge::ModelManager::loadFBXSkinnedData(skeleton,
            "ENDURANCE/Ressources/Model/Character/Endurance.fbx", false);
        require(skeleton.bones.size() == 128 && data.meshMetadata.size() == 15, "Actual protagonist FBX did not load");
        std::vector<AssetMeshView> views;
        for (std::size_t i = 0; i < data.meshVertexList.size(); ++i)
            views.push_back({classify(data.meshMetadata[i].meshName, data.meshMetadata[i].materialName), &data.meshVertexList[i]});
        const auto normalization = normalizeCharacter(views, skeleton.bindTransform, 1.7f);
        require(normalization.valid, "Character normalization failed");
        const auto& model = normalization.meshToCharacter;
        const float scale = glm::length(glm::vec3(model[0]));
        AttachmentSettings attachments; attachments.dressFreeBelowWaist = .20f / 1.7f;
        const auto layout = attachmentLayout(views, normalization, attachments);
        Pose relaxed; require(relaxed.bind(skeleton), "Relaxed pose failed");
        LocomotionPose idle; require(idle.bind(skeleton), "Procedural idle binding failed");
        LocomotionState state;
        state.grounded = true; state.waitingForCollision = false; state.mode = LocomotionMode::Grounded;
        state.support.anchor.id = 1;
        for (auto& foot : state.footProbes) { foot.valid = true; foot.surface = state.support; }
        require(idle.update(relaxed.relaxedPose(), state, model, 0), "Procedural idle evaluation failed");
        const auto& pose = idle.pose();
        const auto capsules = bodyCapsules(skeleton, pose, model);
        unsigned garments = 0;
        for (std::size_t mesh = 0; mesh < views.size(); ++mesh) {
            const auto part = views[mesh].part;
            if (part != Part::Dress && part != Part::Belt) continue;
            const auto pins = attachmentMask(part, *views[mesh].vertices, model, layout);
            std::vector<glm::vec3> rest, renderTargets;
            for (const auto& vertex : *views[mesh].vertices) {
                rest.push_back(vertex.pos);
                std::uint32_t packed[3]; std::memcpy(packed, &vertex.color, sizeof(packed));
                glm::vec4 target(0); float total = 0;
                for (unsigned j = 0; j < 4; ++j) {
                    const auto bone = (packed[0] >> (8 * j)) & 255;
                    const float weight = float((packed[1 + j / 2] >> (16 * (j % 2))) & 65535) / 65535.0f;
                    target += (skeleton.inverseBindTransform * pose[bone] *
                        skeleton.bones[bone].inverseBindPose * skeleton.bindTransform * glm::vec4(vertex.pos, 1)) * weight;
                    total += weight;
                }
                renderTargets.emplace_back(model * (target / total));
            }
            ClothBuildSettings build; build.maxParticles = part == Part::Dress ? 720 : 240;
            const auto topology = ClothTopology::build(rest, data.meshIndicesList[mesh], pins, build);
            require(topology && topology->valid(), "Actual garment proxy failed");
            std::vector<glm::vec3> targets(topology->particleCount(), glm::vec3(0));
            std::vector<unsigned> counts(targets.size(), 0);
            for (std::size_t i = 0; i < rest.size(); ++i) {
                const auto node = topology->renderToParticle()[i]; targets[node] += renderTargets[i]; ++counts[node];
            }
            for (std::size_t i = 0; i < targets.size(); ++i) targets[i] /= float(counts[i]);
            glm::vec3 lo = rest.front(), hi = lo;
            for (const auto& point : rest) { lo = glm::min(lo, point); hi = glm::max(hi, point); }
            const float diagonal = glm::length(hi - lo) * scale;
            const float margin = Ge::clothPresentationMargin(diagonal, .135f);
            const Constraints constraints(*topology);
            ClothSettings settings;
            settings.density = part == Part::Dress ? .22f : .65f;
            settings.bendCompliance = part == Part::Dress ? .00002f : .0005f;
            settings.collisionThickness = .008f / scale; settings.maxSpeed = 1000.0f / scale;
            settings.selfCollision = part == Part::Dress;
            ClothSimulation simulation(topology, settings); simulation.reset(targets, scale);
            ClothWind wind; wind.velocity = {3, 0, 1}; wind.drag = part == Part::Dress ? .65f : .30f;
            std::vector<glm::vec3> scratch;
            for (unsigned frame = 0; frame < 300; ++frame) {
                simulation.advance(1.0f / 60, targets, capsules, {}, wind);
                if (frame >= 60) for (const float age : {0.0f, 1.0f / 30, .099f})
                    require(Ge::coherentClothPresentation(simulation.positions(), simulation.velocities(), targets,
                        topology->pinWeights(), constraints.edges, age, scale, margin, scratch, constraints.tethers),
                        "Stabilized actual garment lost simulation at rest");
            }
            if (part == Part::Dress)
                require(!Ge::coherentClothPresentation(simulation.positions(), simulation.velocities(), targets,
                    topology->pinWeights(), constraints.edges, 1.0f / 30, scale, Ge::clothPresentationMargin(diagonal, 0),
                    scratch, constraints.tethers), "Regression no longer exercises body-contact clearance");
            auto translated = targets;
            for (auto& target : translated) target.x += 3.0f;
            require(!Ge::coherentClothPresentation(simulation.positions(), simulation.velocities(), translated,
                topology->pinWeights(), constraints.edges, .075f, scale, margin, scratch, constraints.tethers),
                "Old actual garment stretched three metres behind its attachments");
            auto velocities = simulation.velocities();
            for (std::size_t i = 0; i < velocities.size(); ++i) if (topology->pinWeights()[i] == 0) {
                velocities[i].x = 10000.0f; break;
            }
            require(!Ge::coherentClothPresentation(simulation.positions(), velocities, targets,
                topology->pinWeights(), constraints.edges, 1.0f / 30, scale, margin, scratch, constraints.tethers),
                "Actual garment presentation admitted a finite contact impulse");
            std::cout << "PASS " << partName(part) << " proxy=" << topology->particleCount()
                << " contact allowance=" << margin << "m, stabilized at rest, stale/impulsive output rejected\n";
            for (const unsigned hz : {60, 120}) runningPresentation(skeleton, relaxed.relaxedPose(), model,
                *views[mesh].vertices, topology, constraints, settings, wind, scale, margin, part, hz);
            ++garments;
        }
        require(garments == 2, "Both actual simulated garments must be covered");
        return 0;
    } catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
