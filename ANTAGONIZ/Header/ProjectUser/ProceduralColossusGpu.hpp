#ifndef ENDURANCE_PROCEDURAL_COLOSSUS_GPU_HPP
#define ENDURANCE_PROCEDURAL_COLOSSUS_GPU_HPP
#include "ProceduralColossus.hpp"
#include <memory>
#include <string>
namespace EnduranceColossus
{
// One scene-owned density volume; never shares terrain programs or buffers.
// Calls and destruction require the owning OpenGL 4.5 context/thread.
class ColossusGpuGenerator final
{
public:
    ColossusGpuGenerator();
    ~ColossusGpuGenerator();
    ColossusGpuGenerator(const ColossusGpuGenerator&)=delete;
    ColossusGpuGenerator& operator=(const ColossusGpuGenerator&)=delete;
    bool start(const Params&,const std::string& shaderDirectory="../Asset/Shader/Colossus");
    void tick(); // Poll without blocking; at most one bounded dispatch per call.
    void cancel(); // Pending GPU work retires before buffers are reused.
    bool busy() const noexcept;
    bool ready() const noexcept;
    bool takeResult(GpuSurface&); // Moves a complete three-LOD result only.
    float progress() const noexcept;
    const std::string& status() const noexcept;
    const std::string& error() const noexcept;
    void release() noexcept;
private:
    struct Impl;
    std::unique_ptr<Impl> m;
};
}
#endif
