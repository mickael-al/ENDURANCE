#include "EnduranceCharacterAudio.hpp"
#include "AudioFixture.hpp"

#include <filesystem>
#include <fstream>
#include <iostream>

namespace fs = std::filesystem;
using namespace EnduranceCharacter;
using namespace EnduranceCharacterAudio;

namespace
{
struct Recordings
{
    fs::path root = fs::temp_directory_path() / ("endurance-character-audio-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    explicit Recordings(bool large = false)
    {
        constexpr const char* surfaces[] = {"DirtyGround", "Grass", "Gravel", "Leaves", "Metal",
            "Mud", "Rock", "Sand", "Snow", "Tile", "Water", "Wood"};
        constexpr const char* cues[] = {"Walk", "Run", "Jump_Start", "Jump_Land", "Tall_Movement"};
        for (const char* surface : surfaces)
            for (const char* cue : cues)
                for (unsigned take = 1; take <= 8; ++take)
                {
                    const std::string prefix = std::string("Footsteps_") + surface;
                    write(root / "Footsteps_Essentials_NOX_SOUND" / prefix /
                        (prefix + "_" + cue + "_0" + std::to_string(take) + ".wav"), large);
                    if (std::string(surface) == "Snow")
                        write(root / "Footsteps_Essentials_NOX_SOUND" / prefix /
                            (prefix + "_Hard_" + cue + "_0" + std::to_string(take) + ".wav"), large);
                }
        const auto voices = root / "Voices_Essentials_NOX_SOUND" / "Voice_Female_Jump_Land";
        for (const char* file : {"Voice_Female_V2_Jump_Mono_02.wav", "Voice_Female_V2_Jump_Mono_04.wav",
            "Voice_Female_V2_Jump_Mono_08.wav", "Voice_Female_V2_Land_Mono_03.wav",
            "Voice_Female_V2_Land_Mono_04.wav", "Voice_Female_V2_Land_Mono_05.wav"})
            write(voices / file, large);
        write(root / "Voices_Essentials_NOX_SOUND" / "Voice_Female_Attack" / "Attack.wav", false);
        write(root / "Sample_A_Sound_Effect" / "Campfire.wav", false);
    }
    ~Recordings() { std::error_code ec; fs::remove_all(root, ec); }
    static void write(const fs::path& path, bool large)
    {
        fs::create_directories(path.parent_path());
        std::ofstream out(path, std::ios::binary);
        const auto u16 = [&](unsigned v) { out.put(char(v)); out.put(char(v >> 8)); };
        const auto u32 = [&](unsigned v) { u16(v); u16(v >> 16); };
        // Sparse WAVs exercise metadata residency without allocating their PCM
        // in this fake-device test. Production decoding has separate tests.
        const unsigned rate = large ? 192000 : 48000;
        const unsigned bytes = large ? rate * 9 : 9600; // 4.5 s / .1 s, mono PCM16.
        out.write("RIFF", 4); u32(36 + bytes); out.write("WAVEfmt ", 8);
        u32(16); u16(1); u16(1); u32(rate); u32(rate * 2); u16(2); u16(16);
        out.write("data", 4); u32(bytes);
        out.seekp(44 + bytes - 1); out.put(0);
        assert(out.good());
    }
};

struct Harness
{
    Ge::SoundManager sounds;
    FixtureTime time;
    std::unique_ptr<Player> player;
    LocomotionState state;
    CharacterAnimationDiagnostics animation;
    LocomotionPoseDiagnostics pose;
    glm::vec3 head{0, 1.6f, 0};
    int biome = 2; // Tundra -> dirt.
    bool valid = true;
    explicit Harness(const fs::path& root)
    {
        Engine::services = {&sounds, &time};
        player = std::make_unique<Player>(root.generic_string());
        state.spawnPending = state.waitingForCollision = false;
        state.grounded = true;
        state.mode = LocomotionMode::Grounded;
        state.relativeVelocity = {0, 0, 8};
        for (unsigned side = 0; side < 2; ++side)
        {
            auto& probe = state.footProbes[side];
            probe.valid = true; probe.surface.anchor.id = 1;
            probe.surface.kind = Ge::SurfaceKind::ProceduralTerrain;
            probe.surface.point = {side ? .15f : -.15f, 0, 0};
            probe.surface.normal = {0, 1, 0};
            pose.footClearance[side] = .10f;
            pose.feetWorld[side] = probe.surface.point + glm::vec3(0, .10f, 0);
        }
    }
    ~Harness()
    {
        player.reset();
        assert(sounds.bufferCount() == 0 && sounds.sourceCount() == 0);
        Engine::services = {};
    }
    void tick(float dt = .1f, double simulationAdvance = -1)
    {
        if (simulationAdvance >= 0) state.seconds += simulationAdvance;
        else if (!sounds.paused) state.seconds += dt;
        player->update(dt, state, animation, pose, biome, head, valid);
        assert(player->diagnostics().residentClips <= Player::MaxResidentClips);
        assert(player->diagnostics().residentBytes <= Player::MaxResidentBytes);
    }
    template<class Predicate> void until(Predicate predicate)
    {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        do { tick(); std::this_thread::yield(); assert(std::chrono::steady_clock::now() < deadline); }
        while (!predicate());
    }
    void warm()
    {
        until([&] { const auto& d = player->diagnostics();
            return d.catalogReady && d.residentClips >= 24 && d.readyClips == d.residentClips; });
    }
    void foot(std::uint64_t sequence, unsigned side = 0)
    { animation.footstepCount = 1; animation.footsteps[0] = {sequence, side, 0}; }
    void clearEvents() { animation.footstepCount = 0; }
};

bool has(const std::string& path, const char* text) { return path.find(text) != std::string::npos; }
}

int main()
{
    std::cout << std::unitbuf;
    Recordings recordings;
    {
        Harness h(recordings.root);
        h.warm();
        for (const auto& path : h.sounds.loadedPaths())
            assert(has(path, "DirtyGround") || has(path, "Voice_Female_V2_"));
        assert(h.sounds.loadedPaths().size() < 30); // Hundreds of takes are not decoded.
        for (int biome : {11, 0}) // Grass, then hard snow: previous bank is retired.
        {
            h.biome = biome;
            h.until([&] { const auto& d = h.player->diagnostics();
                return d.surface == surfaceForBiome(biome) && d.readyClips == d.residentClips && d.residentClips >= 24; });
            for (int i = 0; i < 30; ++i) h.tick();
            for (const auto& s : h.sounds.snapshots())
                assert(has(s.path, "DirtyGround") || has(s.path, "Voice_Female_V2_") ||
                    has(s.path, biome == 11 ? "Footsteps_Grass" : "Footsteps_Snow_Hard"));
        }
        assert(h.sounds.loadedPaths().size() < 75);
        std::cout << "  bounded bank loads only current ground, fallback and voices; old banks retired\n";
    }
    {
        Harness h(recordings.root); h.warm();
        h.foot(1); h.tick();
        assert(h.player->diagnostics().impacts == 1);
        for (const auto& source : h.sounds.snapshots()) if (source.state == AL_PLAYING)
        {
            assert(source.spatialized);
            assert(glm::length(source.position - glm::vec3(-.15f, .012f, 0)) < .001f);
        }
        for (int i = 0; i < 10; ++i) h.tick();
        assert(h.player->diagnostics().impacts == 1); // Same event snapshot only once.
        h.state.grounded = false; h.state.mode = LocomotionMode::Airborne;
        h.foot(2); h.tick();
        h.state.grounded = true; h.state.mode = LocomotionMode::Grounded; h.tick();
        assert(h.player->diagnostics().impacts == 1); // Air contact never replayed on return.
        h.state.footProbes[0].valid = false; h.foot(3); h.tick();
        h.state.footProbes[0].valid = true; h.tick();
        assert(h.player->diagnostics().impacts == 1);
        h.state.waitingForCollision = true; h.foot(4); h.tick();
        h.state.waitingForCollision = false; h.tick(); h.tick();
        assert(h.player->diagnostics().impacts == 1);
        h.foot(5); h.tick(); assert(h.player->diagnostics().impacts == 2);
        h.foot(6); h.animation.footsteps[0].ageSeconds = .2f; h.tick();
        assert(h.player->diagnostics().impacts == 2);
        for (unsigned i = 7; i < 20; ++i) { h.foot(i, i % 2); h.tick(); }
        assert(h.player->diagnostics().impacts == Player::MaxActiveImpacts);
        assert(h.player->diagnostics().skipped > 0);
        for (const auto& source : h.sounds.snapshots())
            assert(source.plays <= 1 && source.interruptions == 0);
        h.sounds.finishAll(); h.tick();
        assert(h.player->diagnostics().impacts == Player::MaxActiveImpacts);
        h.foot(20); h.tick();
        assert(h.player->diagnostics().impacts == Player::MaxActiveImpacts + 1);
        std::cout << "  contacts require ground + terrain probe; deduplication and overlap cap passed\n";
    }
    {
        Harness h(recordings.root); h.warm();
        h.state.relativeVelocity = {0, 0, 40};
        // Physics queried under the preceding pose and advanced one tick.
        // The current displayed ankle is not the already-crossed footfall.
        h.state.footProbes[0].surface.point.z = .65f;
        h.pose.feetWorld[0].z = -.65f;
        h.pose.feetWorld[0].y = .3f;
        h.foot(1); h.animation.footsteps[0].ageSeconds = .02f;
        h.tick(1.0f / 30);
        assert(h.player->diagnostics().impacts == 1);
        for (const auto& source : h.sounds.snapshots()) if (source.state == AL_PLAYING)
            assert(glm::length(source.position - glm::vec3(-.15f, .012f, .65f)) < .001f);
        h.tick(1.0f / 30);
        assert(h.player->diagnostics().impacts == 1);
        // When the corresponding foot really has no terrain, never substitute
        // the other foot, a distant old probe or a delayed replay.
        h.state.footProbes[1].valid = false;
        h.foot(2, 1); h.tick();
        h.state.footProbes[1].valid = true; h.tick();
        assert(h.player->diagnostics().impacts == 1);
        std::cout << "  sprint footfall uses its physical contact despite later rendered ankle; no replay on missing ground\n";
    }
    {
        Harness h(recordings.root); h.warm();
        h.state.relativeVelocity = {0, 0, 40};
        // Model long audible tails with an explicit audio-device clock. Six
        // sources must be reused after natural completion during a sustained
        // sprint, rather than only testing six frozen starts + finishAll().
        h.sounds.setPlaybackDuration(.65f);
        constexpr float dt = 1.0f / 120.0f;
        constexpr unsigned contacts = 160, framesPerContact = 15; // 8 Hz for 20 s.
        unsigned maximumActive = 0;
        std::uint64_t sequence = 0;
        for (unsigned frame = 0; frame < contacts * framesPerContact; ++frame)
        {
            h.sounds.advance(dt);
            h.state.position.z += 40.0f * dt;
            h.head.z = h.state.position.z;
            for (unsigned side = 0; side < 2; ++side)
            {
                h.state.footProbes[side].surface.point.z = h.state.position.z;
                h.pose.feetWorld[side].z = h.state.position.z;
            }
            if (frame % framesPerContact == 0) { ++sequence; h.foot(sequence, sequence % 2); }
            else h.clearEvents();
            h.tick(dt);
            assert(h.player->diagnostics().impacts == sequence);
            unsigned active = 0;
            for (const auto& source : h.sounds.snapshots())
            {
                assert(source.interruptions == 0);
                if (source.state == AL_PLAYING) ++active;
            }
            maximumActive = (std::max)(maximumActive, active);
            assert(active <= Player::MaxActiveImpacts);
        }
        assert(sequence == contacts && h.player->diagnostics().skipped == 0);
        assert(maximumActive == Player::MaxActiveImpacts);
        unsigned reused = 0, totalPlays = 0;
        for (const auto& source : h.sounds.snapshots())
        {
            reused += source.plays > 1;
            totalPlays += source.plays;
        }
        assert(reused == Player::MaxActiveImpacts && totalPlays == contacts);
        h.clearEvents();
        for (unsigned frame = 0; frame < 120; ++frame)
        { h.sounds.advance(dt); h.tick(dt); }
        assert(h.player->diagnostics().activeSounds == 0);
        for (const auto& source : h.sounds.snapshots()) assert(source.interruptions == 0);
        std::cout << "  20-second 40 m/s sprint: every 8 Hz contact plays, six voices overlap/recycle without cutting tails\n";
    }
    {
        Harness h(recordings.root); h.warm();
        h.state.braking = true;
        h.animation.mode = CharacterAnimationMode::SlideHold;
        h.tick();
        assert(h.player->diagnostics().impacts == 1);
        for (int i = 0; i < 10; ++i) h.tick(.01f);
        assert(h.player->diagnostics().impacts == 1);
        for (int i = 0; i < 25; ++i) h.tick(.01f);
        assert(h.player->diagnostics().impacts == 2);
        h.state.grounded = false;
        for (int i = 0; i < 30; ++i) h.tick();
        assert(h.player->diagnostics().impacts == 2);
        h.state.grounded = true; h.animation.mode = CharacterAnimationMode::Idle;
        for (int i = 0; i < 30; ++i) h.tick();
        assert(h.player->diagnostics().impacts == 2);
        std::cout << "  braking scrape is paced and requires a grounded slide/slowdown\n";
    }
    {
        Harness h(recordings.root); h.warm();
        ++h.state.jumpSequence; h.tick();
        assert(h.player->diagnostics().voices == 1 && h.player->diagnostics().impacts == 1);
        h.head = {3, 5, 7}; h.tick();
        for (const auto& source : h.sounds.snapshots()) if (has(source.path, "Voice_") && source.state == AL_PLAYING)
        {
            assert(source.spatialized && glm::length(source.position - h.head) < .001f);
            assert(std::abs(h.sounds.resonance(source.path) - .12f) < .001f);
            assert(source.gain > .45f && source.gain <= .701f); // Audible effort accent, bounded by character master gain.
        }
        h.sounds.finishAll();
        for (int i = 0; i < 30; ++i) h.tick();
        ++h.state.landingSequence; h.state.lastLandingImpact = 1; h.tick();
        assert(h.player->diagnostics().voices == 1 && h.player->diagnostics().impacts == 1);
        ++h.state.landingSequence; h.state.lastLandingImpact = 18; h.tick();
        assert(h.player->diagnostics().voices == 2 && h.player->diagnostics().impacts == 2);
        for (int i = 0; i < 20; ++i) h.tick();
        assert(h.player->diagnostics().voices == 2 && h.player->diagnostics().impacts == 2);
        h.sounds.finishAll(); h.player->reset(); h.clearEvents(); h.tick();
        ++h.state.jumpSequence; h.tick();
        assert(h.player->diagnostics().voices == 3);
        std::cout << "  jump/landing accents deduplicate, small support flickers stay silent, voice follows head in 3D\n";
    }
    {
        Harness h(recordings.root); h.warm();
        ++h.state.jumpSequence; h.tick(.1f, .3);
        assert(h.player->diagnostics().voices == 1);
        h.sounds.finishAll();
        h.state.grounded = false; h.state.mode = LocomotionMode::Airborne;
        // A slow renderer may receive a clamped .1 s animation delta while
        // physics advances .3 s. A three-second flight must expire cooldowns.
        for (int i = 0; i < 9; ++i) h.tick(.1f, .3);
        h.state.grounded = true; h.state.mode = LocomotionMode::Grounded;
        ++h.state.landingSequence; h.state.lastLandingImpact = 18;
        h.tick(.1f, .3);
        assert(h.player->diagnostics().voices == 2 && h.player->diagnostics().impacts == 2);
        h.sounds.finishAll();
        // Conversely, editor/render updates of a frozen physics snapshot do
        // not burn through the voice cooldown or manufacture another accent.
        for (int i = 0; i < 30; ++i) h.tick(.1f, 0);
        ++h.state.jumpSequence; h.tick(.1f, .1);
        assert(h.player->diagnostics().voices == 2);
        std::cout << "  low-FPS landing uses physics time; frozen snapshots do not advance voice cooldowns\n";
    }
    {
        Harness h(recordings.root); h.warm();
        h.foot(100); h.tick();
        h.player->reset(); h.clearEvents(); h.tick();
        h.foot(1); h.tick();
        assert(h.player->diagnostics().impacts == 2); // Animation sequence restarted after teleport.
        h.sounds.finishAll(); h.player->reset(); h.clearEvents(); h.tick();
        h.sounds.paused = true;
        h.foot(2); ++h.state.jumpSequence; h.tick();
        assert(h.player->diagnostics().impacts == 2 && h.player->diagnostics().voices == 0);
        h.sounds.paused = false; h.clearEvents(); h.tick();
        assert(h.player->diagnostics().impacts == 2 && h.player->diagnostics().voices == 0);
        std::cout << "  reset/teleport permits fresh sequences; paused events are not emitted later\n";
    }
    {
        Harness h(recordings.root);
        const auto first = (recordings.root / "Footsteps_Essentials_NOX_SOUND" /
            "Footsteps_DirtyGround" / "Footsteps_DirtyGround_Walk_01.wav").generic_string();
        h.sounds.block(first);
        h.until([&] { return h.player->diagnostics().catalogReady && h.player->diagnostics().residentClips >= 2; });
        h.sounds.waitForLoad(first);
        h.player->reset(); h.clearEvents(); h.tick();
        h.foot(1); ++h.state.jumpSequence; h.tick();
        assert(h.player->diagnostics().impacts == 0 && h.player->diagnostics().voices == 0);
        h.sounds.unblock(first);
        h.warm();
        assert(h.player->diagnostics().impacts == 0 && h.player->diagnostics().voices == 0);
        h.foot(2); h.tick(); assert(h.player->diagnostics().impacts == 1);
        std::cout << "  teleport while loading preserves bank; missed impacts/voices never play late\n";
    }
    {
        Recordings large(true); Harness h(large.root);
        h.until([&] { return h.player->diagnostics().catalogReady && h.player->diagnostics().readyClips >= 4; });
        for (int i = 0; i < 100; ++i) h.tick();
        assert(h.player->diagnostics().residentClips < 8);
        assert(h.player->diagnostics().residentBytes <= Player::MaxResidentBytes);
        assert(h.sounds.loadedPaths().size() < 8);
        std::cout << "  PCM byte budget enforced before scheduling large recordings\n";
    }
    std::cout << "Character audio playback: all regressions passed\n";
}
