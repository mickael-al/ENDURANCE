#pragma once

#include <array>
#include <cstddef>
#include <glm/glm.hpp>

namespace EnduranceCharacter
{
struct SpeedTrailInput
{
    glm::dvec3 position{};
    glm::vec3 right{1, 0, 0}, up{0, 1, 0};
    float speed = 0.0f, maximumSpeed = 40.0f;
    bool emit = true;
};

// Smooth only the animated offset in character-facing local metres. The caller
// reapplies the current facing and world root so sprint travel never adds lag.
class SpeedTrailEmitter
{
public:
    // At most 2 cm from the current head sample. A pause preserves the filter
    // but still enforces that bound. Invalid time/hitches snap to the sample;
    // invalid positions reset the filter and return a finite zero offset.
    glm::vec3 update(const glm::vec3& localHeadMetres, float deltaSeconds);
    void reset();

private:
    glm::vec3 m_offset{};
    bool m_initialized = false;
};

// CPU-only world-space history, owned by one character. update() allocates no
// memory and inserts at most MaxPoints samples, independent of speed/frame time.
// A renderer fades each point by its age and distance behind newestDistance().
class SpeedTrailHistory
{
public:
    static constexpr std::size_t MaxPoints = 128;
    struct Settings
    {
        float lifetime = .60f;
        float maxLength = 24.0f;
        float sampleSpacing = .30f;
    };
    struct Point
    {
        glm::dvec3 position{};
        glm::vec3 right{1, 0, 0}, up{0, 1, 0};
        double birthSeconds = 0.0, distance = 0.0;
        float strength = 0.0f;
        bool connectedToPrevious = false;
    };

    // Zero dt is a no-op. Invalid inputs, negative dt and hitches over .25s clear
    // the history. A detected teleport clears and seeds a disconnected new run.
    void update(const SpeedTrailInput& input, float deltaSeconds);
    void clear();
    std::size_t size() const { return m_count; }
    const Point& point(std::size_t index) const { return m_points[(m_first + index) % MaxPoints]; }
    double seconds() const { return m_seconds; }
    double newestDistance() const { return m_distance; }
    float currentStrength() const { return m_strength; }

    Settings settings;

private:
    bool append(Point point);
    void prune();
    void rebase();
    void startRun(const SpeedTrailInput& input, double spacing);

    std::array<Point, MaxPoints> m_points{};
    std::size_t m_first = 0, m_count = 0;
    SpeedTrailInput m_previous{};
    double m_seconds = 0.0, m_previousSeconds = 0.0;
    double m_distance = 0.0, m_nextSampleDistance = 0.0;
    float m_strength = 0.0f, m_previousStrength = 0.0f;
    bool m_active = false, m_liveHead = false;
};
}
