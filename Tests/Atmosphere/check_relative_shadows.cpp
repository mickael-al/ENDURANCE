// Run actual light construction, matrix publication and packed relative queries.
// GL storage and camera services are supplied by check_shadow_bounds.py.
#include "glcore.hpp"
#include "LightManager.hpp"
#include "DirectionalLight.hpp"
#include "PointLight.hpp"
#include "SpotLight.hpp"
#include "Camera.hpp"
#include "Engine.hpp"
#include "GraphicsDataMisc.hpp"
#include <glm/gtc/matrix_transform.hpp>
#include <array>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

using namespace Ge;

namespace Ge
{
class RenderingEngine
{
public:
    static void initialize(LightManager& lights, GraphicsDataMisc& graphics) { lights.initialize(&graphics); }
    static void release(LightManager& lights) { lights.release(); }
};
}

static void require(bool condition, const char* message)
{ if (!condition) throw std::runtime_error(message); }

static float difference(const glm::mat4& a, const glm::mat4& b)
{
    float error = 0;
    for (unsigned column = 0; column < 4; ++column)
        for (unsigned row = 0; row < 4; ++row)
            error = (std::max)(error, std::abs(a[column][row] - b[column][row]));
    return error;
}

struct Scene
{
    LightManager lights;
    Camera camera;
    GraphicsDataMisc graphics;
    Scene()
    {
        graphics.current_camera = &camera;
        Engine::getPtrClassAddr()->lightManager = &lights;
        RenderingEngine::initialize(lights, graphics);
    }
    ~Scene()
    {
        RenderingEngine::release(lights);
        Engine::getPtrClassAddr()->lightManager = nullptr;
    }
};

// An optional capture mode allows byte-for-byte comparison with a prior Lights.cpp
// implementation without requiring that old implementation to publish snapshots.
static void captureLegacy()
{
    Scene scene;
    auto* sun = scene.lights.createDirectionalLight({-35, 37, 0}, {1, 1, 1});
    auto* point = scene.lights.createPointLight({0, 0, 0}, {1, 1, 1});
    auto* spot = scene.lights.createSpotLight({0, 0, 0}, {1, 1, 1}, {13, 79, 0}, 60);
    sun->setshadow(true); point->setshadow(true); spot->setshadow(true);
    for (const auto world : {glm::vec3(0), glm::vec3(100000, 32000, -91000), glm::vec3(1000000, -250000, 750000)})
    for (const auto angles : {glm::vec3(0), glm::vec3(27, -31, 0)})
    {
        scene.camera.position = world; scene.camera.angles = angles;
        scene.camera.notify(scene.lights);
        point->setPosition(world); spot->setPosition(world);
        for (auto* light : scene.lights.getLights())
            for (const auto& matrix : light->getShadowMatrix())
            {
                std::cout.write(reinterpret_cast<const char*>(&matrix.projview), sizeof(glm::mat4));
                std::cout.write(reinterpret_cast<const char*>(&matrix.pos), sizeof(glm::vec3));
                std::cout.write(reinterpret_cast<const char*>(&matrix.splitDepth), sizeof(float));
            }
    }
}

