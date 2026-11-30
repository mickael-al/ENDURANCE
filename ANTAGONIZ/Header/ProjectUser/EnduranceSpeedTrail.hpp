#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

struct ptrClass;
namespace EnduranceCharacter { struct SpeedTrailInput; }
namespace Ge { class CameraRelativeModelFrame; }

// A short, world-space character wake. Geometry lives in a fixed GPU buffer;
// the transparency callback exists only while a connected tail can be drawn.
class EnduranceSpeedTrail
{
public:
    struct Settings
    {
        float lifetime = .60f;
        float maxLength = 8.0f;
        float width = .014f;
        float intensity = .5f;
    } settings;
    struct Stats
    {
        std::size_t pointCount = 0;
        bool registered = false;
        std::uint64_t drawCalls = 0;
        std::uint64_t uploads = 0;
        std::uint64_t uploadedBytes = 0;
        std::size_t bufferBytes = 0;
    };

    EnduranceSpeedTrail();
    ~EnduranceSpeedTrail();
    EnduranceSpeedTrail(const EnduranceSpeedTrail&) = delete;
    EnduranceSpeedTrail& operator=(const EnduranceSpeedTrail&) = delete;
    bool initialize(const ptrClass* engine, const Ge::CameraRelativeModelFrame* relativeFrame = nullptr);
    void update(const EnduranceCharacter::SpeedTrailInput& input, float dt);
    // clear drops the tail without reallocating resources; release destroys it.
    void clear();
    void release();
    const std::string& error() const;
    Stats stats() const;

private:
    struct Impl;
    std::unique_ptr<Impl> m;
};
