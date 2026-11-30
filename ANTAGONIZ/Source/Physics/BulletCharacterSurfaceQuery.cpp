#include "BulletCharacterSurfaceQuery.hpp"

#include <btBulletDynamicsCommon.h>
#include <LinearMath/btTransformUtil.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <unordered_map>

namespace
{
    std::atomic<std::uint64_t> nextSurfaceId{1};

    bool finite(float value)
    {
        std::uint32_t bits = 0;
        std::memcpy(&bits, &value, sizeof(bits));
        return (bits & 0x7f800000u) != 0x7f800000u;
    }
    bool finite(const glm::vec3& v) { return finite(v.x) && finite(v.y) && finite(v.z); }
    btVector3 bt(const glm::vec3& v) { return {v.x, v.y, v.z}; }
    glm::vec3 glmVector(const btVector3& v) { return {v.x(), v.y(), v.z()}; }
    glm::vec3 unit(const btVector3& v)
    {
        const float length2 = v.length2();
        return finite(length2) && length2 > 1.e-12f
            ? glmVector(v) / std::sqrt(length2) : glm::vec3(0, 1, 0);
    }
    glm::mat4 glmTransform(const btTransform& transform)
    {
        glm::mat4 result(1.f);
        const auto& basis = transform.getBasis();
        for (unsigned column = 0; column < 3; ++column)
            for (unsigned row = 0; row < 3; ++row)
                result[column][row] = basis[row][column];
        result[3] = glm::vec4(glmVector(transform.getOrigin()), 1.f);
        return result;
    }
    bool solid(const btCollisionObject* object, const btCollisionObject* ignored)
    {
        return object != nullptr && object != ignored && object->hasContactResponse() &&
            object->getInternalType() != btCollisionObject::CO_GHOST_OBJECT;
    }
    bool capsuleDimensions(float radius, float totalHeight)
    {
        return finite(radius) && finite(totalHeight) && radius > 0.f &&
            totalHeight >= 2.f * radius;
    }
    btTransform capsuleTransform(const glm::vec3& feet, float totalHeight)
    {
        btTransform transform = btTransform::getIdentity();
        transform.setOrigin(bt(feet + glm::vec3(0, .5f * totalHeight, 0)));
        return transform;
    }

    struct SolidRay final : btCollisionWorld::ClosestRayResultCallback
    {
        SolidRay(const btVector3& from, const btVector3& to, const btCollisionObject* skip)
            : ClosestRayResultCallback(from, to), ignored(skip) {}
        bool needsCollision(btBroadphaseProxy* proxy) const override
        {
            return ClosestRayResultCallback::needsCollision(proxy) &&
                solid(static_cast<const btCollisionObject*>(proxy->m_clientObject), ignored);
        }
        const btCollisionObject* ignored;
    };

    struct SolidSweep final : btCollisionWorld::ClosestConvexResultCallback
    {
        SolidSweep(const btVector3& from, const btVector3& to, const btCollisionObject* skip,
            float supportNormalY = -1.f)
            : ClosestConvexResultCallback(from, to), ignored(skip), displacement(to - from),
              minimumNormalY(supportNormalY) {}
        bool needsCollision(btBroadphaseProxy* proxy) const override
        {
            return ClosestConvexResultCallback::needsCollision(proxy) &&
                solid(static_cast<const btCollisionObject*>(proxy->m_clientObject), ignored);
        }
        btScalar addSingleResult(btCollisionWorld::LocalConvexResult& result, bool normalInWorld) override
        {
            const btVector3 normal = normalInWorld ? result.m_hitNormalLocal :
                result.m_hitCollisionObject->getWorldTransform().getBasis() * result.m_hitNormalLocal;
            // Starting on a floor/wall must allow motion parallel to or away
            // from it. Penetration recovery is a separate query.
            if (normal.dot(displacement) >= -1.e-7f) return m_closestHitFraction;
            if (minimumNormalY >= 0.f && normal.y() < minimumNormalY) return m_closestHitFraction;
            return ClosestConvexResultCallback::addSingleResult(result, normalInWorld);
        }
        const btCollisionObject* ignored;
        btVector3 displacement;
        float minimumNormalY;
    };

