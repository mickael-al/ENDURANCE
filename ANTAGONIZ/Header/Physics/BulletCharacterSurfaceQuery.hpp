#pragma once

#include "CharacterMotionQuery.hpp"
#include <memory>

class btCollisionObject;
class btCollisionWorld;

namespace Ge
{
    // Physics-thread-only adapter. Registration/removal notifications are part
    // of the ownership contract, preventing an anchor from following a new
    // collider allocated at a previous collider's address.
    class BulletCharacterSurfaceQuery final : public CharacterSurfaceQuery
    {
    public:
        explicit BulletCharacterSurfaceQuery(btCollisionWorld& world);
        ~BulletCharacterSurfaceQuery() override;
        BulletCharacterSurfaceQuery(const BulletCharacterSurfaceQuery&) = delete;
        BulletCharacterSurfaceQuery& operator=(const BulletCharacterSurfaceQuery&) = delete;
        void onObjectAdded(const btCollisionObject* object, SurfaceKind kind = SurfaceKind::Generic);
        void onObjectRemoved(const btCollisionObject* object);
        void beginStep(float dt);
        // An optional actor collider is excluded in addition to triggers/ghosts.
        void setIgnoredObject(const btCollisionObject* object);
        bool raycast(const glm::vec3& from, const glm::vec3& to, SurfaceHit& hit) override;
        bool sweepCapsule(const glm::vec3& feetFrom, const glm::vec3& feetTo,
            float radius, float totalHeight, SurfaceHit& hit) override;
        bool sweepGroundSupport(const glm::vec3& feetFrom, const glm::vec3& feetTo,
            float radius, float totalHeight, float minimumNormalY, SurfaceHit& hit) override;
        bool recoverCapsule(const glm::vec3& feet, float radius, float totalHeight,
            glm::vec3& correction) override;
        bool resolveAnchor(const SurfaceAnchor& anchor, glm::vec3& point,
            glm::vec3& normal, glm::vec3& velocity) override;
    private:
        struct State;
        std::unique_ptr<State> m_state;
    };
}
