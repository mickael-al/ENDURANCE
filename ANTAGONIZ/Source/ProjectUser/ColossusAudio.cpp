#include "ColossusAudio.hpp"
#include "ColossusFootEffects.hpp"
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
#include <random>
#include <utility>

namespace EnduranceColossus
{
namespace
{
bool finite(double v)
{
    std::uint64_t bits;
    std::memcpy(&bits, &v, sizeof bits);
    return (bits & 0x7ff0000000000000ull) != 0x7ff0000000000000ull;
}
bool finite(const glm::dvec3& v) { return finite(v.x) && finite(v.y) && finite(v.z); }
float bounded(float v, float fallback, float low, float high)
{ return finite(v) ? std::clamp(v, low, high) : fallback; }

// The engine's distance model is global and can be AL_NONE. Apply this
// colossus-only attenuation ourselves, leaving all other sources untouched.
// A broad near field keeps a kilometre-scale creature audible below its body.
float attenuation(double distance, float range)
{
    if (!finite(distance) || distance >= range) return 0;
    const double reference = range * .125;
    const double inverse = reference / (std::max)(reference, distance);
    const double t = std::clamp((distance / range - .75) / .25, 0.0, 1.0);
    return float(inverse * (1.0 - t * t * (3.0 - 2.0 * t)));
}

struct BufferBank
{
    Ge::SoundManager* manager;
    std::array<Ge::SoundBuffer*, 5> buffers{};
    std::string warning;
    explicit BufferBank(Ge::SoundManager* soundManager) : manager(soundManager) {}
    ~BufferBank()
    {
        for (auto* buffer : buffers) if (buffer) manager->releaseBuffer(buffer);
    }
};
}

struct ColossusAudio::Impl
{
    struct Voice
    {
        Ge::AudioSource* source = nullptr;
        glm::dvec3 position{0};
        float strength = 1;
        bool active = false;
    };
    Ge::SoundManager* manager;
    std::unique_ptr<BufferBank> bank;
    std::future<std::unique_ptr<BufferBank>> loading;
    std::shared_ptr<std::atomic_bool> cancelled = std::make_shared<std::atomic_bool>(false);
    std::array<Voice, ImpactVoices> voices;
    Ge::AudioSource* presence = nullptr;
    std::array<std::uint64_t, 6> sequences{};
    std::mt19937 random{0x434f4c4fu};
    ColossusAudioDiagnostics stats;
    ColossusAudioSettings applied;
    glm::dvec3 listener{0};
    glm::dvec3 right{1, 0, 0}, up{0, 1, 0}, forward{0, 0, -1};
    float presenceLevel = 0;
    int lastVariant = -1;
    bool listenerValid = false;

