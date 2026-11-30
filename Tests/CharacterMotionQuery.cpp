#include "BulletCharacterSurfaceQuery.hpp"
#include "EnduranceLocomotion.hpp"
#include <btBulletDynamicsCommon.h>
#include <BulletCollision/CollisionDispatch/btGhostObject.h>
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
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
        void add(btCollisionObject& object, btCollisionShape& shape, btVector3 position,
            Ge::SurfaceKind kind = Ge::SurfaceKind::Generic)
        {
            object.setCollisionShape(&shape); object.setWorldTransform(transform(position));
            world.addCollisionObject(&object); query.onObjectAdded(&object, kind);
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
        f.add(platform, shape, {0, 2, 0}, Ge::SurfaceKind::ProceduralTerrain);
        platform.setCollisionFlags(btCollisionObject::CF_KINEMATIC_OBJECT);
        f.query.beginStep(1.f / 60.f);
        Ge::SurfaceHit first;
        require(f.query.raycast({1, 5, 0}, {1, 0, 0}, first), "Initial platform ray missed");
        require(first.kind == Ge::SurfaceKind::ProceduralTerrain, "Terrain provenance was lost at the physics query");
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
        require(refreshed.kind == Ge::SurfaceKind::ProceduralTerrain, "beginStep erased terrain provenance");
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
        require(refreshed.kind == Ge::SurfaceKind::Generic, "A replacement prop inherited terrain dust provenance");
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

    void filteredGroundSupport()
    {
        // A steep candidate is encountered before the horizontal floor. It
        // must be filtered before updating Bullet's closest-hit fraction.
        const float minimumNormalY = std::cos(glm::radians(58.f));
        btStaticPlaneShape steepShape({.9396926f, .3420201f, 0}, 0);
        btBoxShape floorShape({10, .5f, 10});
        btCollisionObject steep, floor;
        Fixture f;
        f.add(steep, steepShape, {0, 0, 0});
        f.add(floor, floorShape, {0, -.5f, 0});
        f.query.beginStep(1.f / 120.f);
        Ge::SurfaceHit first, supported;
        const glm::vec3 from(0, .7f, 0), to(0, -.2f, 0);
        require(f.query.sweepCapsule(from, to, .22f, 1.7f, first) &&
            first.normal.y < minimumNormalY && first.normal.y > .2f,
            "Ground-filter fixture did not encounter its steep surface first");
        require(f.query.sweepGroundSupport(from, to, .22f, 1.7f, minimumNormalY, supported) &&
            supported.normal.y > .99f && supported.fraction > first.fraction &&
            std::abs(glm::mix(from.y, to.y, supported.fraction)) < .005f,
            "A steep nearest hit masked the walkable floor in the support query");
        EnduranceCharacter::Locomotion adjacent;
        adjacent.reset({.05f, .1f, 0});
        adjacent.step(1.f / 120.f, {}, f.query);
        glm::vec3 correction;
        require(!f.query.recoverCapsule(adjacent.state().position, adjacent.settings.radius,
            adjacent.settings.height, correction) || glm::length(correction) < .002f,
            "A filtered core support snapped the body through the steep wall before its floor");
        f.remove(floor);
        require(!f.query.sweepGroundSupport(from, to, .22f, 1.7f, minimumNormalY, supported),
            "A steep wall alone became a walkable support");
        require(!f.query.sweepGroundSupport(from, to, .22f, 1.7f,
            std::numeric_limits<float>::quiet_NaN(), supported) && supported.anchor.id == 0,
            "A non-finite support normal threshold reached Bullet or retained a stale hit");
        f.remove(steep);
    }

    void widerFeetAndPhysicalSlopeHeight()
    {
        using namespace EnduranceCharacter;
        btBoxShape platformShape({1, .5f, 4});
        btCollisionObject platform;
        Fixture f;
        f.add(platform, platformShape, {0, -.5f, 0});
        f.query.beginStep(1.f / 120.f);
        LocomotionInput input;
        Locomotion rim;
        rim.reset({1.20f, -.05f, 0}, {0, -.1f, 0}, false);
        rim.step(1.f / 120.f, input, f.query);
        require(rim.state().grounded && rim.state().support.anchor.id != 0,
            "The wider foot support did not retain a modest platform-edge overlap");
        glm::vec3 correction;
        require(!f.query.recoverCapsule(rim.state().position, rim.settings.radius,
            rim.settings.height, correction) || glm::length(correction) < .002f,
            "Wider foot support moved the actual body into the platform");
        Locomotion narrowRim;
        narrowRim.settings.groundSupportMargin = 0;
        narrowRim.reset({1.20f, -.05f, 0}, {0, -.1f, 0}, false);
        narrowRim.step(1.f / 120.f, input, f.query);
        require(!narrowRim.state().grounded,
            "Platform-edge fixture did not distinguish the added foot margin from the body capsule");
        Locomotion voidEdge;
        voidEdge.reset({1.35f, -.03f, 0}, {0, -.1f, 0}, false);
        for (int i = 0; i < 30; ++i) voidEdge.step(1.f / 120.f, input, f.query);
        require(!voidEdge.state().grounded && voidEdge.state().position.y < -.3f,
            "The wider foot probe invented support beyond its real overlap");
        f.remove(platform);

        const float cosine = std::cos(glm::radians(30.f));
        const float sine = std::sin(glm::radians(30.f));
        btStaticPlaneShape slopeShape({0, cosine, -sine}, 0);
        btCollisionObject slope;
        f.add(slope, slopeShape, {0, 0, 0});
        f.query.beginStep(1.f / 120.f);
        Locomotion resting;
        resting.reset({0, .2f, 0});
        for (int i = 0; i < 60; ++i) resting.step(1.f / 120.f, input, f.query);
        const auto& state = resting.state();
        const float expected = state.position.z * sine / cosine +
            resting.settings.radius * (1.f / cosine - 1.f) + resting.settings.skin / cosine;
        require(state.grounded && std::abs(state.position.y - expected) < .003f,
            "A successful core support was replaced by the larger probe and lifted the body on a slope");
        f.remove(slope);
    }

    void generousSupportDoesNotGlueJumps()
    {
        using namespace EnduranceCharacter;
        btBoxShape floorShape({100, .5f, 100}), ceilingShape({3, .1f, 3});
        btCollisionObject floor, ceiling;
        Fixture f;
        f.add(floor, floorShape, {0, -.5f, 0});
        f.query.beginStep(1.f / 120.f);
        Locomotion actor;
        LocomotionInput input;
        actor.reset({0, 0, 0});
        actor.step(1.f / 120.f, input, f.query);
        const float takeoff = actor.state().position.y;
        input.jumpPressed = true;
        actor.step(1.f / 120.f, input, f.query);
        input.jumpPressed = false;
        require(!actor.state().grounded && actor.state().velocity.y > 26.f,
            "The generous support query immediately glued an explicit jump to the floor");
        float apex = actor.state().position.y;
        for (int i = 0; i < 420; ++i)
        {
            actor.step(1.f / 120.f, input, f.query);
            apex = (std::max)(apex, actor.state().position.y);
            if (i < 30) require(!actor.state().grounded,
                "The ascending jump reacquired the floor before leaving its probe range");
        }
        require(std::abs(apex - takeoff - 20.f) < .04f && actor.state().grounded,
            "Expanded support changed the twenty-metre jump apex or prevented its landing");

        f.add(ceiling, ceilingShape, {0, 3.1f, 0});
        f.query.beginStep(1.f / 120.f);
        // FindGround would intentionally select the ceiling's top from above;
        // this scenario starts beneath it on the already known floor instead.
        actor.reset({0, .006f, 0}, {}, false); actor.step(1.f / 120.f, input, f.query);
        input.jumpPressed = true; actor.step(1.f / 120.f, input, f.query); input.jumpPressed = false;
        apex = actor.state().position.y;
        for (int i = 0; i < 180; ++i)
        {
            actor.step(1.f / 120.f, input, f.query);
            apex = (std::max)(apex, actor.state().position.y);
        }
        require(apex < 1.305f && apex > 1.20f && actor.state().grounded,
            "The support filter removed the full-body ceiling collision or stuck the landing");
        f.remove(ceiling); f.remove(floor);
    }

    void fastRunOnTriangulatedRipples()
    {
        using namespace EnduranceCharacter;
        btTriangleMesh mesh;
        const auto vertex = [](float x, float z)
        { return btVector3(x, .03f * std::sin(z * 1.57079632679f), z); };
        for (int i = -8; i < 400; ++i)
        {
            const float z = i * .25f;
            const btVector3 a = vertex(-3, z), b = vertex(3, z);
            const btVector3 c = vertex(-3, z + .25f), d = vertex(3, z + .25f);
            mesh.addTriangle(a, c, b); mesh.addTriangle(b, c, d);
        }
        btBvhTriangleMeshShape shape(&mesh, true);
        btCollisionObject terrain;
        Fixture f;
        f.add(terrain, shape, {0, 0, 0}); f.query.beginStep(1.f / 120.f);
        Locomotion actor;
        actor.reset({0, .006f, 0}, {0, 0, 40}, false);
        LocomotionInput input; input.wishMove = {0, 0, 1};
        int airborne = 0, airborneRun = 0, longestAirborne = 0;
        for (int i = 0; i < 240; ++i)
        {
            actor.step(1.f / 120.f, input, f.query);
            if (!actor.state().grounded) { ++airborne; ++airborneRun; }
            else airborneRun = 0;
            longestAirborne = (std::max)(longestAirborne, airborneRun);
        }
        require(actor.state().position.z > 75.f && airborne <= 2 && longestAirborne <= 1,
            "Fast running repeatedly lost support on shallow triangulated terrain ripples");
        f.remove(terrain);
    }
}

int main()
{
    try
    {
        thinWallsAndContactDirections(); recoveryAndFilters();
        movingAnchorsAndAddressReuse(); dynamicSurfaceVelocity();
        filteredGroundSupport(); widerFeetAndPhysicalSlopeHeight();
        generousSupportDoesNotGlueJumps(); fastRunOnTriangulatedRipples();
        std::cout << "Character motion queries: thin walls, feet-space sweeps, recovery, filters, moving anchors, support edges/slopes, jumps, ceilings and fast triangulated terrain passed.\n";
        return 0;
    }
    catch (const std::exception& error)
    {
        std::cerr << "Character motion queries FAILED: " << error.what() << '\n'; return 1;
    }
}
