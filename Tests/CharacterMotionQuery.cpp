#include "BulletCharacterSurfaceQuery.hpp"
#include <btBulletDynamicsCommon.h>
#include <BulletCollision/CollisionDispatch/btGhostObject.h>
#include <glm/gtc/matrix_transform.hpp>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace
{
    void require(bool condition, const char* message)
    {
        if (!condition) throw std::runtime_error(message);
    }
    bool close(glm::vec3 a, glm::vec3 b, float tolerance = .003f)
    {
        return glm::length(a - b) <= tolerance;
    }
    btTransform transform(btVector3 position)
    {
        btTransform value = btTransform::getIdentity(); value.setOrigin(position); return value;
    }
    struct Fixture
    {
        btDefaultCollisionConfiguration configuration;
        btCollisionDispatcher dispatcher{&configuration};
        btDbvtBroadphase broadphase;
        btSequentialImpulseConstraintSolver solver;
        btDiscreteDynamicsWorld world{&dispatcher, &broadphase, &solver, &configuration};
        Ge::BulletCharacterSurfaceQuery query{world};
        Fixture() { world.setGravity({0, 0, 0}); }
        ~Fixture()
        {
            while (world.getNumCollisionObjects())
                world.removeCollisionObject(world.getCollisionObjectArray()[world.getNumCollisionObjects() - 1]);
        }
        void add(btCollisionObject& object, btCollisionShape& shape, btVector3 position)
        {
            object.setCollisionShape(&shape); object.setWorldTransform(transform(position));
            world.addCollisionObject(&object); query.onObjectAdded(&object);
        }
        void remove(btCollisionObject& object)
        {
            query.onObjectRemoved(&object); world.removeCollisionObject(&object);
        }
    };

    void thinWallsAndContactDirections()
    {
        btBoxShape wallShape({.005f, 5.f, 100.f}), floorShape({1000.f, .5f, 1000.f});
        btCollisionObject wall, floor;
        Fixture f;
        f.add(wall, wallShape, {5.f, 2.f, 0.f});
        f.add(floor, floorShape, {0.f, -.5f, 0.f});
        f.query.beginStep(1.f / 60.f);
        Ge::SurfaceHit hit;
        const glm::vec3 start(-50, 0, -20), end(100, 0, 40);
        require(f.query.sweepCapsule(start, end, .3f, 1.7f, hit),
            "A high-speed oblique capsule passed through a one-centimeter wall");
        const glm::vec3 feet = glm::mix(start, end, hit.fraction);
        require(feet.x < 4.71f && feet.x > 4.65f && hit.normal.x < -.99f,
            "Capsule sweep fraction/normal is not the earliest thin-wall impact");
        require(hit.anchor.id != 0 && hit.fraction > 0.f && hit.fraction < 1.f,
            "Sweep omitted the stable collider identity");
        require(!f.query.sweepCapsule({0, 0, 0}, {0, 0, 20}, .3f, 1.7f, hit),
            "A touching floor blocked tangential movement");
        require(f.query.sweepCapsule({0, 1, 0}, {0, -10, 0}, .3f, 1.7f, hit) && hit.normal.y > .99f,
            "The same floor did not stop downward movement");
        require(std::abs(glm::mix(1.f, -10.f, hit.fraction)) < .005f,
            "Capsule endpoints were interpreted as centers instead of feet");
        require(f.query.sweepCapsule({0, .86f, 0}, {10, .86f, 0}, .14f, .28f, hit) &&
            hit.normal.x < -.99f && hit.fraction > .48f && hit.fraction < .49f,
            "The zero-cylinder capsule used for camera collision is not a sphere");
        f.remove(wall); f.remove(floor);
    }

    void recoveryAndFilters()
    {
        btBoxShape box({.1f, 3.f, 3.f}), triggerShape({1, 1, 1});
        btCollisionObject wall, trigger, ignored;
        btGhostObject ghost;
        Fixture f;
        f.add(wall, box, {2, 1, 0});
        f.add(trigger, triggerShape, {0, 1, 0});
        trigger.setCollisionFlags(trigger.getCollisionFlags() | btCollisionObject::CF_NO_CONTACT_RESPONSE);
        f.add(ghost, triggerShape, {-3, 1, 0});
        f.add(ignored, triggerShape, {-6, 1, 0});
        f.query.setIgnoredObject(&ignored);
        f.query.beginStep(1.f / 60.f);
        Ge::SurfaceHit hit;
        require(f.query.raycast({-10, 1, 0}, {10, 1, 0}, hit) && hit.point.x > 1.89f,
            "Ray picked the actor, ghost or trigger instead of a solid surface");
        glm::vec3 correction;
        require(!f.query.recoverCapsule({-6, 0, 0}, .3f, 1.7f, correction) && correction == glm::vec3(0),
            "The ignored actor collider participated in penetration recovery");
        require(f.query.recoverCapsule({1.85f, 0, 0}, .3f, 1.7f, correction) && correction.x < -.24f,
            "Capsule overlap recovery did not exit the wall toward its nearest face");
        glm::vec3 second;
        require(!f.query.recoverCapsule(glm::vec3(1.85f, 0, 0) + correction, .3f, 1.7f, second),
            "Overlap recovery left the capsule penetrating after its bounded iterations");
        require(!f.query.sweepCapsule({0, 0, 0}, {1, 0, 0}, -1.f, 1.7f, hit),
            "An invalid capsule radius reached Bullet");
        require(!f.query.raycast({0, 0, 0}, {std::numeric_limits<float>::infinity(), 0, 0}, hit),
            "A non-finite query reached Bullet");
        f.remove(ignored); f.remove(ghost); f.remove(trigger); f.remove(wall);
    }

    void movingAnchorsAndAddressReuse()
    {
        btBoxShape shape({2, .25f, 2});
        btCollisionObject platform;
        Fixture f;
        f.add(platform, shape, {0, 2, 0});
        platform.setCollisionFlags(btCollisionObject::CF_KINEMATIC_OBJECT);
        f.query.beginStep(1.f / 60.f);
        Ge::SurfaceHit first;
        require(f.query.raycast({1, 5, 0}, {1, 0, 0}, first), "Initial platform ray missed");
        const auto savedAnchor = first.anchor;
        btTransform moved = transform({3, 2, 0});
        moved.setRotation(btQuaternion({0, 1, 0}, SIMD_HALF_PI));
        platform.setWorldTransform(moved);
        f.query.beginStep(.5f);
        glm::vec3 point, normal, velocity;
        require(f.query.resolveAnchor(savedAnchor, point, normal, velocity), "Moving platform invalidated its anchor");
        require(close(point, {3, 2.25f, -1}) && close(normal, {0, 1, 0}),
            "Anchor failed to follow platform translation and rotation");
        require(close(velocity, {6.f - SIMD_PI, 0, 0}, .01f),
            "Kinematic contact velocity omitted its angular contribution");
        Ge::SurfaceHit refreshed;
        require(f.query.raycast({3, 6, -1}, {3, 0, -1}, refreshed) && refreshed.anchor.id == savedAnchor.id,
            "Moved-body AABB was stale or its identity changed");
        require(close(glm::vec3(refreshed.localToWorld * glm::vec4(savedAnchor.localPoint, 1)), point),
            "Surface transform and anchor use different coordinate spaces");
        f.remove(platform);
        require(!f.query.resolveAnchor(savedAnchor, point, normal, velocity), "Removed collider anchor remained valid");
        // Reinsert the very same object address: stable IDs describe lifetime,
        // not pointer value. Streamed terrain reuses allocations this way.
        f.add(platform, shape, {3, 2, 0});
        f.query.beginStep(1.f / 60.f);
        require(f.query.raycast({3, 6, 0}, {3, 0, 0}, refreshed) && refreshed.anchor.id != savedAnchor.id,
            "A reused collider address inherited an old surface identity");
        require(!f.query.resolveAnchor(savedAnchor, point, normal, velocity),
            "Old terrain/platform anchor attached to its replacement");
        f.remove(platform);
    }

    void dynamicSurfaceVelocity()
    {
        btBoxShape shape({2, .25f, 2});
        btVector3 inertia; shape.calculateLocalInertia(1.f, inertia);
        btDefaultMotionState motion(transform({0, 2, 0}));
        btRigidBody::btRigidBodyConstructionInfo info(1.f, &motion, &shape, inertia);
        btRigidBody body(info);
        Fixture f;
        f.world.addRigidBody(&body); f.query.onObjectAdded(&body);
        body.setLinearVelocity({2, 0, 0}); body.setAngularVelocity({0, 1, 0});
        f.query.beginStep(1.f / 60.f);
        Ge::SurfaceHit hit;
        require(f.query.raycast({1, 5, 0}, {1, 0, 0}, hit) && close(hit.surfaceVelocity, {2, 0, -1}),
            "Dynamic body's point velocity did not include angular velocity");
        f.query.onObjectRemoved(&body); f.world.removeRigidBody(&body);
    }
}

int main()
{
    try
    {
        thinWallsAndContactDirections(); recoveryAndFilters();
        movingAnchorsAndAddressReuse(); dynamicSurfaceVelocity();
        std::cout << "Character motion queries: thin walls, feet-space sweeps, recovery, filters, moving anchors and lifetime passed.\n";
        return 0;
    }
    catch (const std::exception& error)
    {
        std::cerr << "Character motion queries FAILED: " << error.what() << '\n'; return 1;
    }
}