    explicit Impl(Ge::SoundManager* soundManager) : manager(soundManager) {}
    ~Impl()
    {
        cancelled->store(true);
        clear();
        // Sources go first: their shared buffers must outlive every voice.
        for (auto& voice : voices) if (voice.source) manager->releaseSource(voice.source);
        if (presence) manager->releaseSource(presence);
        if (loading.valid())
        {
            // Cancellation skips remaining files; at most the current decode
            // finishes on teardown, never during ordinary update or footplants.
            try { loading.get(); } catch (...) {}
        }
    }
    void configure(Ge::AudioSource* source, bool loop)
    {
        // AL_SOURCE_RELATIVE with manually transformed listener-space MONO
        // positions is genuine 3D panning, independent of world float precision.
        source->setRelative(false);
        source->setRolloffFactor(0);
        source->setVelocity(glm::vec3(0));
        source->setLoop(loop);
        source->setGain(0);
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
        Ge::SoundBuffer* initial = nullptr;
        for (unsigned i = 0; i < 4; ++i) if (bank->buffers[i]) { initial = bank->buffers[i]; break; }
        if (initial)
            for (auto& voice : voices)
            {
                voice.source = manager->createSource(initial, "Colossus footfall", false, false);
                if (voice.source) configure(voice.source, false);
            }
        if (bank->buffers[4])
        {
            presence = manager->createSource(bank->buffers[4], "Colossus presence", false, false);
            if (presence) configure(presence, true);
        }
    }
    glm::vec3 relativePosition(const glm::dvec3& position) const
    {
        const glm::dvec3 delta = position - listener;
        return glm::vec3(glm::dot(delta, right), glm::dot(delta, up), -glm::dot(delta, forward));
    }
    void updateListener(const glm::dvec3& position, const glm::vec3& direction)
    {
        listenerValid = finite(position) && finite(glm::dvec3(direction));
        if (!listenerValid) return;
        listener = position;
        const double length = glm::length(glm::dvec3(direction));
        if (length > .00001) forward = glm::dvec3(direction) / length;
        right = glm::cross(forward, glm::dvec3(0, 1, 0));
        const double width = glm::length(right);
        right = width > .00001 ? right / width : glm::dvec3(1, 0, 0);
        up = glm::normalize(glm::cross(right, forward));
    }
    void clear()
    {
        for (auto& voice : voices)
        {
            if (voice.source) voice.source->stop();
            voice.active = false;
        }
        if (presence) presence->stop();
        presenceLevel = 0; sequences = {}; listenerValid = false;
        stats.activeImpacts = 0; stats.presencePlaying = false;
    }
};

ColossusAudio::ColossusAudio(Ge::SoundManager* manager, const std::string& eventRoot)
    : m(std::make_unique<Impl>(manager))
{
    if (!manager) { m->stats.warning = "Colossus audio: sound manager unavailable"; return; }
    const auto cancelled = m->cancelled;
    m->stats.loading = true;
    try
    {
        m->loading = std::async(std::launch::async, [manager, eventRoot, cancelled]
        {
            auto bank = std::make_unique<BufferBank>(manager);
            const std::string root = eventRoot.empty() || eventRoot.back() == '/' || eventRoot.back() == '\\'
                ? eventRoot : eventRoot + '/';
            // Decode this small fixed bank once; publish only when all buffers have
            // settled. All five files are stereo: downmix on the worker for 3D.
            for (unsigned i = 0; i < bank->buffers.size() && !cancelled->load(); ++i)
            {
                const std::string filename = i == 4 ? "collossus_pressence.wav"
                    : "collossus_step_" + std::to_string(i + 1) + ".wav";
                bank->buffers[i] = manager->createBuffer((root + filename).c_str(), true, false,
                    i == 4 ? .35f : 0.0f);
                if (!bank->buffers[i] && bank->warning.empty())
                    bank->warning = "Colossus audio: unable to load " + filename;
            }
            return bank;
        });
    }
    catch (const std::exception& e)
    {
        m->stats.loading = false;
        m->stats.warning = std::string("Colossus audio worker: ") + e.what();
    }
}
ColossusAudio::~ColossusAudio() = default;
const ColossusAudioDiagnostics& ColossusAudio::diagnostics() const { return m->stats; }
void ColossusAudio::clear() { m->clear(); }

void ColossusAudio::update(float dt, const glm::dvec3& bodyWorld,
    const glm::dvec3& listenerWorld, const glm::vec3& listenerForward, bool moving)
{
    m->applied.volume = bounded(settings.volume, .85f, 0, 1);
    m->applied.presenceGain = bounded(settings.presenceGain, .32f, 0, 2);
    m->applied.impactGain = bounded(settings.impactGain, .90f, 0, 2);
    m->applied.presenceRange = bounded(settings.presenceRange, 6000, 100, 100000);
    m->applied.impactRange = bounded(settings.impactRange, 8000, 100, 100000);
    m->acceptBank();
    m->updateListener(listenerWorld, listenerForward);
    if (!m->manager || m->manager->isPaused()) return;
    if (!m->listenerValid || !finite(bodyWorld)) { m->clear(); return; }
    m->stats.activeImpacts = 0;
    for (auto& voice : m->voices)
    {
        if (!voice.active) continue;
        voice.active = voice.source->isPlaying();
        if (!voice.active) continue;
        const float gain = m->applied.volume * m->applied.impactGain * voice.strength *
            attenuation(glm::length(voice.position - m->listener), m->applied.impactRange);
        if (gain <= .0001f) { voice.source->stop(); voice.active = false; continue; }
        // World anchor remains fixed as the listener turns and moves.
        voice.source->setPosition(m->relativePosition(voice.position));
        voice.source->setGain(gain);
        ++m->stats.activeImpacts;
    }
    if (!m->presence) return;
    const float target = m->applied.volume * m->applied.presenceGain * (moving ? 1.0f : .45f) *
        attenuation(glm::length(bodyWorld - m->listener), m->applied.presenceRange);
    dt = bounded(dt, 0, 0, .25f);
    const float blend = 1.0f - std::exp(-dt * 2.0f);
    m->presenceLevel += (target - m->presenceLevel) * blend;
    m->presence->setGain(m->presenceLevel);
    if (m->presenceLevel > .0005f)
    {
        m->presence->setPosition(m->relativePosition(bodyWorld));
        if (!m->presence->isPlaying()) m->presence->play();
    }
    else if (target <= .0001f) m->presence->stop();
    m->stats.presencePlaying = m->presence->isPlaying();
}

bool ColossusAudio::plant(const FootImpactEffect& impact)
{
    if (impact.leg >= m->sequences.size() || impact.sequence <= m->sequences[impact.leg]) return false;
    m->sequences[impact.leg] = impact.sequence;
    if (!m->manager || m->manager->isPaused() || !m->listenerValid || !m->bank ||
        !finite(impact.position) || !finite(impact.strength) || impact.strength <= 0)
    { ++m->stats.skipped; return false; }
    const float strength = std::clamp(impact.strength, 0.0f, 1.0f);
    const float gain = m->applied.volume * m->applied.impactGain * strength *
        attenuation(glm::length(impact.position - m->listener), m->applied.impactRange);
    if (gain <= .0001f) { ++m->stats.skipped; return false; }
    Impl::Voice* chosen = nullptr;
    for (auto& voice : m->voices)
        if (voice.source && !voice.source->isPlaying()) { chosen = &voice; break; }
    if (!chosen) { ++m->stats.skipped; return false; }
    const unsigned start = m->random() % 4u;
    int variant = -1;
    for (unsigned pass = 0; pass < 2 && variant < 0; ++pass)
        for (unsigned i = 0; i < 4; ++i)
        {
            const unsigned candidate = (start + i) % 4;
            if (m->bank->buffers[candidate] && (pass || int(candidate) != m->lastVariant))
            { variant = int(candidate); break; }
        }
    if (variant < 0) { ++m->stats.skipped; return false; }
    chosen->source->stop();
    chosen->source->setSoundBuffer(m->bank->buffers[unsigned(variant)]);
    chosen->source->setPosition(m->relativePosition(impact.position));
    chosen->source->setPitch(.96f + .08f * float(m->random() % 1001u) / 1000.0f);
    chosen->source->setGain(gain);
    chosen->source->play();
    chosen->position = impact.position;
    chosen->strength = strength;
    chosen->active = true;
    m->lastVariant = variant;
    ++m->stats.impacts;
    ++m->stats.activeImpacts;
    return true;
}
}
