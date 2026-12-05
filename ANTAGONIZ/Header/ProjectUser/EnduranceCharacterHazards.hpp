#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <glm/glm.hpp>

namespace Endurance
{
enum class CharacterHazardKind : std::uint8_t { Meteor, Colossus };

// Published only on an authoritative contact, independently of audio, dust,
// camera shake or LOD. All distances are world metres and positions stay double.
struct CharacterHazard
{
    CharacterHazardKind kind = CharacterHazardKind::Meteor;
    std::uint64_t id = 0;
    glm::dvec3 position{0};
    glm::vec3 normal{0, 1, 0};
    glm::vec3 direction{0, 0, 1};
    float fatalRadius = 0;
    float fatalHeight = 0;
    float shockRadius = 0;
    float launchSpeed = 0;
    float liftSpeed = 0;
};

enum class CharacterHazardResponseKind : std::uint8_t { None, Launch, Fatal };
struct CharacterHazardResponse
{
    CharacterHazardResponseKind response = CharacterHazardResponseKind::None;
    CharacterHazardKind hazard = CharacterHazardKind::Meteor;
    glm::vec3 velocity{0};
    float strength = 0;
};

CharacterHazard meteorHazard(const glm::dvec3& position, const glm::vec3& normal,
    const glm::vec3& incomingVelocity, float diameter, std::uint64_t id);
CharacterHazard colossusHazard(const glm::dvec3& position, const glm::vec3& normal,
    float footRadius, std::uint64_t id);
CharacterHazardResponse evaluateHazard(const CharacterHazard& hazard,
    const glm::dvec3& feetPosition, float capsuleRadius = .34f, float capsuleHeight = 1.7f);

// Render/update-thread mailbox. No allocation, physics query or ticking.
// 128 entries cover every live meteor (96) and all six feet in one long frame.
// A scene without an active character does not retain historical impacts.
class CharacterHazards
{
public:
    static constexpr std::size_t MaxPending = 128;
    void setEnabled(bool enabled);
    bool enabled() const { return m_enabled; }
    bool emit(const CharacterHazard& hazard);
    bool take(CharacterHazard& hazard);
    // Keep a checkpoint out of a recently crushed/struck footprint. This is
    // numeric geometry only; neither call queries terrain or ticks an event.
    void advance(float seconds);
    bool isUnsafe(const glm::dvec3& feetPosition, float capsuleRadius = .34f,
        float capsuleHeight = 1.7f) const;
    void clearPending(); // Respawn discards queued hits but keeps unsafe regions.
    void clear();        // Scene retirement removes both hits and regions.
    std::size_t pending() const { return m_count; }
    std::size_t unsafeRegions() const { return m_unsafeCount; }

private:
    std::array<CharacterHazard, MaxPending> m_pending{};
    struct UnsafeRegion { CharacterHazard hazard; float remaining = 0; };
    std::array<UnsafeRegion, MaxPending> m_unsafe{};
    std::size_t m_begin = 0, m_count = 0;
    std::size_t m_unsafeCount = 0;
    bool m_enabled = false;
};

CharacterHazards& sceneCharacterHazards();
}
