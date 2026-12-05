#pragma once

#include <atomic>
#include <cassert>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <glm/glm.hpp>

inline constexpr int AL_STOPPED = 0;
inline constexpr int AL_PLAYING = 1;
inline constexpr int AL_PAUSED = 2;
inline const std::thread::id audioFixtureMainThread = std::this_thread::get_id();

namespace Ge
{
class SoundBuffer
{
public:
    explicit SoundBuffer(std::string name) : path(std::move(name)) {}
    float getTime() const { return duration; }
    const std::string path;
    float duration = 30.0f;
};

class AudioSource
{
public:
    explicit AudioSource(SoundBuffer* buffer) : buffer(buffer) {}
    void play()
    {
        if (state == AL_PLAYING) ++interruptionCount;
        state = AL_PLAYING; ++playCount;
    }
    void pause() { state = AL_PAUSED; }
    void stop()
    {
        if (state == AL_PLAYING && offset < buffer->getTime()) ++interruptionCount;
        state = AL_STOPPED;
    }
    bool isPlaying() const { return state == AL_PLAYING; }
    int SourceState() const { return state; }
    float getTime() const { return offset; }
    void setGain(float value)
    {
        // Real AudioSource caches both local/bus gains in ordinary floats.
        // AudioManager must not mutate that cache from its loading worker.
        assert(std::this_thread::get_id() == audioFixtureMainThread);
        gain = value;
    }
    void setLoop(bool value) { looping = value; }
    void setPitch(float value)
    {
        assert(std::this_thread::get_id() == audioFixtureMainThread);
        pitch = value;
    }
    void setSoundBuffer(SoundBuffer* value) { buffer = value; offset = 0.0f; }
    void setRelative(bool value) { spatialized = value; }
    void setPosition(const glm::vec3& value) { x = value.x; y = value.y; z = value.z; }
    void setRefDistance(float) {}
    void setMaxDistance(float) {}
    void setRolloffFactor(float) {}

