// Actual renderer integration: identical local character views translated by
// 100/1000 km. The legacy path is a defect control, not a second renderer.
#include "engine_fixture.hpp"
#include "GraphiquePipelineManager.hpp"
#include <array>

namespace {
struct Image
{
    int width = 0, height = 0;
    std::vector<float> hdr, depth, normals, albedo;
};

Image readImage()
{
    const auto& pc = Ge::Engine::getPtrClass();
    Image result;
    glfwGetFramebufferSize(pc.gdm->str_window, &result.width, &result.height);
    const std::size_t count = std::size_t(result.width) * result.height;
    GLint previous = 0;
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &previous);
    const auto* fb = pc.renderingEngine->getFrameBuffer();
    glBindFramebuffer(GL_READ_FRAMEBUFFER, fb->getFrameBuffer());
    result.depth.resize(count);
    glReadPixels(0, 0, result.width, result.height, GL_DEPTH_COMPONENT, GL_FLOAT, result.depth.data());
    auto color = [&](unsigned buffer, unsigned attachment, std::vector<float>& values) {
        glBindFramebuffer(GL_READ_FRAMEBUFFER, buffer);
        GLint read = 0;
        glGetIntegerv(GL_READ_BUFFER, &read);
        glReadBuffer(attachment);
        values.resize(count * 3);
        glReadPixels(0, 0, result.width, result.height, GL_RGB, GL_FLOAT, values.data());
        glReadBuffer(read);
    };
    color(fb->getFowardFrameBuffer(), GL_COLOR_ATTACHMENT0, result.hdr);
    color(fb->getFrameBuffer(), GL_COLOR_ATTACHMENT1, result.normals);
    color(fb->getFrameBuffer(), GL_COLOR_ATTACHMENT2, result.albedo);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, previous);
    for (const auto* values : {&result.hdr, &result.depth, &result.normals, &result.albedo})
        for (float value : *values) require(std::isfinite(value), "Non-finite precision capture");
    require(glGetError() == GL_NO_ERROR, "Precision readback or preceding render error");
    return result;
}

Json difference(const Image& reference, const Image& image)
{
    require(reference.width == image.width && reference.height == image.height, "Precision image size changed");
    std::size_t foreground = 0, silhouetteMismatch = 0;
    double depthMaximum = 0.;
    for (std::size_t i = 0; i < reference.depth.size(); ++i)
    {
        const bool a = reference.depth[i] < .999999f, b = image.depth[i] < .999999f;
        foreground += a || b;
        silhouetteMismatch += a != b;
        depthMaximum = std::max(depthMaximum, std::abs(double(reference.depth[i]) - image.depth[i]));
    }
    require(foreground > reference.depth.size() / 100, "Empty precision character view");
    Json result{{"foreground_pixels", foreground}, {"silhouette_mismatch_pixels", silhouetteMismatch},
        {"silhouette_mismatch_fraction", double(silhouetteMismatch) / foreground},
        {"depth_max_absolute", depthMaximum}};
    auto compare = [&](const char* name, const std::vector<float>& a, const std::vector<float>& b) {
        double sum = 0., maximum = 0., energy = 0.;
        // Include silhouettes and the background: moving a triangle edge must
        // remain visible to the test rather than disappearing behind a mask.
        for (std::size_t i = 0; i < a.size(); ++i)
        {
            const double error = std::abs(double(a[i]) - b[i]);
            sum += error;
            maximum = std::max(maximum, error);
            energy += std::abs(double(a[i]));
        }
        result[name] = {{"max_absolute", maximum}, {"mean_absolute", sum / a.size()},
            {"relative_l1", sum / std::max(energy, 1.e-12)}};
    };
    compare("hdr", reference.hdr, image.hdr);
    compare("normals", reference.normals, image.normals);
    compare("albedo", reference.albedo, image.albedo);
    return result;
}

struct WorldPrecisionScene final : SmokeScene
{
    // Fractional roots prevent integer origins from accidentally hiding a
    // premature double-to-float conversion. Last cases cross float-ULP phases.
    const std::array<glm::dvec3, 5> origins{{
        {0., 0., 0.}, {100000., 100000., 100000.}, {1000000., 1000000., 1000000.},
        {1000000.003, 1000000.007, 1000000.011},
        {1000000.031, 1000000.047, 1000000.059}}};
    const glm::dvec3 fractionalRoot{.123456, .234567, .345678};
    std::array<Image, 2> legacyNear;
    Image reference;
    unsigned group = 0, origin = 0, caseFrames = 0, dynamicFrames = 0;
    std::uint64_t previousUploads = 0, previousUploadedBytes = 0;
    bool initialized = false, secondaryMotion = false;

    explicit WorldPrecisionScene(fs::path output) : SmokeScene(std::move(output))
    { character.preciseRendering = false; }

    void load() override
    {
        SmokeScene::load();
        character.hairPhysics = character.clothPhysics = false;
        character.movementEnabled = character.footstepParticles = character.speedTrail = false;
        Ge::Engine::getPtrClass().renderingEngine->setFrameTimingsEnabled(true);
    }

    std::string caseName() const
    {
        return std::string(group < 2 ? "legacy_" : group == 4 ? "relative_unshadowed_" : "relative_") +
            (group % 2 ? "back_" : "front_") +
            std::array<const char*, 5>{{"origin", "100km", "1000km", "1000km_3mm", "1000km_31mm"}}[origin];
    }

