#include "EnduranceCharacterAudio.hpp"
#include "AudioManager.hpp"
#include "EnduranceFootstepContact.hpp"
#include "Engine.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <future>
#include <random>

namespace EnduranceCharacterAudio
{
namespace
{
constexpr float VoiceGainBoost = 4.0f;

float bounded(float v, float fallback, float low, float high)
{
    std::uint32_t bits; std::memcpy(&bits, &v, sizeof(bits));
    return (bits & 0x7f800000u) == 0x7f800000u ? fallback : std::clamp(v, low, high);
}
std::size_t index(Cue c) { return static_cast<std::size_t>(c); }
std::size_t index(Surface s) { return static_cast<std::size_t>(s); }
}

struct Player::Impl
{
    struct Entry
    {
        const Clip* clip = nullptr;
        std::string key;
        bool voice = false, wanted = false, active = false, ready = false;
    };
    AudioManager audio;
    Catalog catalog;
    std::future<Catalog> catalogJob;
    std::vector<Entry> entries;
    std::vector<const Clip*> desired;
    std::mt19937 random{0x4a414445u};
    Diagnostics stats;
    const ptrClass* pc = Engine::getPtrClassAddr();
    Surface candidate = Surface::Dirt;
    float candidateAge = 0, appliedVolume = -1, impactWait = 0, voiceWait = 0, scrapeWait = 0;
    std::uint64_t jumpSequence = 0, landSequence = 0, footSequence = 0, nextKey = 0;
    double previousSeconds = 0;
    bool baseline = false, bankChosen = false, bankDirty = false, hasClock = false;
    const Clip* lastImpact = nullptr;
    const Clip* lastVoice = nullptr;