    struct CapsuleContacts final : btCollisionWorld::ContactResultCallback
    {
        CapsuleContacts(const btCollisionObject* probeObject, const btCollisionObject* skip)
            : probe(probeObject), ignored(skip) {}
        bool needsCollision(btBroadphaseProxy* proxy) const override
        {
            return ContactResultCallback::needsCollision(proxy) &&
                solid(static_cast<const btCollisionObject*>(proxy->m_clientObject), ignored);
        }
        btScalar addSingleResult(btManifoldPoint& point,
            const btCollisionObjectWrapper* a, int, int,
            const btCollisionObjectWrapper* b, int, int) override
        {
            if (point.getDistance() >= -1.e-4f) return 0.f;
            const bool probeIsA = a->getCollisionObject() == probe;
            const btCollisionObject* other = probeIsA ? b->getCollisionObject() : a->getCollisionObject();
            if (!solid(other, ignored)) return 0.f;
            const btVector3 normal = probeIsA ? point.m_normalWorldOnB : -point.m_normalWorldOnB;
            const btScalar missing = -point.getDistance() + btScalar(1.e-4f) - normal.dot(correction);
            if (missing > 0.f) correction += normal * missing;
            return 0.f;
        }
        const btCollisionObject* probe;
        const btCollisionObject* ignored;
        btVector3 correction{0, 0, 0};
    };
}

namespace Ge
{
    struct BulletCharacterSurfaceQuery::State
    {
        struct Entry
        {
            std::uint64_t id = 0, epoch = 0;
            int worldIndex = -1;
            SurfaceKind kind = SurfaceKind::Generic;
            btTransform previous = btTransform::getIdentity();
            btVector3 linear{0, 0, 0}, angular{0, 0, 0};
        };
        explicit State(btCollisionWorld& value) : world(value) {}
        btCollisionWorld& world;
        const btCollisionObject* ignored = nullptr;
        std::uint64_t epoch = 0;
        std::unordered_map<const btCollisionObject*, Entry> objects;
        std::unordered_map<std::uint64_t, const btCollisionObject*> ids;

        Entry& add(const btCollisionObject* object)
        {
            auto inserted = objects.emplace(object, Entry{});
            Entry& entry = inserted.first->second;
            if (inserted.second)
            {
                entry.id = nextSurfaceId.fetch_add(1, std::memory_order_relaxed);
                entry.previous = object->getWorldTransform();
                ids.emplace(entry.id, object);
            }
            entry.worldIndex = object->getWorldArrayIndex();
            return entry;
        }
        void remove(const btCollisionObject* object)
        {
            const auto found = objects.find(object);
            if (found == objects.end()) return;
            ids.erase(found->second.id);
            objects.erase(found);
        }
        bool alive(const btCollisionObject* object, const Entry& entry) const
        {
            // Check the world's owning array BEFORE dereferencing the pointer.
            // It also protects accidental resolution between removal and sync.
            const auto& array = world.getCollisionObjectArray();
            return entry.worldIndex >= 0 && entry.worldIndex < array.size() && array[entry.worldIndex] == object;
        }
        glm::vec3 velocity(const btCollisionObject* object, const Entry& entry, const btVector3& point) const
        {
            const btRigidBody* body = btRigidBody::upcast(object);
            if (body != nullptr && !body->isStaticOrKinematicObject())
                return glmVector(body->getVelocityInLocalPoint(point - body->getCenterOfMassPosition()));
            return glmVector(entry.linear + entry.angular.cross(point - object->getWorldTransform().getOrigin()));
        }
        void fill(const btCollisionObject* object, float fraction, const btVector3& point,
            const btVector3& normal, SurfaceHit& hit)
        {
            Entry& entry = add(object);
            const btTransform& transform = object->getWorldTransform();
            hit.fraction = std::clamp(fraction, 0.f, 1.f);
            hit.point = glmVector(point);
            hit.normal = unit(normal);
            hit.surfaceVelocity = velocity(object, entry, point);
            hit.localToWorld = glmTransform(transform);
            hit.anchor.id = entry.id;
            hit.kind = entry.kind;
            hit.anchor.localPoint = glmVector(transform.inverse() * point);
            hit.anchor.localNormal = glmVector(transform.getBasis().transpose() * bt(hit.normal));
        }
    };

