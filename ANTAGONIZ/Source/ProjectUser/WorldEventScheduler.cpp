#include "WorldEventScheduler.hpp"
#include <algorithm>
#include <cstring>

namespace EnduranceEvents
{
namespace
{
bool finite(float value)
{
    std::uint32_t bits;
    std::memcpy(&bits, &value, sizeof bits);
    return (bits & 0x7f800000u) != 0x7f800000u;
}
float interval(float value, float fallback)
{ return finite(value) ? std::clamp(value, 1.0f, 3600.0f) : fallback; }
double weight(float value)
{ return finite(value) && value > 0 ? (std::min)(double(value), 1.e6) : 0.0; }
bool valid(Kind kind)
{ return kind > Kind::None && kind < Kind::Count; }
}

void Scheduler::reset(Settings settings)
{
    const Settings defaults;
    settings.minimumInterval = interval(settings.minimumInterval, defaults.minimumInterval);
    settings.maximumInterval = interval(settings.maximumInterval, defaults.maximumInterval);
    if (settings.minimumInterval > settings.maximumInterval)
        std::swap(settings.minimumInterval, settings.maximumInterval);
    m_settings = settings;
    m_random = settings.seed ? settings.seed : defaults.seed;
    m_clock = 0;
    m_active = Kind::None;
    scheduleNext();
}

double Scheduler::randomUnit()
{
    // xorshift32: a local, reproducible stream independent of frame cadence
    // and standard-library distribution implementations. Zero is excluded.
    m_random ^= m_random << 13;
    m_random ^= m_random >> 17;
    m_random ^= m_random << 5;
    return double(m_random) * (1.0 / 4294967296.0);
}

void Scheduler::scheduleNext()
{
    const double interval = double(m_settings.minimumInterval) + randomUnit() *
        double(m_settings.maximumInterval - m_settings.minimumInterval);
    m_deadline = m_clock + interval;
}

void Scheduler::update(float seconds)
{
    if (!finite(seconds) || seconds <= 0.0f) return;
    // Large valid steps advance real scheduling time, but never spawn a
    // burst of missed events. The owner separately bounds simulation dt.
    m_clock += double((std::min)(seconds, 3600.0f));
}

Kind Scheduler::takeDue(const Weights& eligible)
{
    if (m_active != Kind::None || m_clock < m_deadline) return Kind::None;
    double total = 0;
    for (std::size_t i = 1; i < eligible.size(); ++i) total += weight(eligible[i]);
    if (total <= 0) return Kind::None;
    double choice = randomUnit() * total;
    Kind selected = Kind::None;
    for (std::size_t i = 1; i < eligible.size(); ++i)
    {
        const double current = weight(eligible[i]);
        if (current <= 0) continue;
        selected = static_cast<Kind>(i);
        if (choice < current) break;
        choice -= current;
    }
    m_active = selected;
    scheduleNext();
    return selected;
}

bool Scheduler::force(Kind kind, const Weights& eligible)
{
    if (!valid(kind) || weight(eligible[static_cast<std::size_t>(kind)]) <= 0) return false;
    m_active = kind;
    scheduleNext();
    return true;
}

void Scheduler::finish(bool cooldown)
{
    m_active = Kind::None;
    if (cooldown) scheduleNext();
}

double Scheduler::remaining() const
{ return (std::max)(0.0, m_deadline - m_clock); }
}