    void beginCase(bool restart)
    {
        if (restart)
        {
            character.stop();
            character.preciseRendering = group >= 2;
            character.cameraYaw = group % 2 ? 155.f : 20.f;
            lights.front()->setshadow(group != 4);
            character.start();
            require(character.ready(), "Precision restart failed: " + character.error());
            if (group == 2)
            {
                const auto& pc = Ge::Engine::getPtrClass();
                const auto owner = pc.graphiquePipelineManager->cameraRelativeLightingBuffer();
                require(owner != 0, "Character did not reserve the relative frame");
                Ge::CameraRelativeModelFrame duplicate;
                const auto* model = pc.modelManager->getModels().front();
                require(duplicate.initialize(&pc, model, model), "Second relative actor frame was rejected");
                duplicate.drawRenderer();
                require(glm::length(duplicate.cameraOrigin() -
                    glm::dvec3(duplicate.worldTransform(*pc.cameraManager->getCurrentCamera())[3])) < .1,
                    "Additional actor did not publish the active camera origin");
                require(pc.graphiquePipelineManager->cameraRelativeLightingBuffer() == owner,
                    "Additional actor replaced the active lighting owner");
                duplicate.release();
                require(pc.graphiquePipelineManager->cameraRelativeLightingBuffer() == owner,
                    "Removing an additional actor lost the character lighting owner");
                report["multiple_relative_frames"] = true;
            }
        }
        character.setRootPositionD(fractionalRoot + origins[origin], true);
        require(character.setBasePose(explicitPose), "Cannot freeze precision pose");
        const auto precision = character.precisionDiagnostics();
        previousUploads = precision.uploads;
        previousUploadedBytes = precision.uploadedBytes;
        caseFrames = 0;
    }

    void timing()
    {
        const auto& pc = Ge::Engine::getPtrClass();
        const auto& t = pc.renderingEngine->getLastFrameTimings();
        const auto& gpu = pc.renderingEngine->getGpuFrameProfiler().last();
        const auto precision = character.precisionDiagnostics();
        const auto uploads = precision.uploads - previousUploads;
        const auto bytes = precision.uploadedBytes - previousUploadedBytes;
        previousUploads = precision.uploads;
        previousUploadedBytes = precision.uploadedBytes;
        if (caseFrames < 3) return;
        report["timings"].push_back({{"case", caseName()}, {"camera_cpu_ms", t.cameraMilliseconds},
            {"prepare_cpu_ms", t.prepareMilliseconds}, {"render_cpu_ms", t.renderMilliseconds},
            {"gpu_ms", gpu.totalMilliseconds}, {"precision_cpu_ms", precision.cpuMilliseconds},
            {"uploads", uploads}, {"uploaded_bytes", bytes},
            {"buffer_bytes", precision.bufferBytes}});
    }

    void update() override
    {
        ++frame;
        require(character.ready() && character.error().empty(), "Precision character failed");
        if (!initialized)
        {
            explicitPose = characterSkeleton().getGlobalPose();
            initialized = true;
            beginCase(false);
            return;
        }
        if (secondaryMotion)
        {
            ++dynamicFrames;
            // Move in centimetres while a million metres from the origin;
            // hair/belt remain active and must never explode or disappear.
            character.setRootPositionD(fractionalRoot + origins[2] +
                glm::dvec3(.017 * dynamicFrames, 0., .011 * dynamicFrames), false);
            if (dynamicFrames == 24 || dynamicFrames == 36)
            {
                checkPose();
                require(character.readyClothCount() == 1, "Far belt worker result never reached renderer");
                capture(dynamicFrames == 24 ? "far_secondary_24" : "far_secondary_36");
            }
            if (dynamicFrames == 36)
            {
                report["secondary_motion_far"] = {{"hair_bones", character.hairBoneCount()},
                    {"cloth_particles", character.clothParticleCount()}, {"ready_cloth", character.readyClothCount()}};
                report["completed"] = true;
                report["renderer"] = reinterpret_cast<const char*>(glGetString(GL_RENDERER));
                std::ofstream file(output / "report.json"); file << report.dump(2) << '\n';
                require(file.good(), "Cannot write precision report");
                finished = true;
                glfwSetWindowShouldClose(Ge::Engine::getPtrClass().gdm->str_window, GLFW_TRUE);
            }
            return;
        }
        ++caseFrames;
        timing();
        if (caseFrames < 6) return;
        checkPose();
        const auto image = readImage();
        const auto name = caseName();
        capture(name.c_str(), true, false);
        if (origin == 0)
        {
            reference = image;
            if (group < 2) legacyNear[group] = image;
            else if (group < 4)
                report["near_path_parity"][group % 2 ? "back" : "front"] = difference(legacyNear[group % 2], image);
        }
        report["comparisons"][name] = difference(reference, image);
        // Keep completed cases available if a subsequent geometry/worker check
        // fails; an incomplete report is never accepted by the runner.
        std::ofstream(output / "report.json") << report.dump(2) << '\n';
        if (++origin < origins.size()) { beginCase(false); return; }
        origin = 0;
        if (++group < 5) { beginCase(true); return; }
        character.stop();
        lights.front()->setshadow(true);
        character.preciseRendering = character.hairPhysics = character.clothPhysics = true;
        character.cameraYaw = 20.f;
        character.start();
        require(character.ready(), "Cannot start far secondary motion");
        character.setRootPositionD(fractionalRoot + origins[2], true);
        secondaryMotion = true;
    }
};
}

int main(int argc, char** argv) { return runEngineSmoke<WorldPrecisionScene>(argc, argv); }
