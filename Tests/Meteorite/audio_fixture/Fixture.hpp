#pragma once
#include <glm/glm.hpp>
#include <algorithm>
#include <atomic>
#include <cassert>
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace Ge
{
struct SoundBuffer
{
    std::string path;
    bool mono = true;
    float seam = 0;
    float getTime() const { return 12.0f; }
};
class AudioSource
{
public:
    SoundBuffer* buffer;
    std::string name;
    bool playing = false, paused = false, loop = false, world = true;
    float gain = 0, pitch = 1, rolloff = 1, time = 0;
    glm::vec3 position{0}, velocity{0};
    unsigned starts = 0, stops = 0, seeks = 0;
    AudioSource(SoundBuffer* b, std::string n) : buffer(b), name(std::move(n)) {}
    void stop() { playing = paused = false; ++stops; }
    void pause() { playing = false; paused = true; }
    void play() { playing = true; paused = false; ++starts; }
    bool isPlaying() const { return playing; }
    int SourceState() const { return playing ? 0x1012 : paused ? 0x1013 : 0x1014; }
    void setRelative(bool value) { world = value; }
    void setRolloffFactor(float value) { rolloff = value; }
    void setVelocity(glm::vec3 value) { velocity = value; }
    void setLoop(bool value) { loop = value; }
    void setGain(float value) { gain = value; }
    void setPitch(float value) { pitch = value; }
    void setPosition(glm::vec3 value) { position = value; }
    void setTime(float value) { time = value; ++seeks; }
    float getTime() const { return time; }
    SoundBuffer* getSoundBuffer() const { return buffer; }
    void setSoundBuffer(SoundBuffer* value) { buffer = value; }
};
class SoundManager
{
public:
    std::vector<SoundBuffer*> buffers;
    std::vector<AudioSource*> sources;
    std::thread::id owner = std::this_thread::get_id();
    std::atomic_uint loadCalls{0};
    bool paused = false, fail = false, block = false;
    std::string failFile;
    std::mutex mutex;
    std::condition_variable cv;
    bool entered = false, release = false;
    unsigned releaseCount = 0, sourceCreates = 0;
    SoundBuffer* createBuffer(const char* path, bool mono = false, bool retain = false,
        float seam = 0, float resonance = 0)
    {
        assert(std::this_thread::get_id() != owner);
        assert(mono && !retain && resonance == 0);
        ++loadCalls;
        if (block)
        {
            std::unique_lock<std::mutex> lock(mutex);
            entered = true; cv.notify_all();
            cv.wait(lock, [&]{ return release; });
        }
        if (fail || (!failFile.empty() && std::string(path).find(failFile) != std::string::npos)) return nullptr;
        auto* buffer = new SoundBuffer{path, mono, seam};
        buffers.push_back(buffer);
        return buffer;
    }
    AudioSource* createSource(SoundBuffer* buffer, std::string name, bool music, bool scene)
    {
        assert(std::this_thread::get_id() == owner);
        assert(!music && !scene && buffer);
        auto* source = new AudioSource(buffer, std::move(name));
        sources.push_back(source); ++sourceCreates; return source;
    }
    void releaseSource(AudioSource* source)
    {
        assert(std::this_thread::get_id() == owner);
        const auto it = std::find(sources.begin(), sources.end(), source);
        assert(it != sources.end()); sources.erase(it); delete source;
    }
    void releaseBuffer(SoundBuffer* buffer)
    {
        for (auto* source : sources) assert(source->buffer != buffer);
        const auto it = std::find(buffers.begin(), buffers.end(), buffer);
        assert(it != buffers.end()); buffers.erase(it); delete buffer; ++releaseCount;
    }
    bool isPaused() const { return paused; }
};
}
