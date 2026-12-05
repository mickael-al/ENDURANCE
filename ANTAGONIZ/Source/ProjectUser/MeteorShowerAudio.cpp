#include "MeteorShowerAudio.hpp"
#include "MeteorShowerMotion.hpp"
#include "SoundManager.hpp"
#include "SoundBuffer.hpp"
#include "AudioSource.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <future>

namespace EnduranceMeteor
{
namespace
{
bool finite(double value)
{
    std::uint64_t bits;
    std::memcpy(&bits, &value, sizeof bits);
    return (bits & 0x7ff0000000000000ull) != 0x7ff0000000000000ull;
}
bool finite(const glm::dvec3& value) { return finite(value.x) && finite(value.y) && finite(value.z); }
float bounded(float value, float fallback, float low, float high)
{ return finite(value) ? std::clamp(value, low, high) : fallback; }
float sizeFactor(float diameter)
{ return std::sqrt((bounded(diameter, 20, 20, 1000) - 20.0f) / 980.0f); }
float rangeFor(float maximum, float size, float minimumFraction = 1.0f / 3.0f)
{ return maximum * (minimumFraction + (1.0f - minimumFraction) * size); }
float attenuation(double distance, float range)
{
    if (!finite(distance) || distance >= range) return 0;
    const double reference = range * .125;
    const double inverse = reference / (std::max)(reference, distance);
    const double t = std::clamp((distance / range - .75) / .25, 0.0, 1.0);
    return float(inverse * (1.0 - t * t * (3.0 - 2.0 * t)));
}
std::uint32_t hash(std::uint64_t id)
{
    auto value = std::uint32_t(id) ^ std::uint32_t(id >> 32);
    value ^= value >> 16; value *= 0x7feb352du;
    value ^= value >> 15; value *= 0x846ca68bu;
    return value ^ (value >> 16);
}
constexpr std::array<const char*, 7> Filenames{{
    "flame_trow_asteroid_1.wav", "flame_trow_asteroid_2.wav",
    "explosion_debris_short_0.wav", "explosion_debris_short_1.wav", "explosion_debris_short_2.wav",
    "huge_explosion_asteroid.wav", "gravat_asteroid.wav"}};

struct BufferBank
{
    Ge::SoundManager* manager;
    std::array<Ge::SoundBuffer*, Filenames.size()> buffers{};
    std::string warning;
    explicit BufferBank(Ge::SoundManager* owner) : manager(owner) {}
    ~BufferBank()
    { for (auto* buffer : buffers) if (buffer) manager->releaseBuffer(buffer); }
};
}

struct MeteorShowerAudio::Impl
{
    struct FlightVoice
    {
        Ge::AudioSource* source = nullptr;
        std::uint64_t id = 0;
        float level = 0;
    };
    struct ImpactVoice
    {
        Ge::AudioSource* source = nullptr;
        glm::dvec3 position{0};
        float size = 0, strength = 0, gain = 0;
        bool active = false;
    };
    struct Candidate
    {
        const Instance* instance = nullptr;
        float gain = 0, score = 0;
    };
    Ge::SoundManager* manager;
    std::unique_ptr<BufferBank> bank;
    std::future<std::unique_ptr<BufferBank>> loading;
    std::shared_ptr<std::atomic_bool> cancelled = std::make_shared<std::atomic_bool>(false);
    std::array<FlightVoice, FlightVoices> flights{};
    std::array<ImpactVoice, BoomVoices> booms{};
    std::array<ImpactVoice, DebrisVoices> debris{};
    std::array<ImpactVoice, RubbleVoices> rubble{};
    std::array<std::uint64_t, MaxMeteors> contacts{};
    unsigned nextContact = 0;
    MeteorAudioSettings applied;
    MeteorAudioDiagnostics stats;
    glm::dvec3 listener{0}, listenerVelocity{0};
    glm::dvec3 right{1, 0, 0}, up{0, 1, 0}, forward{0, 0, -1};
    bool listenerValid = false, listenerMotionValid = false;

