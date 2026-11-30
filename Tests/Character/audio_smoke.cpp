// Production engine/FBX/animation/physics/audio integration, with an OpenAL
// null device suitable for CI. This checks playback, not subjective mixing.
#include "engine_fixture.hpp"
#include "PhysicsWraper.hpp"
#include "StaticMeshCollider.hpp"
#include "Camera.hpp"
#include "AL/al.h"

namespace {
using namespace EnduranceCharacter;
struct AudioGround
{
    btTriangleMesh mesh;
    btBvhTriangleMeshShape shape;
    AudioGround() : shape(makeMesh(), true) {}
    btTriangleMesh* makeMesh()
    {
        mesh.addTriangle({-100,0,-100},{100,0,100},{100,0,-100});
        mesh.addTriangle({-100,0,-100},{-100,0,100},{100,0,100});
        return &mesh;
    }
};
struct AudioScene final : SmokeScene
{
    enum class Phase { Ready, Sand, Snow, Jump, Disabled, Done };
    Phase phase = Phase::Ready;
    std::shared_ptr<AudioGround> ground;
    Ge::StaticMeshCollider* collider = nullptr;
    std::shared_ptr<std::atomic<bool>> barrier;
    double previousSeconds = 0, seconds = 0;
    unsigned maximumResident = 0, maximumPlaying = 0, listenerChecks = 0;
    std::uint64_t maximumBytes = 0, initialImpacts = 0, initialVoices = 0;
    bool entered = true, leftGround = false, landed = false;
    std::ofstream trace;
    explicit AudioScene(fs::path path) : SmokeScene(std::move(path)) {}
    bool controlsBeforeCharacter() const override { return true; }
    void enter(Phase next) { phase = next; seconds = 0; entered = true; }
    void load() override
    {
        const auto& pc = Ge::Engine::getPtrClass();
        character.movementEnabled = true;
        character.characterAudio = true;
        character.footstepParticles = false; // Audio must not depend on dust.
        character.speedTrail = false;
        character.maximumRunSpeed = 6;
        character.accelerationSeconds = 1;
        character.footstepBiomeOverride = 21;
        SmokeScene::load();
        for (auto* light : lights) light->setshadow(false);
        ground = std::make_shared<AudioGround>();
        collider = pc.physicsEngine->AllocateStaticMeshCollider(&ground->shape, glm::vec3(0),
            glm::quat(1,0,0,0), glm::vec3(1), ground, Ge::SurfaceKind::ProceduralTerrain);
        require(collider != nullptr, "Audio fixture ground failed");
        barrier = pc.physicsEngine->enqueueBarrier();
        trace.open(output / "audio.jsonl");
        report["scope"] = "production character animation, Bullet contacts, WAV decoder and OpenAL null device";
        while (alGetError() != AL_NO_ERROR) {}
    }
    void unload() override
    {
        const auto& pc = Ge::Engine::getPtrClass();
        character.stop();
        if (collider) pc.physicsEngine->ReleaseStaticMeshCollider(collider);
        collider = nullptr; ground.reset();
        SmokeScene::unload();
    }
    void update() override
    {
        const auto& pc = Ge::Engine::getPtrClass();
        require(character.ready() && character.error().empty(), "Audio fixture character failed");
        ++frame;
        const auto state = character.locomotionState();
        const auto audio = character.audioDiagnostics();
        const auto animation = character.animationDiagnostics();
        seconds += std::clamp(state.seconds >= previousSeconds ? state.seconds - previousSeconds : 0., 0., .5);
        previousSeconds = state.seconds;
        maximumResident = std::max(maximumResident, audio.residentClips);
        maximumBytes = std::max(maximumBytes, audio.residentBytes);
        require(audio.residentClips <= EnduranceCharacterAudio::Player::MaxResidentClips &&
            audio.residentBytes <= EnduranceCharacterAudio::Player::MaxResidentBytes, "Audio cache exceeded budget");
        const unsigned playing = audio.activeSounds;
        maximumPlaying = std::max(maximumPlaying, playing);
        require(playing <= EnduranceCharacterAudio::Player::MaxActiveImpacts + 1, "Unbounded active character audio");
        if (frame > 2)
        {
            float listener[3]{}; alGetListenerfv(AL_POSITION, listener);
            const auto camera = pc.cameraManager->getCurrentCamera();
            require(camera != nullptr, "No camera for spatial audio");
            require(glm::length(glm::vec3(listener[0], listener[1], listener[2]) - camera->getPosition()) < .02f,
                "Audio listener does not follow the displayed camera");
            float orientation[6]{}; alGetListenerfv(AL_ORIENTATION, orientation);
            require(glm::length(glm::vec3(orientation[0], orientation[1], orientation[2]) - camera->getDirection()) < .001f,
                "Audio listener orientation does not follow the displayed camera");
            ++listenerChecks;
        }
        require(alGetError() == AL_NO_ERROR, "OpenAL error in production character playback");
        trace << Json{{"phase", unsigned(phase)}, {"seconds", seconds}, {"grounded", state.grounded},
            {"speed", glm::length(state.relativeVelocity)}, {"mode", unsigned(animation.mode)},
            {"jump_sequence", state.jumpSequence}, {"land_sequence", state.landingSequence},
            {"last_landing_impact", state.lastLandingImpact},
            {"events", animation.footstepCount}, {"impacts", audio.impacts}, {"voices", audio.voices},
            {"ready", audio.readyClips}, {"resident", audio.residentClips}, {"bytes", audio.residentBytes},
            {"playing", playing}}.dump() << '\n';
        LocomotionInput input;
        input.collisionReady = barrier->load(std::memory_order_acquire);
        switch (phase)
        {
        case Phase::Ready:
            require(seconds < 12, "Character sounds did not preload");
            if (state.grounded && seconds > .8 && audio.readyClips >= 12)
            {
                require(audio.impacts == 0 && audio.voices == 0, "Idle played movement sounds");
                report["idle_silent"] = true; enter(Phase::Sand);
            }
            break;
        case Phase::Sand:
            input.wishMove = {.4f, 0, 0}; input.movePressed = entered; entered = false;
            require(seconds < 8, "No footsteps on sand");
            if (seconds > 2.5 && audio.impacts >= 3)
            {
                require(audio.surface == EnduranceCharacterAudio::Surface::Sand, "Wrong sand bank");
                report["sand_impacts"] = audio.impacts; initialImpacts = audio.impacts;
                character.footstepBiomeOverride = 0; enter(Phase::Snow);
            }
            break;
        case Phase::Snow:
            input.wishMove = {.4f, 0, 0};
            require(seconds < 8, "No footsteps after a ground-bank transition");
            if (seconds > 2.5 && audio.impacts >= initialImpacts + 3)
            {
                require(audio.surface == EnduranceCharacterAudio::Surface::HardSnow, "Wrong snow bank");
                report["snow_impacts"] = audio.impacts - initialImpacts;
                initialVoices = audio.voices; enter(Phase::Jump);
            }
            break;
        case Phase::Jump:
            if (entered) { input.jumpPressed = true; entered = false; }
            leftGround |= !state.grounded;
            landed |= leftGround && state.grounded;
            require(seconds < 10, "Jump/landing voice integration did not complete");
            if (landed && seconds > 3.8 && audio.voices >= initialVoices + 2)
            {
                report["jump_landing_voices"] = audio.voices - initialVoices;
                report["total_impacts"] = audio.impacts;
                character.characterAudio = false; enter(Phase::Disabled);
            }
            break;
        case Phase::Disabled:
            if (seconds > .5)
            {
                require(audio.residentClips == 0 && playing == 0, "Disabling audio retained its sources");
                report.update({{"completed", true}, {"dust_disabled", true},
                    {"maximum_resident_clips", maximumResident}, {"maximum_pcm_bytes", maximumBytes},
                    {"maximum_playing_sources", maximumPlaying}, {"listener_checks", listenerChecks},
                    {"audio_disable_releases", true}, {"frames", frame}});
                std::ofstream file(output / "report.json"); file << report.dump(2) << '\n';
                trace.flush(); finished = true; phase = Phase::Done;
                glfwSetWindowShouldClose(pc.gdm->str_window, GLFW_TRUE);
            }
            break;
        case Phase::Done: break;
        }
        character.setMovementInputOverride(input);
    }
};
}
int main(int argc, char** argv) { return runEngineSmoke<AudioScene>(argc, argv); }
