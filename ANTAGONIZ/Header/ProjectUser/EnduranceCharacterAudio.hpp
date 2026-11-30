#pragma once

#include "EnduranceCharacterAudioCatalog.hpp"
#include "EnduranceCharacterAnimation.hpp"
#include "EnduranceLocomotionPose.hpp"
#include <memory>
#include <string>

namespace EnduranceCharacterAudio
{
struct Settings
{
    float volume = .70f;
    float footsteps = .45f;
    float voice = .35f;
};

struct Diagnostics
{
    unsigned residentClips = 0, readyClips = 0, activeSounds = 0;
    std::uint64_t residentBytes = 0, impacts = 0, voices = 0, skipped = 0;
    bool catalogReady = false;
    Surface surface = Surface::Dirt;
    std::string warning;
};

// Small, bounded bank over AudioManager. Only metadata is scanned at startup;
// PCM for the current ground and a small fallback/voice set loads on its worker.
class Player
{
public:
    static constexpr unsigned MaxResidentClips = 40, MaxActiveImpacts = FootstepVariantLimit;
    static constexpr std::uint64_t MaxResidentBytes = 8 * 1024 * 1024;
    explicit Player(const std::string& effectRoot);
    ~Player();
    Settings settings;
    void update(float dt, const EnduranceCharacter::LocomotionState& state,
        const EnduranceCharacter::CharacterAnimationDiagnostics& animation,
        const EnduranceCharacter::LocomotionPoseDiagnostics& pose,
        int biome, const glm::vec3& head, bool validPose);
    void reset();
    const Diagnostics& diagnostics() const;
private:
    struct Impl;
    std::unique_ptr<Impl> m;
};
}
