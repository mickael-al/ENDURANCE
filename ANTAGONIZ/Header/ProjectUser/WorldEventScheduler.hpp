#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace EnduranceEvents
{
enum class Kind : std::uint8_t { None, StoneColossus, LunarMeteorShower, Count };
using Weights = std::array<float, static_cast<std::size_t>(Kind::Count)>;

struct Settings
{
    float minimumInterval = 240.0f;
    float maximumInterval = 360.0f;
    std::uint32_t seed = 0x4556454eu;
};

// One reserved/active event and one deadline. Callers provide only actually
// implemented, enabled event weights; adding an enum does not enable it.
// A busy actor defers the deadline without accumulating a catch-up queue.
class Scheduler
{
public:
    Scheduler() { reset({}); }
    void reset(Settings settings);
    void update(float seconds);
    Kind takeDue(const Weights& eligible);
    // Debug replacement can bypass the timer, but cannot enable an event.
    bool force(Kind kind, const Weights& eligible);
    // Normal completion preserves a due deadline. Failed/cancelled events
    // request cooldown=true to avoid repeatedly retrying every frame.
    void finish(bool cooldown = false);
    double remaining() const;
    Kind active() const { return m_active; }
private:
    double randomUnit();
    void scheduleNext();
    Settings m_settings;
    std::uint32_t m_random = 1;
    double m_clock = 0, m_deadline = 0;
    Kind m_active = Kind::None;
};
}