    explicit Impl(Ge::SoundManager* owner) : manager(owner) {}
    ~Impl()
    {
        cancelled->store(true);
        clear();
        // Every source goes first; shared buffers remain alive until afterwards.
        for (auto& voice : flights) if (voice.source) manager->releaseSource(voice.source);
        release(booms); release(debris); release(rubble);
        if (loading.valid())
        {
            // Cancel between files, then wait for at most the current decode.
            // Normal frames only poll this future; none wait for the worker.
            try { loading.get(); } catch (...) {}
        }
    }
    template<std::size_t N> void release(std::array<ImpactVoice, N>& voices)
    { for (auto& voice : voices) if (voice.source) manager->releaseSource(voice.source); }
    void configure(Ge::AudioSource* source, bool loop)
    {
        // This engine's false means AL_SOURCE_RELATIVE=true. Positions and
        // velocities below already live in listener space. Mono enables 3D.
        source->setRelative(false);
        source->setRolloffFactor(0); // Attenuation is local, regardless of AL_NONE.
        source->setVelocity(glm::vec3(0));
        source->setLoop(loop);
        source->setGain(0);
    }
    Ge::SoundBuffer* choose(unsigned begin, unsigned count, unsigned variant) const
    {
        if (!bank) return nullptr;
        for (unsigned i = 0; i < count; ++i)
            if (auto* buffer = bank->buffers[begin + (variant + i) % count]) return buffer;
        return nullptr;
    }
    template<std::size_t N> void makeVoices(std::array<ImpactVoice, N>& voices,
        Ge::SoundBuffer* buffer, const char* name)
    {
        if (!buffer) return;
        for (auto& voice : voices)
        {
            voice.source = manager->createSource(buffer, name, false, false);
            if (voice.source) configure(voice.source, false);
        }
    }
    void acceptBank()
    {
        if (!loading.valid() || loading.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
        stats.loading = false;
        try { bank = loading.get(); }
        catch (const std::exception& e) { stats.warning = e.what(); return; }
        if (!bank) return;
        stats.warning = bank->warning;
        for (auto* buffer : bank->buffers) stats.readyClips += buffer != nullptr;
        if (auto* buffer = choose(0, 2, 0))
            for (auto& voice : flights)
            {
                voice.source = manager->createSource(buffer, "Meteor flight", false, false);
                if (voice.source) configure(voice.source, true);
            }
        makeVoices(booms, choose(5, 1, 0), "Meteor impact");
        makeVoices(debris, choose(2, 3, 0), "Meteor debris");
        makeVoices(rubble, choose(6, 1, 0), "Meteor rubble");
    }
    glm::vec3 toListener(const glm::dvec3& vector) const
    { return glm::vec3(glm::dot(vector, right), glm::dot(vector, up), -glm::dot(vector, forward)); }
    glm::vec3 relativePosition(const glm::dvec3& world) const
    { return toListener(world - listener); }
    glm::vec3 relativeVelocity(const glm::vec3& worldVelocity) const
    {
        // OpenAL performs the pitch shift. Scaling prevents its subsonic
        // formula becoming singular at this game's deliberately huge speeds.
        glm::dvec3 velocity = (glm::dvec3(worldVelocity) - listenerVelocity) * double(applied.dopplerVelocityScale);
        const double speed = glm::length(velocity);
        if (!finite(speed)) return glm::vec3(0);
        if (speed > 100.0) velocity *= 100.0 / speed;
        return toListener(velocity);
    }
    void updateListener(float dt, const glm::dvec3& world, const glm::vec3& direction, bool paused)
    {
        listenerValid = finite(world) && finite(glm::dvec3(direction));
        if (!listenerValid) { listenerMotionValid = false; listenerVelocity = glm::dvec3(0); return; }
        const glm::dvec3 displacement = world - listener;
        listenerVelocity = glm::dvec3(0);
        const bool validDt = finite(dt) && dt > .00001f && dt <= .5f && !paused;
        if (listenerMotionValid && validDt)
        {
            const double distance = glm::length(displacement);
            // A teleport or a camera cut must not sound like a supersonic listener.
            if (finite(distance) && distance <= 200.0 * dt + 1.0)
                listenerVelocity = displacement / double(dt);
        }
        listener = world;
        listenerMotionValid = validDt;
        const double length = glm::length(glm::dvec3(direction));
        if (length > .00001) forward = glm::dvec3(direction) / length;
        right = glm::cross(forward, glm::dvec3(0, 1, 0));
        const double width = glm::length(right);
        right = width > .00001 ? right / width : glm::dvec3(1, 0, 0);
        up = glm::normalize(glm::cross(right, forward));
    }
    void stop(FlightVoice& voice)
    {
        if (voice.source && voice.id) voice.source->stop();
        voice.id = 0; voice.level = 0;
    }
    template<std::size_t N> void stop(std::array<ImpactVoice, N>& voices)
    {
        for (auto& voice : voices)
        {
            if (voice.source && voice.active) voice.source->stop();
            voice.active = false;
        }
    }
    void clear()
    {
        for (auto& voice : flights) stop(voice);
        stop(booms); stop(debris); stop(rubble);
        listenerValid = false; listenerMotionValid = false; listenerVelocity = glm::dvec3(0);
        stats.activeFlights = 0; stats.activeImpacts = 0;
    }
    template<std::size_t N> void updateImpacts(std::array<ImpactVoice, N>& voices,
        float layerGain, float maximumRange, float minimumFraction = 1.0f / 3.0f)
    {
        for (auto& voice : voices)
        {
            if (!voice.active) continue;
            voice.active = voice.source->isPlaying();
            if (!voice.active) continue;
            voice.gain = applied.volume * layerGain * voice.strength *
                attenuation(glm::length(voice.position - listener), rangeFor(maximumRange, voice.size, minimumFraction));
            if (voice.gain <= .0001f) { voice.source->stop(); voice.active = false; continue; }
            voice.source->setGain(voice.gain);
            voice.source->setPosition(relativePosition(voice.position));
            voice.source->setVelocity(relativeVelocity(glm::vec3(0)));
            ++stats.activeImpacts;
        }
    }
    template<std::size_t N> bool playImpact(std::array<ImpactVoice, N>& voices,
        Ge::SoundBuffer* buffer, const Impact& hit, float range, float layerGain, float pitch, float strength)
    {
        if (!buffer) return false;
        const float gain = applied.volume * layerGain * strength * attenuation(glm::length(hit.position - listener), range);
        if (gain <= .0001f) return false;
        ImpactVoice* chosen = nullptr;
        ImpactVoice* quietest = nullptr;
        for (auto& voice : voices)
        {
            if (!voice.source) continue;
            if (!voice.active || !voice.source->isPlaying()) { chosen = &voice; break; }
            if (!quietest || voice.gain < quietest->gain) quietest = &voice;
        }
        // Dense debug showers can exceed the fixed pool. Only replace a much
        // quieter tail; ordinary overlapping impacts finish independently.
        if (!chosen && quietest && gain > quietest->gain * 1.5f) chosen = quietest;
        if (!chosen) return false;
        if (chosen->active) chosen->source->stop();
        chosen->source->setSoundBuffer(buffer);
        chosen->source->setPosition(relativePosition(hit.position));
        chosen->source->setVelocity(relativeVelocity(glm::vec3(0)));
        chosen->source->setPitch(pitch);
        chosen->source->setGain(gain);
        chosen->source->play();
        if (!chosen->active) ++stats.activeImpacts;
        chosen->position = hit.position; chosen->size = sizeFactor(hit.diameter);
        chosen->strength = strength; chosen->gain = gain; chosen->active = true;
        return true;
    }
};

MeteorShowerAudio::MeteorShowerAudio(Ge::SoundManager* manager, const std::string& eventRoot)
    : m(std::make_unique<Impl>(manager))
{
    if (!manager) { m->stats.warning = "Meteor audio: sound manager unavailable"; return; }
    const auto cancelled = m->cancelled;
    m->stats.loading = true;
    try
    {
        m->loading = std::async(std::launch::async, [manager, eventRoot, cancelled]
        {
            auto bank = std::make_unique<BufferBank>(manager);
            const std::string root = eventRoot.empty() || eventRoot.back() == '/' || eventRoot.back() == '\\'
                ? eventRoot : eventRoot + '/';
            for (unsigned i = 0; i < Filenames.size() && !cancelled->load(); ++i)
            {
                // Mono is essential for OpenAL 3D. Both throw sounds are loops;
                // condition their seam once on this worker, never during play.
                bank->buffers[i] = manager->createBuffer((root + Filenames[i]).c_str(), true, false,
                    i < 2 ? .1f : 0.0f);
                if (!bank->buffers[i] && bank->warning.empty())
                    bank->warning = std::string("Meteor audio: unable to load ") + Filenames[i];
            }
            return bank;
        });
    }
    catch (const std::exception& e)
    {
        m->stats.loading = false;
        m->stats.warning = std::string("Meteor audio worker: ") + e.what();
    }
}
MeteorShowerAudio::~MeteorShowerAudio() = default;
const MeteorAudioDiagnostics& MeteorShowerAudio::diagnostics() const { return m->stats; }
bool MeteorShowerAudio::active() const { return m->stats.activeFlights || m->stats.activeImpacts; }
void MeteorShowerAudio::clear() { m->clear(); }

void MeteorShowerAudio::update(float dt, const Instance* instances, std::size_t count,
    const glm::dvec3& listenerWorld, const glm::vec3& listenerForward)
{
    m->applied.volume = bounded(settings.volume, .85f, 0, 1);
    m->applied.flightGain = bounded(settings.flightGain, .35f, 0, 2);
    m->applied.impactGain = bounded(settings.impactGain, 1.125f, 0, 2);
    m->applied.debrisGain = bounded(settings.debrisGain, .42f, 0, 2);
    m->applied.rubbleGain = bounded(settings.rubbleGain, .28f, 0, 2);
    m->applied.flightRange = bounded(settings.flightRange, 12000, 100, 100000);
    m->applied.impactRange = bounded(settings.impactRange, 24000, 100, 100000);
    m->applied.rubbleRange = bounded(settings.rubbleRange, 4000, 100, 100000);
    m->applied.dopplerVelocityScale = bounded(settings.dopplerVelocityScale, .15f, 0, 1);
    m->acceptBank();
    const bool paused = m->manager && m->manager->isPaused();
    m->updateListener(dt, listenerWorld, listenerForward, paused);
    if (!m->manager || paused) return;
    if (!m->listenerValid) { m->clear(); return; }
    m->stats.activeImpacts = 0;
    m->updateImpacts(m->booms, m->applied.impactGain, m->applied.impactRange);
    m->updateImpacts(m->debris, m->applied.debrisGain, m->applied.impactRange * .35f);
    m->updateImpacts(m->rubble, m->applied.rubbleGain, m->applied.rubbleRange, .25f);

    std::array<Impl::Candidate, MaxMeteors> candidates{};
    std::size_t candidateCount = 0;
    if (instances && m->bank)
        for (std::size_t i = 0; i < (std::min)(count, MaxMeteors); ++i)
        {
            const auto& instance = instances[i];
            if (!instance.id || !instance.airborne || !finite(instance.position) ||
                !finite(glm::dvec3(instance.velocity)) || !finite(instance.visibility) || instance.visibility <= 0) continue;
            const float size = sizeFactor(instance.diameter);
            const float gain = m->applied.volume * m->applied.flightGain * (.35f + .65f * size) *
                std::clamp(instance.visibility, 0.0f, 1.0f) *
                attenuation(glm::length(instance.position - m->listener), rangeFor(m->applied.flightRange, size));
            if (gain <= .0001f) continue;
            bool assigned = false;
            for (const auto& voice : m->flights) if (voice.id == instance.id) { assigned = true; break; }
            candidates[candidateCount++] = {&instance, gain, gain * (assigned ? 1.25f : 1.0f)};
        }
    const std::size_t selected = (std::min)(candidateCount, std::size_t(FlightVoices));
    std::partial_sort(candidates.begin(), candidates.begin() + selected, candidates.begin() + candidateCount,
        [](const Impl::Candidate& a, const Impl::Candidate& b)
        {
            if (a.score != b.score) return a.score > b.score;
            return a.instance->id < b.instance->id;
        });
    for (auto& voice : m->flights)
    {
        bool keep = false;
        for (std::size_t i = 0; i < selected; ++i)
            if (candidates[i].instance->id == voice.id) { keep = true; break; }
        // Contact turns airborne off. Stop the flight loop in that very frame,
        // even though the geometry is still travelling into its final anchor.
        if (!keep) m->stop(voice);
    }
    const float blend = 1.0f - std::exp(-bounded(dt, 0, 0, .25f) * 10.0f);
    m->stats.activeFlights = 0;
    for (std::size_t i = 0; i < selected; ++i)
    {
        const auto& candidate = candidates[i];
        const auto& instance = *candidate.instance;
        Impl::FlightVoice* chosen = nullptr;
        for (auto& voice : m->flights) if (voice.id == instance.id) { chosen = &voice; break; }
        if (!chosen)
            for (auto& voice : m->flights) if (voice.source && !voice.id) { chosen = &voice; break; }
        if (!chosen) continue;
        const bool start = !chosen->id;
        if (start)
        {
            const auto variation = hash(instance.id);
            auto* buffer = m->choose(0, 2, variation & 1u);
            if (!buffer) continue;
            chosen->source->setSoundBuffer(buffer);
            chosen->source->setPitch(1.02f - .25f * sizeFactor(instance.diameter) +
                .04f * float((variation >> 8) & 255u) / 255.0f);
            chosen->source->setTime((std::max)(0.0f, buffer->getTime() - .02f) *
                float((variation >> 16) & 65535u) / 65536.0f);
            chosen->id = instance.id; chosen->level = 0;
        }
        chosen->level += (candidate.gain - chosen->level) * blend;
        chosen->source->setPosition(m->relativePosition(instance.position));
        chosen->source->setVelocity(m->relativeVelocity(instance.velocity));
        chosen->source->setGain(chosen->level);
        // Updating the existing voice never rewinds the loop or its phase.
        if (start) chosen->source->play();
        ++m->stats.activeFlights;
    }
}

bool MeteorShowerAudio::impact(const Impact& hit)
{
    if (!hit.id || std::find(m->contacts.begin(), m->contacts.end(), hit.id) != m->contacts.end()) return false;
    m->contacts[m->nextContact++ % m->contacts.size()] = hit.id;
    if (!m->manager || m->manager->isPaused() || !m->listenerValid || !m->bank || !finite(hit.position))
    { ++m->stats.skipped; return false; }
    // Defensive for callers that report contact before the next instance update.
    for (auto& voice : m->flights)
        if (voice.id == hit.id) { m->stop(voice); if (m->stats.activeFlights) --m->stats.activeFlights; }
    const float size = sizeFactor(hit.diameter);
    const auto variation = hash(hit.id ^ hit.seed);
    const float pitch = 1.03f - .28f * size + .04f * float((variation >> 8) & 255u) / 255.0f;
    const float strength = .4f + .6f * size;
    const float range = rangeFor(m->applied.impactRange, size);
    bool played = m->playImpact(m->booms, m->choose(5, 1, 0), hit, range,
        m->applied.impactGain, pitch, strength);
    played = m->playImpact(m->debris, m->choose(2, 3, variation % 3), hit, range * .35f,
        m->applied.debrisGain, pitch, strength) || played;
    played = m->playImpact(m->rubble, m->choose(6, 1, 0), hit, rangeFor(m->applied.rubbleRange, size, .25f),
        m->applied.rubbleGain, pitch, strength) || played;
    if (played) ++m->stats.impacts;
    else ++m->stats.skipped;
    return played;
}
}
