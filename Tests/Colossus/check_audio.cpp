#include "ColossusAudio.hpp"
#include "ColossusFootEffects.hpp"
#include "Fixture.hpp"
#include <chrono>
#include <cmath>
#include <iostream>
#include <limits>
using namespace EnduranceColossus;

const glm::dvec3 origin(1000000000.0, 0, -1000000000.0);
const glm::vec3 forward(0,0,-1);
void ready(ColossusAudio& audio)
{
    for (unsigned i = 0; i < 1000 && audio.diagnostics().loading; ++i)
    {
        audio.update(.016f, origin + glm::dvec3(0,500,0), origin, forward, true);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    assert(!audio.diagnostics().loading);
}
FootImpactEffect event(unsigned sequence, glm::dvec3 offset = {1000,0,0})
{
    FootImpactEffect result;
    result.sequence = sequence; result.leg = 0; result.position = origin + offset;
    result.lod = 2; // The giant is audible beyond the particle/render LOD.
    return result;
}
int main()
{
    Ge::SoundManager manager;
    {
        ColossusAudio audio(&manager, "Event"); ready(audio);
        assert(manager.loadCalls == 5 && manager.buffers.size() == 5 && manager.sources.size() == 7);
        for (unsigned i = 0; i < 4; ++i)
        {
            assert(manager.buffers[i]->path == "Event/collossus_step_" + std::to_string(i+1) + ".wav");
            assert(manager.buffers[i]->seam == 0);
        }
        assert(manager.buffers[4]->path == "Event/collossus_pressence.wav" && manager.buffers[4]->seam > 0);
        for (auto* source : manager.sources) assert(!source->world && source->rolloff == 0);
        auto* presence = manager.sources.back();
        assert(presence->loop && presence->playing);
        Ge::SoundBuffer* previous = nullptr;
        for (unsigned i = 0; i < 6; ++i)
        {
            assert(audio.plant(event(i + 1)));
            assert(manager.sources[i]->buffer != previous);
            previous = manager.sources[i]->buffer;
            assert(manager.sources[i]->position == glm::vec3(1000,0,0));
            assert(manager.sources[i]->gain > .7f && manager.sources[i]->gain <= 1);
        }
        assert(!audio.plant(event(7))); // Never interrupt a tail when the pool is full.
        assert(!audio.plant(event(6))); // Duplicate contact consumed.
        assert(manager.loadCalls == 5 && audio.diagnostics().activeImpacts == 6);
        audio.update(.016f, origin, origin + glm::dvec3(.125,0,0), glm::vec3(1,0,0), true);
        assert(std::abs(manager.sources[0]->position.z + 999.875f) < .001f);
        assert(std::abs(manager.sources[0]->position.x) < .001f);
        for (unsigned i = 0; i < 6; ++i) manager.sources[i]->stop();
        audio.update(.016f, origin, origin, forward, true);
        assert(audio.plant(event(8, {4000,0,0})));
        assert(manager.sources[0]->gain > .1f); // Still plainly audible at4km.
        assert(!audio.plant(event(9, {8000,0,0})));
        audio.update(.016f, origin, origin + glm::dvec3(7000,0,0), forward, true);
        assert(!audio.plant(event(9, {8000,0,0}))); // Out-of-range contacts never replay.
        manager.paused = true;
        assert(!audio.plant(event(10, {7000,0,0})));
        manager.paused = false;
        assert(!audio.plant(event(10, {7000,0,0})));
        audio.clear();
        assert(!presence->playing && audio.diagnostics().activeImpacts == 0);
        audio.update(.016f, origin, origin, forward, false);
        assert(audio.plant(event(1)));
        audio.settings.volume = 0;
        audio.update(.016f, origin, origin, forward, true);
        assert(audio.diagnostics().activeImpacts == 0);
        assert(!audio.plant(event(2)));
        audio.settings.volume = std::numeric_limits<float>::quiet_NaN();
        audio.update(.016f, origin, origin, forward, true);
        assert(audio.plant(event(3)));
        assert(manager.loadCalls == 5);
    }
    assert(manager.buffers.empty() && manager.sources.empty() && manager.releaseCount == 5);
    {
        Ge::SoundManager failed; failed.fail = true;
        ColossusAudio audio(&failed, "missing"); ready(audio);
        assert(audio.diagnostics().readyClips == 0 && !audio.diagnostics().warning.empty());
        assert(!audio.plant(event(1)));
        for (unsigned i = 0; i < 20; ++i) audio.update(.1f, origin, origin, forward, true);
        assert(failed.loadCalls == 5); // No per-frame retry storm.
    }
    {
        Ge::SoundManager cancelled; cancelled.block = true;
        auto audio = std::make_unique<ColossusAudio>(&cancelled, "Event");
        {
            std::unique_lock<std::mutex> lock(cancelled.mutex);
            cancelled.cv.wait(lock, [&]{ return cancelled.entered; });
        }
        std::thread finish([&]
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            std::lock_guard<std::mutex> lock(cancelled.mutex);
            cancelled.release = true; cancelled.cv.notify_all();
        });
        audio.reset(); finish.join();
        assert(cancelled.loadCalls == 1 && cancelled.buffers.empty() && cancelled.sources.empty());
    }
    std::cout << "Colossus audio: bounded voices, shared mono PCM, long-range 3D, sequence gates and cancellation passed\n";
}