    BulletCharacterSurfaceQuery::BulletCharacterSurfaceQuery(btCollisionWorld& world)
        : m_state(std::make_unique<State>(world)) { beginStep(0.f); }
    BulletCharacterSurfaceQuery::~BulletCharacterSurfaceQuery() = default;

    void BulletCharacterSurfaceQuery::onObjectAdded(const btCollisionObject* object, SurfaceKind kind)
    {
        if (object == nullptr) return;
        m_state->remove(object);
        m_state->add(object).kind = kind;
    }
    void BulletCharacterSurfaceQuery::onObjectRemoved(const btCollisionObject* object)
    {
        m_state->remove(object);
        if (m_state->ignored == object) m_state->ignored = nullptr;
    }
    void BulletCharacterSurfaceQuery::setIgnoredObject(const btCollisionObject* object) { m_state->ignored = object; }

    void BulletCharacterSurfaceQuery::beginStep(float dt)
    {
        auto& state = *m_state;
        ++state.epoch;
        const bool hasTime = finite(dt) && dt > 1.e-7f;
        auto& objects = state.world.getCollisionObjectArray();
        for (int index = 0; index < objects.size(); ++index)
        {
            const btCollisionObject* object = objects[index];
            auto& entry = state.add(object);
            entry.worldIndex = index;
            entry.epoch = state.epoch;
            const auto& transform = object->getWorldTransform();
            const bool changed = !(transform == entry.previous);
            if (hasTime && changed)
                btTransformUtil::calculateVelocity(entry.previous, transform, dt, entry.linear, entry.angular);
            else
                entry.linear = entry.angular = btVector3(0, 0, 0);
            if (changed) state.world.updateSingleAabb(const_cast<btCollisionObject*>(object));
            entry.previous = transform;
        }
        for (auto it = state.objects.begin(); it != state.objects.end();)
        {
            if (it->second.epoch == state.epoch) { ++it; continue; }
            state.ids.erase(it->second.id);
            it = state.objects.erase(it);
        }
    }

    bool BulletCharacterSurfaceQuery::raycast(const glm::vec3& from, const glm::vec3& to, SurfaceHit& hit)
    {
        hit = SurfaceHit{};
        if (!finite(from) || !finite(to) || glm::dot(to - from, to - from) < 1.e-14f) return false;
        SolidRay callback(bt(from), bt(to), m_state->ignored);
        m_state->world.rayTest(bt(from), bt(to), callback);
        if (!callback.hasHit()) return false;
        m_state->fill(callback.m_collisionObject, callback.m_closestHitFraction,
            callback.m_hitPointWorld, callback.m_hitNormalWorld, hit);
        return true;
    }

    bool BulletCharacterSurfaceQuery::sweepCapsule(const glm::vec3& feetFrom, const glm::vec3& feetTo,
        float radius, float totalHeight, SurfaceHit& hit)
    {
        hit = SurfaceHit{};
        if (!finite(feetFrom) || !finite(feetTo) || !capsuleDimensions(radius, totalHeight) ||
            glm::dot(feetTo - feetFrom, feetTo - feetFrom) < 1.e-14f) return false;
        btCapsuleShape shape(radius, totalHeight - 2.f * radius);
        const auto from = capsuleTransform(feetFrom, totalHeight), to = capsuleTransform(feetTo, totalHeight);
        SolidSweep callback(from.getOrigin(), to.getOrigin(), m_state->ignored);
        m_state->world.convexSweepTest(&shape, from, to, callback, 0.f);
        if (!callback.hasHit()) return false;
        m_state->fill(callback.m_hitCollisionObject, callback.m_closestHitFraction,
            callback.m_hitPointWorld, callback.m_hitNormalWorld, hit);
        return true;
    }

