#include "EnduranceCharacterAnimation.hpp"
#include "ModelManager.hpp"
#include "ShapeBufferSkeleton.hpp"
#include "ShapeBufferBase.hpp"
#include "Debug.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

// This fixture deliberately loads the shipped FBX without creating GPU meshes.
namespace Ge
{
void Debug::Warn(const char* format, ...)
{
    va_list arguments; va_start(arguments, format);
    std::vfprintf(stderr, format, arguments); va_end(arguments); std::fputc('\n', stderr);
}
void Debug::Info(const char*, ...) {}
ShapeBufferBase::ShapeBufferBase(std::vector<Vertex>&, std::vector<std::uint32_t>&, GraphicsDataMisc*)
{ throw std::runtime_error("Animation benchmark must not allocate GPU meshes"); }
ShapeBufferBase::~ShapeBufferBase() = default;
void ShapeBufferBase::SetupVAO(unsigned int) {}
unsigned int ShapeBufferBase::getIndiceSize() const { return 0; }
}

using namespace EnduranceCharacter;
namespace
{
struct Frame
{
    LocomotionState state;
    float dt = 1.0f / 120.0f;
    bool reset = false;
};
enum class Scenario { Idle, Walk, Run, Sprint, WalkRunBlend, RunSprintBlend, Mixed, Airborne };
const char* names[] = {"idle", "walk", "run", "sprint_40", "walk_run_blend", "run_sprint_blend", "mixed", "airborne"};

LocomotionState ground(float speed)
{
    LocomotionState state;
    state.grounded = true; state.waitingForCollision = state.spawnPending = false;
    state.mode = LocomotionMode::Grounded;
    state.velocity = state.relativeVelocity = {0, 0, speed};
    state.inputAmount = speed > 0 ? 1 : 0;
    return state;
}

// Input generation is independent of the animation results and excluded from
// the timed region. Mixed covers slides, soft ground loss, leaps, predicted
// landing, hanging and collision waits, including low frame-rate crossings.
Frame input(Scenario scenario, unsigned frame)
{
    Frame result;
    const float speeds[] = {0, 2, 8, 40, 4.5f, 13};
    if (static_cast<unsigned>(scenario) < 6)
    {
        result.state = ground(speeds[static_cast<unsigned>(scenario)]);
        return result;
    }
    const unsigned cycle = frame / 1440, phase = frame % 1440;
    result.state = ground(22);
    result.state.jumpSequence = cycle * 2;
    result.state.landingSequence = cycle * 2;
    if (scenario == Scenario::Airborne)
    {
        result.state.grounded = false; result.state.mode = LocomotionMode::Airborne;
        result.state.jumpSequence = 1;
        result.state.velocity.y = -15;
        result.state.airborneSeconds = (frame + 1) / 120.0f;
        return result;
    }
    result.dt = frame % 19 == 0 ? 1.0f / 15 : 1.0f / 120;
    if (phase < 120) result.state = ground(phase / 3.0f);
    else if (phase < 300)
    {
        result.state = ground(std::max(0.0f, 40 - (phase - 120) / 4.0f));
        result.state.braking = phase < 240;
    }
    else if (phase < 420) result.state = ground(0);
    else if (phase < 480) result.state = ground(8);
    else if (phase < 510)
    {
        result.state = ground(8); result.state.grounded = false;
        result.state.mode = LocomotionMode::Airborne; result.state.velocity.y = -2;
        result.state.airborneSeconds = (phase - 479) / 120.0f;
    }
    else if (phase < 600) result.state = ground(8);
    else if (phase < 1080)
    {
        result.state.grounded = false; result.state.mode = LocomotionMode::Airborne;
        result.state.velocity.y = 16 - (phase - 600) / 12.0f;
        result.state.takeoffSpeed = 22;
        result.state.airborneSeconds = (phase - 599) / 120.0f;
        result.state.landingPredicted = phase >= 1020;
        result.state.predictedLandingSeconds = (1080 - phase) / 120.0f;
    }
    else if (phase < 1200) result.state = ground(0);
    else if (phase < 1320)
    {
        result.state.grounded = false; result.state.mode = LocomotionMode::Hanging;
    }
    else if (phase < 1380) result.state.waitingForCollision = true;
    else result.state = ground(13 + 6 * std::sin(phase * .1f));
    result.state.jumpSequence = cycle * 2 + (phase >= 600 ? 1 : 0);
    result.state.landingSequence = cycle * 2 + (phase >= 510 ? 1 : 0) + (phase >= 1080 ? 1 : 0);
    result.reset = phase == 0;
    return result;
}

void update(CharacterAnimation& player, const Frame& frame)
{
    if (!player.update(frame.state, frame.dt, frame.reset))
        throw std::runtime_error("Animation benchmark update failed");
}

template<class T> void write(std::ostream& stream, const T& value)
{ stream.write(reinterpret_cast<const char*>(&value), sizeof value); }
void write(std::ostream& stream, const std::string& value)
{
    write(stream, static_cast<std::uint32_t>(value.size()));
    stream.write(value.data(), value.size());
}
void writeBool(std::ostream& stream, bool value) { write(stream, std::uint8_t(value)); }

// Explicit fields avoid padding, vector addresses and compiler-specific object
// layouts. The trace is intended for same-host baseline/current comparisons.
void trace(std::ostream& stream, const CharacterAnimation& player)
{
    for (const auto& matrix : player.pose())
        for (unsigned col = 0; col < 4; ++col)
            for (unsigned row = 0; row < 4; ++row) write(stream, matrix[col][row]);
    const auto& d = player.diagnostics();
    write(stream, static_cast<std::uint32_t>(d.mode)); write(stream, d.activeClip);
    for (float value : {d.frame, d.normalizedPhase, d.playbackRate, d.sprintReferenceFrame,
        d.authoringFrame, d.blendWeight, d.speed, d.locomotionPhase, d.offGroundBlendWeight,
        d.contactWeights[0], d.contactWeights[1]}) write(stream, value);
    for (const auto& interval : d.sprintContactFrames) { write(stream, interval.x); write(stream, interval.y); }
    for (bool value : {d.hasContactWeights, d.measuredSprintContacts, d.sprintContactRangeMismatch,
        d.missingClip, d.offGroundTransition}) writeBool(stream, value);
    write(stream, d.footfallSequence); write(stream, static_cast<std::uint32_t>(d.footstepCount));
    for (const auto& event : d.footsteps)
    {
        write(stream, event.sequence); write(stream, static_cast<std::uint32_t>(event.foot));
        write(stream, event.ageSeconds);
    }
}

unsigned number(const char* value)
{
    const auto result = std::stoul(value);
    if (!result || result > 1000000) throw std::runtime_error("Count must be between 1 and 1000000");
    return static_cast<unsigned>(result);
}
}

