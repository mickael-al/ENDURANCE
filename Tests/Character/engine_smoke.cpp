#include "engine_fixture.hpp"
#include "GraphiquePipeline.hpp"
#include "GraphiquePipelineManager.hpp"

namespace {
// Frozen geometry and identical camera/light directions isolate shading from
// pose changes when investigating small dark artifacts on the skin and face.
struct CharacterCloseupScene final : SmokeScene
{
    std::vector<std::pair<Ge::Materials*, float>> materialNormals;
    std::vector<std::pair<Ge::Materials*, bool>> skinCasters, hairCasters;
    Ge::GraphiquePipeline* smoothPipeline = nullptr;
    explicit CharacterCloseupScene(fs::path folder) : SmokeScene(std::move(folder)) {}

    void load() override
    {
        SmokeScene::load();
        character.hairPhysics = character.clothPhysics = false;
        if (option("ENDURANCE_SMOKE_TRANSLATION_PROBE")) lights.front()->setshadow(false);
        character.cameraYaw = 15.0f;
        character.cameraPitch = 0.0f;
        character.cameraDistance = .55f;
        character.cameraTargetHeight = 1.49f;
        if (option("ENDURANCE_SMOKE_CLOSEUP_BACK"))
        {
            character.cameraYaw = 155.0f;
            character.cameraPitch = -20.0f;
            character.cameraDistance = .48f;
            character.cameraTargetHeight = 1.35f;
        }
    }

    void unload() override
    {
        SmokeScene::unload();
        if (smoothPipeline) Ge::Engine::getPtrClass().graphiquePipelineManager->destroyPipeline(smoothPipeline);
    }

    void finishCloseup()
    {
        const auto& pc = Ge::Engine::getPtrClass();
        report.update({{"scope", "actual production shaders, frozen character closeup; controlled lighting/material comparisons"},
            {"renderer", reinterpret_cast<const char*>(glGetString(GL_RENDERER))},
            {"meshes", character.meshCount()}, {"frames", frame}, {"completed", true}});
        std::ofstream file(output / "report.json"); file << report.dump(2) << '\n';
        require(file.good(), "Cannot write closeup report");
        finished = true;
        glfwSetWindowShouldClose(pc.gdm->str_window, GLFW_TRUE);
    }

    void update() override
    {
        const auto& pc = Ge::Engine::getPtrClass();
        require(character.ready() && character.error().empty(), "Closeup character did not initialize");
        ++frame;
        if (frame == 1)
        {
            explicitPose = characterSkeleton().getGlobalPose();
            require(character.setBasePose(explicitPose), "Cannot freeze the closeup pose");
            for (auto* model : pc.modelManager->getModels())
            {
                auto* material = model->getMaterial();
                materialNormals.emplace_back(material, material->getNormal());
                const auto name = *model->getName();
                if (name.find("[skin]") != std::string::npos)
                    skinCasters.emplace_back(material, material->getCastShadow());
                if (name.find("[hair]") != std::string::npos)
                    hairCasters.emplace_back(material, material->getCastShadow());
                report["materials"][*model->getName()] = {{"metallic", material->getMetallic()},
                    {"roughness", material->getRoughness()}, {"normal", material->getNormal()}};
            }
        }
        if (option("ENDURANCE_SMOKE_TRANSLATION_PROBE"))
        {
            if (frame == 24)
            {
                capture("origin_facets_04", false, false);
                character.setRootPosition({0.f, 4096.f, 0.f}, true);
            }
            if (frame == 32)
            {
                capture("altitude_4096_facets_04", false, false);
                smoothPipeline = pc.graphiquePipelineManager->createPipeline(
                    "../Asset/Shader/Character/jade.fs.glsl", "../Asset/Shader/forward_transparency_skinned.vs.glsl",
                    false, true, true, 2, "#define GE_CHARACTER_FACETS 0.0\n");
                require(smoothPipeline && smoothPipeline->isValid(), "Cannot build smooth closeup variant");
                for (auto* model : pc.modelManager->getModels())
                    if (model->getName()->find("[skin]") != std::string::npos || model->getName()->find("[hair]") != std::string::npos)
                        model->getMaterial()->setPipeline(smoothPipeline);
            }
            if (frame == 40)
            {
                capture("altitude_4096_facets_0", false, false);
                character.setRootPosition({0.f, 0.f, 0.f}, true);
            }
            if (frame == 48) { capture("origin_facets_0", false, false); finishCloseup(); }
            return;
        }
        if (frame == 24)
        {
            checkPose(); capture("face_default", false, false);
            lights.front()->setshadow(false);
        }
        if (frame == 32)
        {
            capture("face_no_shadows", false, false);
            for (const auto& item : materialNormals) item.first->setNormal(0.0f);
        }
        if (frame == 40)
        {
            capture("face_no_shadows_no_normals", false, false);
            lights.front()->setshadow(true);
        }
        if (frame == 48)
        {
            capture("face_no_normals", false, false);
            if (option("ENDURANCE_SMOKE_CASTER_PROBE"))
            {
                for (const auto& item : materialNormals) item.first->setNormal(item.second);
                for (const auto& item : skinCasters) item.first->setCastShadow(false);
            }
        }
        if (frame == 56 && option("ENDURANCE_SMOKE_CASTER_PROBE"))
        {
            capture("face_no_skin_caster", false, false);
            for (const auto& item : skinCasters) item.first->setCastShadow(item.second);
            for (const auto& item : hairCasters) item.first->setCastShadow(false);
        }
        if (frame == 64 && option("ENDURANCE_SMOKE_CASTER_PROBE"))
        {
            capture("face_no_hair_caster", false, false);
            for (const auto& item : hairCasters) item.first->setCastShadow(item.second);
        }
        if (frame == 72 && option("ENDURANCE_SMOKE_CASTER_PROBE"))
            capture("face_restored", false, false);
        if (frame == (option("ENDURANCE_SMOKE_CASTER_PROBE") ? 72u : 48u))
        {
            finishCloseup();
        }
    }
};
}

int main(int argc, char** argv)
{
    if (option("ENDURANCE_SMOKE_CLOSEUP"))
        return runEngineSmoke<CharacterCloseupScene>(argc, argv);
    return runEngineSmoke<SmokeScene>(argc, argv);
}