    SoundBuffer* buffer;
    std::atomic<int> state{ AL_STOPPED };
    std::atomic<unsigned> playCount{ 0 };
    std::atomic<unsigned> interruptionCount{ 0 };
    std::atomic<float> gain{ 1.0f };
    std::atomic<float> pitch{ 1.0f };
    std::atomic<bool> spatialized{ false };
    std::atomic<float> x{ 0.0f }, y{ 0.0f }, z{ 0.0f };
    float offset = 0.0f;
    bool looping = false;
};

class SoundManager
{
public:
    struct Snapshot
    {
        std::string path;
        bool spatialized = false;
        glm::vec3 position{};
        int state = AL_STOPPED;
        float gain = 0.0f, pitch = 1.0f;
        unsigned plays = 0, interruptions = 0;
        float offset = 0.0f;
    };
    SoundBuffer* createBuffer(const char* path, bool = false, bool = false, float = 0.0f, float resonance = 0.0f)
    {
        std::unique_lock<std::mutex> lock(mutex);
        ++loadCalls[path];
        resonanceMix[path] = resonance;
        changed.notify_all();
        changed.wait(lock, [&] { return blocked.count(path) == 0; });
        if (std::string(path).find("missing") == 0 || failed.count(path)) return nullptr;
        auto* result = new SoundBuffer(path);
        buffers.insert(result);
        return result;
    }
    void releaseBuffer(SoundBuffer* value)
    {
        std::lock_guard<std::mutex> lock(mutex);
        for (auto* source : sources) assert(source->buffer != value);
        assert(buffers.erase(value) == 1);
        delete value;
    }
    AudioSource* createSource(SoundBuffer* buffer, const std::string&, bool, bool registerSceneObject = true)
    {
        // AudioManager's worker must not mutate the main-thread scene registry.
        assert(!registerSceneObject || std::this_thread::get_id() == audioFixtureMainThread);
        std::lock_guard<std::mutex> lock(mutex);
        auto* result = new AudioSource(buffer);
        sources.insert(result);
        return result;
    }
    void releaseSource(AudioSource* value)
    {
        std::lock_guard<std::mutex> lock(mutex);
        assert(sources.erase(value) == 1);
        delete value;
    }
    bool isPaused() const { return paused; }
    void block(const std::string& path)
    {
        std::lock_guard<std::mutex> lock(mutex);
        blocked.insert(path);
    }
    void unblock(const std::string& path)
    {
        std::lock_guard<std::mutex> lock(mutex);
        blocked.erase(path);
        changed.notify_all();
    }
    void waitForLoad(const std::string& path)
    {
        std::unique_lock<std::mutex> lock(mutex);
        assert(changed.wait_for(lock, std::chrono::seconds(5), [&] { return loadCalls[path] > 0; }));
    }
    unsigned loads(const std::string& path)
    {
        std::lock_guard<std::mutex> lock(mutex);
        return loadCalls[path];
    }
    std::size_t bufferCount()
    {
        std::lock_guard<std::mutex> lock(mutex);
        return buffers.size();
    }
    std::size_t sourceCount()
    {
        std::lock_guard<std::mutex> lock(mutex);
        return sources.size();
    }
    float gain(const std::string& path)
    {
        std::lock_guard<std::mutex> lock(mutex);
        for (auto* source : sources) if (source->buffer->path == path) return source->gain;
        assert(false);
        return -1.0f;
    }
    unsigned plays(const std::string& path)
    {
        std::lock_guard<std::mutex> lock(mutex);
        for (auto* source : sources) if (source->buffer->path == path) return source->playCount;
        return 0;
    }
    float pitch(const std::string& path)
    {
        std::lock_guard<std::mutex> lock(mutex);
        for (auto* source : sources) if (source->buffer->path == path) return source->pitch;
        assert(false);
        return -1.0f;
    }
    float resonance(const std::string& path)
    {
        std::lock_guard<std::mutex> lock(mutex);
        return resonanceMix[path];
    }
    std::vector<std::string> loadedPaths()
    {
        std::lock_guard<std::mutex> lock(mutex);
        std::vector<std::string> result;
        for (const auto& entry : loadCalls) if (entry.second) result.push_back(entry.first);
        return result;
    }
    std::vector<Snapshot> snapshots()
    {
        std::lock_guard<std::mutex> lock(mutex);
        std::vector<Snapshot> result;
        for (const auto* source : sources)
            result.push_back({source->buffer->path, source->spatialized,
                {source->x.load(), source->y.load(), source->z.load()}, source->state, source->gain, source->pitch,
                source->playCount, source->interruptionCount, source->offset});
        return result;
    }
    // Explicit deterministic device clock for sustained-playback regressions.
    // Existing lifecycle tests keep their manual finish()/finishAll() behavior.
    void setPlaybackDuration(float seconds)
    {
        assert(seconds > 0);
        std::lock_guard<std::mutex> lock(mutex);
        for (auto* buffer : buffers) buffer->duration = seconds;
    }
    void advance(float seconds)
    {
        assert(seconds >= 0);
        std::lock_guard<std::mutex> lock(mutex);
        if (paused) return;
        for (auto* source : sources)
        {
            if (source->state != AL_PLAYING) continue;
            source->offset += seconds * source->pitch;
            if (source->offset < source->buffer->getTime()) continue;
            if (source->looping)
                source->offset = std::fmod(source->offset, source->buffer->getTime());
            else source->state = AL_STOPPED;
        }
    }
    void finishAll()
    {
        std::lock_guard<std::mutex> lock(mutex);
        for (auto* source : sources) { source->offset = 30.0f; source->state = AL_STOPPED; }
    }
    bool looping(const std::string& path)
    {
        std::lock_guard<std::mutex> lock(mutex);
        for (auto* source : sources) if (source->buffer->path == path) return source->looping;
        return false;
    }
    void finish(const std::string& path)
    {
        std::lock_guard<std::mutex> lock(mutex);
        for (auto* source : sources) if (source->buffer->path == path)
        { source->offset = 30.0f; source->state = AL_STOPPED; }
    }
    void fail(const std::string& path)
    {
        std::lock_guard<std::mutex> lock(mutex);
        failed.insert(path);
    }
    std::atomic<bool> paused{ false };
private:
    std::mutex mutex;
    std::condition_variable changed;
    std::unordered_set<std::string> blocked;
    std::unordered_set<std::string> failed;
    std::unordered_map<std::string, unsigned> loadCalls;
    std::unordered_map<std::string, float> resonanceMix;
    std::unordered_set<SoundBuffer*> buffers;
    std::unordered_set<AudioSource*> sources;
};
}

struct FixtureTime { float getDeltaTime() const { return 0.1f; } };
struct ptrClass { Ge::SoundManager* soundManager = nullptr; FixtureTime* time = nullptr; };
struct Engine
{
    static const ptrClass* getPtrClassAddr() { return &services; }
    inline static ptrClass services;
};
struct Debug { template<class... Args> static void Warn(Args&&...) {} };