int main(int argc, char** argv)
{
    try
    {
        unsigned frames = 10000, repeats = 5, warmup = 240, traceFrames = 2400;
        bool traceOnly = false;
        std::string tracePath;
        for (int arg = 1; arg < argc; ++arg)
        {
            const std::string option = argv[arg];
            if (option == "--trace-only") { traceOnly = true; continue; }
            if (arg + 1 == argc) throw std::runtime_error("Missing option value");
            if (option == "--frames") frames = number(argv[++arg]);
            else if (option == "--repeats") repeats = number(argv[++arg]);
            else if (option == "--warmup") warmup = number(argv[++arg]);
            else if (option == "--trace-frames") traceFrames = number(argv[++arg]);
            else if (option == "--trace") tracePath = argv[++arg];
            else throw std::runtime_error("Unknown benchmark option");
        }
        if (traceOnly && tracePath.empty()) throw std::runtime_error("--trace-only requires --trace PATH");
        const char* path = "ENDURANCE/Ressources/Model/Character/Endurance.fbx";
        Skeleton skeleton;
        const auto asset = Ge::ModelManager::loadFBXSkinnedData(skeleton, path, false);
        if (asset.meshVertexList.empty()) throw std::runtime_error("Character FBX missing");
        std::vector<std::vector<Vertex>> vertices;
        std::vector<std::vector<std::uint32_t>> indices;
        Ge::ShapeBufferSkeleton buffer(vertices, indices, skeleton, nullptr);
        if (!buffer.loadAnimation(path)) throw std::runtime_error("FBX clips missing");
        CharacterAnimation bound;
        if (!bound.bind(skeleton, buffer.getAnimations()) || !bound.missingClips().empty())
            throw std::runtime_error("Unable to bind all shipped authored clips");

        std::ofstream output;
        if (!tracePath.empty())
        {
            output.open(tracePath, std::ios::binary);
            if (!output) throw std::runtime_error("Cannot open trace file");
            output.write("ENDURANCE-ANIMATION-TRACE-1", 27);
            write(output, static_cast<std::uint32_t>(skeleton.bones.size()));
            write(output, static_cast<std::uint32_t>(traceFrames));
        }
        std::printf("# bones=%zu clips=%zu frames=%u repeats=%u warmup=%u\n",
            skeleton.bones.size(), buffer.getAnimations().size(), frames, repeats, warmup);
        if (!traceOnly)
        {
            std::puts("scenario,median_us_per_operation,min_us_per_operation,max_us_per_operation");
            std::vector<double> times;
            for (unsigned repeat = 0; repeat < repeats; ++repeat)
            {
                CharacterAnimation player;
                const auto start = std::chrono::steady_clock::now();
                if (!player.bind(skeleton, buffer.getAnimations()))
                    throw std::runtime_error("Timed animation bind failed");
                const auto end = std::chrono::steady_clock::now();
                times.push_back(std::chrono::duration<double, std::micro>(end - start).count());
            }
            std::sort(times.begin(), times.end());
            std::printf("bind,%.6f,%.6f,%.6f\n", times[times.size() / 2], times.front(), times.back());
        }
        double checksum = 0;
        for (unsigned scenario = 0; scenario < 8; ++scenario)
        {
            const auto kind = static_cast<Scenario>(scenario);
            std::vector<Frame> inputs(std::max(frames, traceFrames) + warmup);
            for (unsigned frame = 0; frame < inputs.size(); ++frame) inputs[frame] = input(kind, frame);
            if (!traceOnly)
            {
                std::vector<double> times;
                for (unsigned repeat = 0; repeat < repeats; ++repeat)
                {
                    // Copying the initial player also restores its RNG, unlike
                    // reset(), which intentionally preserves the random stream.
                    auto player = bound;
                    for (unsigned frame = 0; frame < warmup; ++frame) update(player, inputs[frame]);
                    const auto start = std::chrono::steady_clock::now();
                    for (unsigned frame = warmup; frame < warmup + frames; ++frame) update(player, inputs[frame]);
                    const auto end = std::chrono::steady_clock::now();
                    times.push_back(std::chrono::duration<double, std::micro>(end - start).count() / frames);
                    checksum += player.pose().front()[3].y + player.diagnostics().frame;
                }
                std::sort(times.begin(), times.end());
                std::printf("%s,%.6f,%.6f,%.6f\n", names[scenario], times[times.size() / 2], times.front(), times.back());
            }
            if (output.is_open())
            {
                auto player = bound;
                write(output, std::string(names[scenario]));
                for (unsigned frame = 0; frame < traceFrames; ++frame)
                {
                    update(player, inputs[frame]); trace(output, player);
                }
            }
        }
        if (output.is_open()) { output.flush(); if (!output) throw std::runtime_error("Trace write failed"); }
        std::printf("# checksum=%.17g\n", checksum);
        return 0;
    }
    catch (const std::exception& error)
    {
        std::fprintf(stderr, "CharacterAnimation benchmark: %s\n", error.what());
        return 1;
    }
}