static void snapshotsAndFarOrigins()
{
    Scene scene;
    auto& lights = scene.lights;
    glm::mat4 output(17.0f);
    require(lights.shadowMatrixCount() == 0 && !lights.getRelativeShadowMatrix(0, {}, output),
        "Empty shadow storage exposed a matrix");
    require(output == glm::mat4(17.0f), "Invalid query changed the output");
    auto* sun = lights.createDirectionalLight({0, 0, 0}, {1, 1, 1});
    auto* point = lights.createPointLight({0, 0, 0}, {1, 1, 1});
    auto* spot = lights.createSpotLight({0, 0, 0}, {1, 1, 1}, {13, 79, 0}, 60);
    sun->setshadow(true); point->setshadow(true); spot->setshadow(true);
    require(lights.shadowMatrixCount() == 11, "Packed directional/point/spot layer count incorrect");

    std::array<glm::mat4, 11> reference;
    for (unsigned layer = 0; layer < reference.size(); ++layer)
        require(lights.getRelativeShadowMatrix(layer, {}, reference[layer]), "Initial snapshot not published");
    const unsigned shadowBuffer = scene.graphics.str_ssbo.str_shadow;
    const auto writes = FixtureGL::writes[shadowBuffer];
    for (unsigned query = 0; query < 128; ++query)
        require(lights.getRelativeShadowMatrix(query % 11, {1000000.001, -250000.003, 750000.007}, output),
            "Read-only relative query failed");
    require(FixtureGL::writes[shadowBuffer] == writes, "Relative queries uploaded legacy shadow storage");

    float maxError = 0;
    for (double distance : {100000.0, 1000000.0, -1000000.0})
    {
        // Moving along this directional light's axis leaves its snapped XY grid
        // unchanged. The local light projection must match its near-origin one.
        scene.camera.position = {0, 0, float(distance)};
        scene.camera.notify(lights);
        for (unsigned layer = 0; layer < 4; ++layer)
        {
            require(lights.getRelativeShadowMatrix(layer, {0, 0, distance}, output), "Directional snapshot missing");
            maxError = (std::max)(maxError, difference(output, reference[layer]));
            require(difference(output, reference[layer]) < 2e-6f, "Directional cancellation lost precision at 100/1000 km");
        }

        const glm::vec3 position(float(distance), float(-distance / 4), float(distance * .75));
        point->setPosition(position); spot->setPosition(position);
        const glm::dvec3 origin = glm::dvec3(position) + glm::dvec3(.001, -.003, .007);
        for (unsigned layer = 4; layer < 11; ++layer)
        {
            require(lights.getRelativeShadowMatrix(layer, origin, output), "Local light snapshot missing");
            // Reference is formed entirely near zero: a millimetre offset must
            // remain visible even where the float world ULP is centimetres.
            const auto expected = reference[layer] * glm::translate(glm::mat4(1), glm::vec3(.001f, -.003f, .007f));
            maxError = (std::max)(maxError, difference(output, expected));
            require(difference(output, expected) < 2e-6f, "Point/spot cancellation lost millimetre offsets at 100/1000 km");
        }
    }

    // At origin zero, directional and spot snapshots are the exact matrices
    // sent to legacy shaders, with no change to their SSBO representation.
    for (unsigned layer : {0u, 1u, 2u, 3u, 10u})
    {
        require(lights.getRelativeShadowMatrix(layer, {}, output), "Zero-origin snapshot missing");
        glm::mat4 legacy;
        require(lights.getShadowMatrix(layer, legacy) && output == legacy, "Legacy directional/spot value changed");
        ShadowMatrix uploaded;
        std::memcpy(&uploaded, FixtureGL::buffers.at(shadowBuffer).data() + layer * sizeof(ShadowMatrix), sizeof(uploaded));
        require(uploaded.projview == legacy, "Legacy CPU and GPU shadow matrices differ");
    }

    // Reindexing must not leave the former light's matrix in a reused layer.
    point->setActive(false);
    require(lights.shadowMatrixCount() == 5 && spot->getShadowIndex() == 4, "Disabled light retained shadow layers");
    glm::mat4 expected;
    lights.getShadowMatrix(4, expected);
    require(lights.getRelativeShadowMatrix(4, {}, output) && output == expected, "Reindexed spotlight retained a point face");
    require(!lights.getRelativeShadowMatrix(5, {}, output) &&
        !lights.getRelativeShadowMatrix(std::numeric_limits<unsigned>::max(), {}, output), "Out-of-range layer accepted");
    point->setActive(true);
    require(lights.shadowMatrixCount() == 11 && spot->getShadowIndex() == 10, "Reactivated light did not restore packed layers");
    lights.destroyLight(sun);
    require(lights.shadowMatrixCount() == 7 && point->getShadowIndex() == 0 && spot->getShadowIndex() == 6,
        "Deleted light left stale packed indices");

    scene.graphics.current_camera = nullptr;
    point->setshadow(false);
    require(lights.shadowMatrixCount() == 1 && !lights.getRelativeShadowMatrix(0, {}, output),
        "Storage rebuild without a camera exposed an old snapshot");
    scene.graphics.current_camera = &scene.camera;
    spot->mapMemoryShadow();
    require(lights.getRelativeShadowMatrix(0, {}, output), "Snapshot not republished after restoring the camera");
    lights.destroyLight(spot);
    require(lights.shadowMatrixCount() == 0 && !lights.getRelativeShadowMatrix(0, {}, output),
        "Removing all shadow lights retained snapshots");
    std::cout << "PASS relative shadow snapshots: 11 packed layers, 100/1000 km cancellation, millimetre offsets, no query uploads, exact legacy directional/spot values, reindex/disable/delete/no-camera; max error "
              << maxError << '\n';
}

int main(int argc, char**)
{
    try { if (argc > 1) captureLegacy(); else snapshotsAndFarOrigins(); }
    catch (const std::exception& error) { std::cerr << "FAIL " << error.what() << '\n'; return 1; }
}
