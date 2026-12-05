#include "MeteorShowerAudio.hpp"
#include "MeteorShowerMotion.hpp"
#include "Fixture.hpp"
#include <chrono>
#include <cmath>
#include <iostream>
#include <limits>
#include <set>
#include <stdexcept>

using namespace EnduranceMeteor;
namespace
{
const glm::dvec3 origin(1000000000.0, 0, -1000000000.0);
const glm::vec3 forward(0,0,-1);
void require(bool condition, const char* message)
{ if (!condition) throw std::runtime_error(message); }
void ready(MeteorShowerAudio& audio)
{
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    do
    {
        audio.update(.016f, nullptr, 0, origin, forward);
        require(std::chrono::steady_clock::now() < deadline, "Audio loader timed out");
        if (audio.diagnostics().loading) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    } while (audio.diagnostics().loading);
}
Instance rock(std::uint64_t id, glm::dvec3 offset = {1000,0,0}, float diameter = 1000)
{
    Instance result;
    result.id = id; result.position = origin + offset; result.previousPosition = result.position;
    result.velocity = {-600,0,0}; result.diameter = diameter; result.airborne = true; result.visibility = 1;
    return result;
}
Impact hit(std::uint64_t id, glm::dvec3 offset = {1000,0,0}, float diameter = 1000)
{
    Impact result;
    result.id = id; result.position = origin + offset; result.diameter = diameter; result.seed = unsigned(id);
    return result;
}
std::vector<Ge::AudioSource*> playing(const Ge::SoundManager& manager, bool loops)
{
    std::vector<Ge::AudioSource*> out;
    for (auto* source : manager.sources) if (source->playing && source->loop == loops) out.push_back(source);
    return out;
}
unsigned starts(const Ge::SoundManager& manager)
{
    unsigned result = 0;
    for (auto* source : manager.sources) result += source->starts;
    return result;
}
void settledUpdate(MeteorShowerAudio& audio, Instance& instance)
{
    for (unsigned i = 0; i < 50; ++i) audio.update(.1f, &instance, 1, origin, forward);
}
void playback()
{
    Ge::SoundManager manager;
    {
        MeteorShowerAudio audio(&manager, "Event"); ready(audio);
        require(manager.loadCalls == 7 && manager.buffers.size() == 7, "Seven shared buffers not loaded once");
        require(audio.diagnostics().readyClips == 7, "Bank readiness missing");
        std::set<std::string> names;
        unsigned seams = 0;
        for (auto* buffer : manager.buffers)
        {
            names.insert(buffer->path);
            const bool flame = buffer->path.find("flame_trow_asteroid_") != std::string::npos;
            require(buffer->mono, "Spatial buffer was not downmixed to mono");
            require((buffer->seam > 0) == flame, "Loop seam conditioning must apply to both flame clips only");
            seams += buffer->seam > 0;
        }
        require(seams == 2 && names.count("Event/flame_trow_asteroid_1.wav") &&
            names.count("Event/flame_trow_asteroid_2.wav") && names.count("Event/gravat_asteroid.wav") &&
            names.count("Event/huge_explosion_asteroid.wav"), "Incorrect meteor asset paths");
        for (unsigned i = 0; i < 3; ++i)
            require(names.count("Event/explosion_debris_short_" + std::to_string(i) + ".wav"), "Missing debris variant");
        const auto capacity = MeteorShowerAudio::FlightVoices + MeteorShowerAudio::BoomVoices +
            MeteorShowerAudio::DebrisVoices + MeteorShowerAudio::RubbleVoices;
        require(manager.sources.size() == capacity, "Unbounded or incomplete voice pools");
        for (auto* source : manager.sources)
            require(!source->world && source->rolloff == 0, "Manual range must not double-attenuate listener-space sources");

        Instance instance = rock(1);
        settledUpdate(audio, instance);
        auto flights = playing(manager, true);
        require(flights.size() == 1, "One airborne rock should have exactly one continuous voice");
        auto* flight = flights.front();
        require(flight->position == glm::vec3(1000,0,0), "Large-world precision was lost before listener subtraction");
        require(glm::length(flight->velocity - glm::vec3(-90,0,0)) < .01f, "Physical flight velocity not passed to native Doppler");
        const auto initialStarts = starts(manager), initialSeeks = flight->seeks;
        settledUpdate(audio, instance);
        require(starts(manager) == initialStarts && flight->seeks == initialSeeks, "Continuous flight restarted or sought every frame");
        audio.update(.1f, &instance, 1, origin, {1,0,0});
        require(glm::length(flight->position - glm::vec3(0,0,-1000)) < .001f, "Camera rotation did not update spatial panning");
        require(glm::length(flight->velocity - glm::vec3(0,0,90)) < .01f, "Camera rotation introduced false Doppler velocity");
        audio.update(.1f, &instance, 1, origin + glm::dvec3(1,0,0), forward);
        require(glm::length(flight->velocity) > 90 && glm::length(flight->velocity) <= 100.01f,
            "Listener translation not reflected in bounded Doppler velocity");
        instance.velocity = {-6000,0,0};
        audio.update(.1f, &instance, 1, origin + glm::dvec3(1,0,0), forward);
        require(glm::length(flight->velocity) <= 100.01f, "Supersonic input escaped the Doppler safety bound");
        instance.velocity = {-600,0,0}; instance.airborne = false;
        audio.update(.016f, &instance, 1, origin, forward);
        require(playing(manager, true).empty(), "Flight loop lingered after impact");

        // Fixed pools remain stable when many rocks are audible simultaneously.
        std::array<Instance, MaxMeteors> dense{};
        for (std::size_t i = 0; i < dense.size(); ++i) dense[i] = rock(100 + i, {500 + double(i)*25,0,0});
        for (unsigned i = 0; i < 20; ++i) audio.update(.1f, dense.data(), dense.size(), origin, forward);
        flights = playing(manager, true);
        require(flights.size() == MeteorShowerAudio::FlightVoices, "Dense shower did not respect flight voice budget");
        std::set<std::string> loopVariants;
        for (auto* source : flights) loopVariants.insert(source->buffer->path);
        require(loopVariants.size() == 2, "Both uploaded flame variants must be used as loops");
        const auto denseStarts = starts(manager);
        for (unsigned i = 0; i < 30; ++i) audio.update(.016f, dense.data(), dense.size(), origin, forward);
        require(starts(manager) == denseStarts, "Voice selection churned between stationary ranked candidates");
        require(manager.sourceCreates == capacity && manager.loadCalls == 7, "Playback allocated sources or reloaded sounds");

        audio.clear(); instance = rock(1000);
        settledUpdate(audio, instance); const float nearGain = playing(manager, true).front()->gain;
        instance.position = origin + glm::dvec3(6000,0,0); settledUpdate(audio, instance);
        flights = playing(manager, true);
        require(flights.size() == 1 && flights.front()->gain > .001f && flights.front()->gain < nearGain,
            "Flight is not progressively audible at kilometre scale");
        instance.position = origin + glm::dvec3(audio.settings.flightRange + 100,0,0); settledUpdate(audio, instance);
        require(playing(manager, true).empty(), "Maximum flight range did not become silent");

        // Impacts are fixed world anchors; new hits may overlap without restarting older ones.
        audio.clear(); audio.update(.016f, nullptr, 0, origin, forward);
        require(audio.impact(hit(2000)), "Audible ground impact was lost");
        require(!audio.impact(hit(2000)), "Repeated contact replayed an impact");
        auto tails = playing(manager, false);
        require(tails.size() >= 2 && audio.active(), "Ground impact layers or tail lifecycle missing");
        auto* anchor = tails.front();
        const auto anchorStarts = anchor->starts;
        require(audio.impact(hit(2001, {1500,0,0})), "Overlapping ground impact was lost");
        require(anchor->starts == anchorStarts, "New impact restarted an older tail");
        audio.update(.1f, nullptr, 0, origin + glm::dvec3(.125,0,0), {1,0,0});
        require(glm::length(anchor->position - glm::vec3(0,0,-999.875f)) < .001f,
            "Impact followed the listener instead of remaining world anchored");
        for (auto* source : manager.sources) source->stop();
        audio.update(.1f, nullptr, 0, origin, forward);
        require(!audio.active(), "Finished audio tails keep event alive");
        require(audio.impact(hit(2002, {12000,0,0})), "Large meteor boom should carry over several kilometres");
        require(!audio.impact(hit(2003, {audio.settings.impactRange + 1,0,0})), "Impact played beyond maximum range");
        require(!audio.impact(hit(2003)), "Previously inaudible contact replayed later");
        const auto impactRange = audio.settings.impactRange;
        audio.settings.impactRange = 100;
        audio.update(.1f, nullptr, 0, origin, forward);
        require(playing(manager, false).empty() && !audio.active(), "Live impact range did not affect existing tails");
        audio.settings.impactRange = impactRange;
        audio.update(.1f, nullptr, 0, origin, forward);
        require(audio.impact(hit(2004)), "Impact missing after restoring range");
        bool rubblePlaying = false;
        for (auto* source : playing(manager, false)) rubblePlaying |= source->name == "Meteor rubble";
        require(rubblePlaying, "Nearby rubble layer missing");
        const auto rubbleRange = audio.settings.rubbleRange;
        audio.settings.rubbleRange = 100;
        audio.update(.1f, nullptr, 0, origin, forward);
        for (auto* source : playing(manager, false))
            require(source->name != "Meteor rubble", "Live rubble range did not affect existing tails");
        require(!playing(manager, false).empty(), "Rubble range incorrectly silenced distant boom/debris");
        audio.settings.rubbleRange = rubbleRange;

        audio.clear(); instance = rock(3000); settledUpdate(audio, instance);
        const auto beforePause = starts(manager);
        manager.paused = true;
        audio.update(.1f, &instance, 1, origin + glm::dvec3(1000,0,0), forward);
        require(!audio.impact(hit(3001)), "Paused impact should not start playback");
        require(starts(manager) == beforePause, "Paused update restarted playback");
        manager.paused = false;
        audio.update(.016f, &instance, 1, origin + glm::dvec3(1000,0,0), forward);
        require(!audio.impact(hit(3001)), "Paused impact replayed after resume");
        for (auto* source : playing(manager, true))
            require(glm::length(source->velocity) <= 100.01f, "Resume created an unbounded listener velocity spike");
        audio.clear(); require(playing(manager, true).empty() && playing(manager, false).empty() && !audio.active(),
            "Event cancellation did not stop every source");
        settledUpdate(audio, instance);
        audio.settings.volume = 0; settledUpdate(audio, instance);
        require(playing(manager, true).empty() && !audio.impact(hit(4000)), "Muted event still plays");
        audio.settings.volume = std::numeric_limits<float>::quiet_NaN();
        settledUpdate(audio, instance);
        flights = playing(manager, true);
        require(flights.size() == 1 && flights.front()->gain > 0 && flights.front()->gain <= 1,
            "Invalid gain did not fall back to a safe value");
        audio.update(.016f, &instance, 1,
            glm::dvec3(std::numeric_limits<double>::quiet_NaN(),0,0), forward);
        require(!audio.active() && playing(manager, true).empty(), "Invalid listener leaked NaNs to active playback");
        settledUpdate(audio, instance);
        require(playing(manager, true).size() == 1, "Valid listener did not recover after invalid input");
        require(manager.sourceCreates == capacity && manager.loadCalls == 7, "Reset reallocated the fixed sound bank");
    }
    require(manager.sources.empty() && manager.buffers.empty() && manager.releaseCount == 7,
        "Sources and shared buffers leaked on event teardown");
}
void failures()
{
    {
        Ge::SoundManager manager; manager.fail = true;
        MeteorShowerAudio audio(&manager, "missing"); ready(audio);
        require(audio.diagnostics().readyClips == 0 && !audio.diagnostics().warning.empty(), "Missing bank not reported");
        auto instance = rock(1);
        for (unsigned i = 0; i < 30; ++i) audio.update(.1f, &instance, 1, origin, forward);
        require(!audio.impact(hit(1)) && manager.loadCalls == 7 && manager.sources.empty(), "Missing assets retried or played");
    }
    {
        Ge::SoundManager manager; manager.failFile = "flame_trow_asteroid_1.wav";
        MeteorShowerAudio audio(&manager, "Event"); ready(audio);
        require(audio.diagnostics().readyClips == 6 && !audio.diagnostics().warning.empty(), "Partial missing asset not reported");
        std::array<Instance, 8> instances;
        for (unsigned i = 0; i < instances.size(); ++i) instances[i] = rock(i + 1, {1000 + double(i)*10,0,0});
        for (unsigned i = 0; i < 20; ++i) audio.update(.1f, instances.data(), instances.size(), origin, forward);
        require(!playing(manager, true).empty() && audio.impact(hit(100)), "Partial bank failure disabled usable sounds");
    }
    {
        Ge::SoundManager manager; manager.block = true;
        auto audio = std::make_unique<MeteorShowerAudio>(&manager, "Event");
        {
            std::unique_lock<std::mutex> lock(manager.mutex);
            require(manager.cv.wait_for(lock, std::chrono::seconds(3), [&]{ return manager.entered; }), "Decode did not enter worker");
        }
        std::thread finish([&]
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
            std::lock_guard<std::mutex> lock(manager.mutex);
            manager.release = true; manager.cv.notify_all();
        });
        audio.reset(); finish.join();
        require(manager.loadCalls == 1 && manager.buffers.empty() && manager.sources.empty(), "Cancellation continued decoding or leaked bank");
    }
    {
        MeteorShowerAudio audio(nullptr, "Event"); ready(audio);
        require(!audio.diagnostics().warning.empty() && !audio.impact(hit(1)), "Unavailable audio device was not graceful");
    }
}
}
int main()
{
    try
    {
        playback(); failures();
        std::cout << "Meteor audio: asynchronous shared bank, bounded stable loops, native velocity inputs, kilometre range, impact tails, pause and teardown OK\n";
    }
    catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
