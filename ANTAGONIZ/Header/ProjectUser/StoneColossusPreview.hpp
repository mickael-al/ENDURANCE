#ifndef ENDURANCE_STONE_COLOSSUS_PREVIEW_HPP
#define ENDURANCE_STONE_COLOSSUS_PREVIEW_HPP
#include "ProceduralColossus.hpp"
#include "ProceduralColossusRig.hpp"
#include <memory>
#include <string>
namespace EnduranceColossus
{
struct PreviewSettings
{
    int width=900, height=800, lod=0;
    float yaw=35.f, pitch=15.f, distance=2.8f; // Orbit distance in bound radii.
    float sunYaw=-40.f, sunElevation=45.f, exposure=0.95f;
    glm::vec3 background{0.055f,0.065f,0.075f}; // Linear RGB.
    bool wireframe=false, normals=false, showGround=true, showBones=false;
};
// Scene-local GPU preview. All calls/destruction run on the owning GL thread.
// Upload all three LODs once; selection and posing never regenerate geometry.
class StoneColossusPreview final
{
public:
    StoneColossusPreview();
    ~StoneColossusPreview();
    StoneColossusPreview(const StoneColossusPreview&)=delete;
    StoneColossusPreview& operator=(const StoneColossusPreview&)=delete;
    bool initialize();
    bool upload(const Colossus& asset);
    bool render(const PreviewSettings&,const Pose&);
    unsigned texture() const noexcept;
    int width() const noexcept;
    int height() const noexcept;
    const std::string& error() const noexcept;
    void release() noexcept;
private:
    struct Impl;
    std::unique_ptr<Impl> m;
};
}
#endif
