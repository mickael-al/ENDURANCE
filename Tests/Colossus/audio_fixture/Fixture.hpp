#pragma once
#include <glm/glm.hpp>
#include <array>
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include <cassert>
#include <algorithm>
namespace Ge
{
struct SoundBuffer
{
    std::string path;
    bool mono;
    float seam;
};
class AudioSource
{
public:
    SoundBuffer* buffer;
    bool playing = false, loop = false, world = true;
    float gain = 0, pitch = 1, rolloff = 1;
    glm::vec3 position{0}, velocity{0};
    unsigned starts = 0;
    explicit AudioSource(SoundBuffer* b) : buffer(b) {}
    void stop() { playing = false; }
    void play() { playing = true; ++starts; }
    bool isPlaying() const { return playing; }
    void setRelative(bool value) { world = value; }
    void setRolloffFactor(float value) { rolloff = value; }
    void setVelocity(glm::vec3 value) { velocity = value; }
    void setLoop(bool value) { loop = value; }
    void setGain(float value) { gain = value; }
    void setPitch(float value) { pitch = value; }
    void setPosition(glm::vec3 value) { position = value; }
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
    std::mutex mutex;
    std::condition_variable cv;
    bool entered = false, release = false;
    unsigned releaseCount = 0;
    SoundBuffer* createBuffer(const char* path, bool mono, bool retain, float seam)
    {
        assert(std::this_thread::get_id() != owner);
        assert(mono && !retain);
        ++loadCalls;
        if (block)
        {
            std::unique_lock<std::mutex> lock(mutex);
            entered = true; cv.notify_all();
            cv.wait(lock, [&]{ return release; });
        }
        if (fail) return nullptr;
        auto* buffer = new SoundBuffer{path, mono, seam};
        buffers.push_back(buffer);
        return buffer;
    }
    AudioSource* createSource(SoundBuffer* buffer, const char*, bool music, bool scene)
    {
        assert(std::this_thread::get_id() == owner);
        assert(!music && !scene);
        auto* source = new AudioSource(buffer);
        sources.push_back(source); return source;
    }
    void releaseSource(AudioSource* source)
    {
        sources.erase(std::find(sources.begin(), sources.end(), source)); delete source;
    }
    void releaseBuffer(SoundBuffer* buffer)
    {
        for (auto* source : sources) assert(source->buffer != buffer);
        buffers.erase(std::find(buffers.begin(), buffers.end(), buffer)); delete buffer; ++releaseCount;
    }
    bool isPaused() const { return paused; }
};
}