    bool playing(const Entry& e) const
    { return e.active; }
    void refresh()
    {
        stats.readyClips = stats.activeSounds = 0;
        for (auto& e : entries)
        {
            if (!e.ready) e.ready = audio.isReady(e.key);
            if (e.active) e.active = audio.playbackStatus(e.key).state == AudioPlaybackState::PLAYING;
            stats.readyClips += e.ready; stats.activeSounds += e.active;
        }
    }
    Entry* entry(const Clip* clip)
    {
        for (auto& e : entries) if (e.clip->path == clip->path) return &e;
        return nullptr;
    }
    bool voiceClip(const Clip* clip) const
    {
        for (const auto& c : catalog.jumpVoices) if (&c == clip) return true;
        for (const auto& c : catalog.landVoices) if (&c == clip) return true;
        return false;
    }
    void want(const Variants& variants, unsigned limit)
    {
        for (unsigned i = 0; i < (std::min)(limit, unsigned(variants.size())); ++i)
        {
            const auto* clip = &variants[i];
            if (std::none_of(desired.begin(), desired.end(), [&](const Clip* c) { return c->path == clip->path; }))
                desired.push_back(clip);
        }
    }
    void chooseBank(Surface surface)
    {
        stats.surface = surface; bankChosen = true; bankDirty = true;
        desired.clear();
        const auto& bank = catalog.surfaces[index(surface)];
        const auto& fallback = catalog.surfaces[index(Surface::Dirt)];
        // First impacts are ready ahead of extra variations and vocal accents.
        for (Cue cue : {Cue::Walk, Cue::Run, Cue::Jump, Cue::Land}) want(bank.cues[index(cue)], 1);
        for (Cue cue : {Cue::Walk, Cue::Run, Cue::Jump, Cue::Land}) want(fallback.cues[index(cue)], 1);
        for (const auto& variants : bank.cues) want(variants, FootstepVariantLimit);
        want(catalog.jumpVoices, 3); want(catalog.landVoices, 3);
        for (auto& e : entries)
            e.wanted = std::any_of(desired.begin(), desired.end(), [&](const Clip* c) { return c->path == e.clip->path; });
    }
    void serviceBank()
    {
        // A settled bank needs no path comparisons or residency requests.
        if (!bankDirty && std::all_of(entries.begin(), entries.end(), [](const Entry& e) { return e.wanted; })) return;
        // Completed old footsteps retire before another biome's PCM is queued.
        for (auto i = entries.begin(); i != entries.end();)
        {
            if (!i->wanted && !playing(*i)) { audio.releaseSound(i->key); i = entries.erase(i); }
            else ++i;
        }
        std::uint64_t bytes = 0;
        for (const auto& e : entries) bytes += e.clip->decodedBytes;
        unsigned added = 0;
        for (const auto* clip : desired)
        {
            if (entry(clip)) continue;
            if (added >= 2 || entries.size() >= MaxResidentClips) break;
            if (clip->decodedBytes > MaxResidentBytes - bytes) continue;
            Entry e; e.clip = clip; e.voice = voiceClip(clip); e.wanted = true;
            e.key = "endurance/character/" + std::to_string(++nextKey);
            audio.registerSound(e.key, {clip->path}, e.voice ? .12f : 0.0f);
            audio.configureSpatial(e.key, true, glm::vec3(0), e.voice ? 3.0f : 2.0f,
                e.voice ? 28.0f : 20.0f, .55f);
            audio.preload(e.key, SoundType::SFX);
            bytes += clip->decodedBytes; entries.push_back(std::move(e)); ++added;
        }
        stats.residentBytes = bytes; stats.residentClips = unsigned(entries.size());
        bankDirty = added == 2;
        stats.readyClips = stats.activeSounds = 0;
        for (const auto& e : entries)
        { stats.readyClips += e.ready; stats.activeSounds += playing(e); }
    }
    bool emit(const Variants& variants, const glm::vec3& position, float gain, bool voice, float pitch = 1.0f)
    {
        if (variants.empty() || gain <= .001f) return false;
        unsigned active = 0;
        for (const auto& e : entries) if (e.voice == voice && playing(e)) ++active;
        if (active >= (voice ? 1u : MaxActiveImpacts)) return false;
        const Clip* last = voice ? lastVoice : lastImpact;
        const std::size_t first = random() % variants.size();
        for (unsigned pass = 0; pass < 2; ++pass)
            for (std::size_t i = 0; i < variants.size(); ++i)
            {
                const auto* clip = &variants[(first + i) % variants.size()];
                auto* e = entry(clip);
                if (!e || !e->ready || playing(*e) || (pass == 0 && clip == last)) continue;
                audio.setPosition(e->key, position);
                const float variation = float(random() % 1001) / 1000.0f;
                audio.setPitch(e->key, pitch * (voice ? .99f + .02f * variation : .96f + .08f * variation));
                if (!audio.playReady(e->key, AudioPlayType::ONCE, SoundType::SFX, 0,
                    bounded(gain * clip->gain, 0, 0, 1))) return false;
                e->active = true;
                if (voice) { lastVoice = clip; ++stats.voices; }
                else { lastImpact = clip; ++stats.impacts; }
                return true;
            }
        return false;
    }
    void impact(Cue cue, const glm::vec3& position, float gain, float pitch = 1)
    {
        if (impactWait > 0) return;
        bool result = emit(catalog.surfaces[index(stats.surface)].cues[index(cue)], position, gain, false, pitch);
        if (!result && stats.surface != Surface::Dirt)
            result = emit(catalog.surfaces[index(Surface::Dirt)].cues[index(cue)], position, gain * .65f, false, pitch);
        if (result) impactWait = .075f; // Bound dense/high-speed contacts without changing animation.
        else ++stats.skipped; // Never enqueue a missed impact for delayed playback.
    }
    void vocal(bool landing, const glm::vec3& head, float gain)
    {
        if (voiceWait > 0) return;
        // Keep the user's voice slider and per-take balance; emit retains the
        // normalized gain ceiling for strong landings. Impact mixing is separate.
        if (emit(landing ? catalog.landVoices : catalog.jumpVoices, head, gain * VoiceGainBoost, true, 1.015f))
            voiceWait = 2.4f;
    }
};

Player::Player(const std::string& effectRoot) : m(std::make_unique<Impl>())
{
    m->entries.reserve(MaxResidentClips); m->desired.reserve(MaxResidentClips);
    m->catalogJob = std::async(std::launch::async, [effectRoot] { return loadCatalog(effectRoot); });
}
Player::~Player() = default;
const Diagnostics& Player::diagnostics() const { return m->stats; }
void Player::reset()
{
    // Preloads are silent already. stop() would cancel an in-flight load and
    // leave its resident entry permanently unready after a teleport.
    for (auto& e : m->entries)
        if (e.active) { m->audio.stop(e.key); e.active = false; }
    m->footSequence = 0;
    m->baseline = m->hasClock = false; m->impactWait = m->voiceWait = m->scrapeWait = 0;
}

void Player::update(float dt, const EnduranceCharacter::LocomotionState& state,
    const EnduranceCharacter::CharacterAnimationDiagnostics& animation,
    const EnduranceCharacter::LocomotionPoseDiagnostics& pose, int biome, const glm::vec3& head, bool validPose)
{
    using namespace EnduranceCharacter;
    if (m->pc && m->pc->soundManager && m->pc->soundManager->isPaused())
    {
        // Editor/replay snapshots can still change while the mixer is paused.
        // Consume their counters, never replay the intervening events later.
        m->jumpSequence = state.jumpSequence; m->landSequence = state.landingSequence;
        m->previousSeconds = state.seconds;
        if (animation.footstepCount) m->footSequence = animation.footsteps[animation.footstepCount - 1].sequence;
        return;
    }
    dt = bounded(dt, 0, 0, .1f);
    // Physics can advance several ticks during a slow render. Cooldowns use
    // that clock, otherwise a legitimate landing voice stays blocked at low FPS.
    const float elapsed = m->hasClock ? bounded(float(state.seconds - m->previousSeconds), 0, 0, 1) : 0;
    m->previousSeconds = state.seconds; m->hasClock = true;
    m->refresh();
    if (m->catalogJob.valid() && m->catalogJob.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
    {
        try
        {
            m->catalog = m->catalogJob.get(); m->stats.catalogReady = true;
            if (!m->catalog.warnings.empty()) m->stats.warning = m->catalog.warnings.front();
        }
        catch (const std::exception& e) { m->stats.warning = e.what(); }
    }
    const bool usable = !state.spawnPending && !state.waitingForCollision && validPose;
    if (m->stats.catalogReady)
    {
        const auto target = surfaceForBiome(biome);
        if (!m->bankChosen) m->chooseBank(target);
        else if (target != m->stats.surface && biome >= 0)
        {
            if (target != m->candidate) { m->candidate = target; m->candidateAge = 0; }
            m->candidateAge += dt;
            if (m->candidateAge >= .35f) { m->chooseBank(target); m->candidateAge = 0; }
        }
        else m->candidateAge = 0;
        m->serviceBank();
    }
    const float volume = bounded(settings.volume, .7f, 0, 1);
    if (volume != m->appliedVolume) { m->audio.setMasterVolume(volume); m->appliedVolume = volume; }
    m->audio.update();
    for (const auto& e : m->entries) if (e.voice && m->playing(e)) m->audio.setPosition(e.key, head);
    m->impactWait -= elapsed; m->voiceWait -= elapsed; m->scrapeWait -= elapsed;
    if (!usable || !m->baseline || !m->stats.catalogReady || dt <= 0)
    {
        m->jumpSequence = state.jumpSequence; m->landSequence = state.landingSequence;
        if (animation.footstepCount) m->footSequence = animation.footsteps[animation.footstepCount - 1].sequence;
        m->baseline = usable && m->stats.catalogReady;
        return;
    }
    const float speed = glm::length(state.relativeVelocity);
    const float footGain = bounded(settings.footsteps, .45f, 0, 1);
    const float voiceGain = bounded(settings.voice, .35f, 0, 1);
    if (state.jumpSequence != m->jumpSequence)
    {
        m->jumpSequence = state.jumpSequence;
        m->impact(Cue::Jump, state.position, footGain * .65f);
        m->vocal(false, head, voiceGain * .72f);
    }
    if (state.landingSequence != m->landSequence)
    {
        m->landSequence = state.landingSequence;
        // Small support flickers are not heavy landings. The controller retains
        // the actual impact across render frames, unlike its transient event.
        if (state.grounded && state.lastLandingImpact > 2.0f)
        {
            const float strength = std::clamp(state.lastLandingImpact / 22.0f, 0.0f, 1.0f);
            m->impact(Cue::Land, state.position, footGain * (.65f + .35f * strength));
            if (state.lastLandingImpact > 6.0f) m->vocal(true, head, voiceGain * (.5f + .5f * strength));
            m->impactWait = (std::max)(m->impactWait, .12f);
        }
    }
    for (unsigned i = 0; i < animation.footstepCount; ++i)
    {
        const auto& event = animation.footsteps[i];
        if (event.sequence <= m->footSequence) continue;
        m->footSequence = event.sequence;
        FootstepContact contact;
        if (footstepContact(event, state, pose, contact))
            m->impact(speed < 3.2f ? Cue::Walk : Cue::Run, contact.point,
                footGain * (.45f + .35f * std::clamp(speed / 15.0f, 0.0f, 1.0f)));
    }
    if (state.braking && state.grounded && speed > 1.5f && m->scrapeWait <= 0)
    {
        const bool sliding = animation.mode == CharacterAnimationMode::SlideEntry ||
            animation.mode == CharacterAnimationMode::SlideHold || animation.mode == CharacterAnimationMode::SlideRecovery;
        if (sliding || animation.mode == CharacterAnimationMode::RunToWalk)
            for (unsigned side = 0; side < 2; ++side)
            {
                FootstepEvent event; event.foot = side;
                FootstepContact contact;
                if (!footstepContact(event, state, pose, contact)) continue;
                m->impact(Cue::Scrape, contact.point, footGain * (sliding ? .6f : .3f), .85f);
                m->scrapeWait = .28f; break;
            }
    }
}
}