    bool BulletCharacterSurfaceQuery::sweepGroundSupport(const glm::vec3& feetFrom, const glm::vec3& feetTo,
        float radius, float totalHeight, float minimumNormalY, SurfaceHit& hit)
    {
        hit = SurfaceHit{};
        if (!finite(feetFrom) || !finite(feetTo) || !capsuleDimensions(radius, totalHeight) ||
            !finite(minimumNormalY) || minimumNormalY < 0.f || minimumNormalY > 1.f ||
            glm::dot(feetTo - feetFrom, feetTo - feetFrom) < 1.e-14f) return false;
        btCapsuleShape shape(radius, totalHeight - 2.f * radius);
        const auto from = capsuleTransform(feetFrom, totalHeight), to = capsuleTransform(feetTo, totalHeight);
        SolidSweep callback(from.getOrigin(), to.getOrigin(), m_state->ignored, minimumNormalY);
        m_state->world.convexSweepTest(&shape, from, to, callback, 0.f);
        if (!callback.hasHit()) return false;
        m_state->fill(callback.m_hitCollisionObject, callback.m_closestHitFraction,
            callback.m_hitPointWorld, callback.m_hitNormalWorld, hit);
        return true;
    }

    bool BulletCharacterSurfaceQuery::recoverCapsule(const glm::vec3& feet, float radius,
        float totalHeight, glm::vec3& correction)
    {
        correction = glm::vec3(0.f);
        if (!finite(feet) || !capsuleDimensions(radius, totalHeight)) return false;
        btCapsuleShape shape(radius, totalHeight - 2.f * radius);
        btCollisionObject probe;
        probe.setCollisionShape(&shape);
        for (unsigned iteration = 0; iteration < 4; ++iteration)
        {
            probe.setWorldTransform(capsuleTransform(feet + correction, totalHeight));
            CapsuleContacts callback(&probe, m_state->ignored);
            m_state->world.contactTest(&probe, callback);
            const glm::vec3 step = glmVector(callback.correction);
            if (!finite(step) || glm::dot(step, step) < 1.e-12f) break;
            correction += step;
            // A pathological spawn inside solid geometry cannot spend an
            // unbounded time in recovery or produce an arbitrary teleport.
            const float length = glm::length(correction);
            if (length > totalHeight) { correction *= totalHeight / length; break; }
        }
        return glm::dot(correction, correction) > 1.e-12f;
    }

    bool BulletCharacterSurfaceQuery::resolveAnchor(const SurfaceAnchor& anchor, glm::vec3& point,
        glm::vec3& normal, glm::vec3& velocity)
    {
        point = velocity = glm::vec3(0.f);
        normal = glm::vec3(0, 1, 0);
        if (anchor.id == 0 || !finite(anchor.localPoint) || !finite(anchor.localNormal)) return false;
        const auto found = m_state->ids.find(anchor.id);
        if (found == m_state->ids.end()) return false;
        const auto entry = m_state->objects.find(found->second);
        if (entry == m_state->objects.end() || !m_state->alive(found->second, entry->second)) return false;
        const btCollisionObject* object = found->second;
        if (!solid(object, m_state->ignored)) return false;
        const auto& transform = object->getWorldTransform();
        const btVector3 worldPoint = transform * bt(anchor.localPoint);
        point = glmVector(worldPoint);
        normal = unit(transform.getBasis() * bt(anchor.localNormal));
        velocity = m_state->velocity(object, entry->second, worldPoint);
        return finite(point) && finite(normal) && finite(velocity);
    }
}
