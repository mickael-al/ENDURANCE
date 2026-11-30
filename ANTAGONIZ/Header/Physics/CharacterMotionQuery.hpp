#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <utility>
#include <glm/glm.hpp>

namespace Ge
{
    struct SurfaceAnchor
    {
        // Zero means no surface. IDs are never reused during an engine lifetime.
        std::uint64_t id = 0;
        glm::vec3 localPoint{0.0f};
        glm::vec3 localNormal{0.0f, 1.0f, 0.0f};
    };

    // Provenance crosses the physics/render boundary as a value, never a Bullet pointer.
    enum class SurfaceKind : std::uint8_t { Generic, ProceduralTerrain };

    struct SurfaceHit
    {
        float fraction = 1.0f;
        glm::vec3 point{0.0f};
        glm::vec3 normal{0.0f, 1.0f, 0.0f};
        glm::vec3 surfaceVelocity{0.0f};
        glm::mat4 localToWorld{1.0f};
        SurfaceAnchor anchor;
        SurfaceKind kind = SurfaceKind::Generic;
    };

    // Only valid inside the physics-thread task. Values crossing threads are
    // copies of hits/anchors, never Bullet objects or pointers. All coordinates
    // are world metres, Y-up; capsules are upright and positioned by their feet.
    class CharacterSurfaceQuery
    {
    public:
        virtual ~CharacterSurfaceQuery() = default;
        virtual bool raycast(const glm::vec3& from, const glm::vec3& to, SurfaceHit& hit) = 0;
        virtual bool sweepCapsule(const glm::vec3& feetFrom, const glm::vec3& feetTo,
            float radius, float totalHeight, SurfaceHit& hit) = 0;
        // A support probe ignores surfaces too steep to stand on. Adapters
        // should filter candidates before choosing the closest hit so a wall
        // cannot hide a walkable floor behind it. The fallback supports simple
        // analytic queries with a single candidate. A height of 2 * radius is
        // a sphere at the feet, without enlarging the actor's collision body.
        virtual bool sweepGroundSupport(const glm::vec3& feetFrom, const glm::vec3& feetTo,
            float radius, float totalHeight, float minimumNormalY, SurfaceHit& hit)
        {
            if (sweepCapsule(feetFrom, feetTo, radius, totalHeight, hit) &&
                hit.normal.y >= minimumNormalY) return true;
            hit = SurfaceHit{};
            return false;
        }
        // Returns true when correction is nonzero. A clear capsule returns false
        // and zero correction; the caller may recover before sweeping motion.
        virtual bool recoverCapsule(const glm::vec3& feet, float radius,
            float totalHeight, glm::vec3& correction) = 0;
        // Returns false after removal/replacement, including reused addresses.
        virtual bool resolveAnchor(const SurfaceAnchor& anchor, glm::vec3& point,
            glm::vec3& normal, glm::vec3& velocity) = 0;
    };

    struct CharacterPhysicsTask
    {
        using Callback = std::function<void(float, CharacterSurfaceQuery&)>;
        explicit CharacterPhysicsTask(Callback value) : callback(std::move(value)) {}
        std::atomic<bool> active{true};
        const Callback callback;
    };
    using CharacterTaskToken = std::shared_ptr<CharacterPhysicsTask>;
}
