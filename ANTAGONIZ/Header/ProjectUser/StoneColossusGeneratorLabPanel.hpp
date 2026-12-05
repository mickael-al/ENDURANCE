#ifndef ENDURANCE_STONE_COLOSSUS_GENERATOR_LAB_PANEL_HPP
#define ENDURANCE_STONE_COLOSSUS_GENERATOR_LAB_PANEL_HPP
#include "ImguiBlock.hpp"
#include "ProceduralColossus.hpp"
#include "ProceduralColossusGpu.hpp"
#include "StoneColossusPreview.hpp"
#include <atomic>
#include <future>
#include <memory>
#include <string>
class StoneColossusGeneratorLabComponent;
class StoneColossusGeneratorLabPanel final : public Ge::ImguiBlock
{
public:
    explicit StoneColossusGeneratorLabPanel(StoneColossusGeneratorLabComponent&);
    ~StoneColossusGeneratorLabPanel() override;
    void init(GraphicsDataMisc*) override;
    void render(GraphicsDataMisc*) override;
private:
    enum class JobKind { None, Generate, Export };
    struct Result
    {
        std::shared_ptr<EnduranceColossus::Colossus> asset;
        std::string error,path;
        bool cancelled=false;
    };
    StoneColossusGeneratorLabComponent& m_owner;
    std::shared_ptr<EnduranceColossus::Colossus> m_asset;
    EnduranceColossus::StoneColossusPreview m_preview;
    EnduranceColossus::ColossusGpuGenerator m_gpu;
    EnduranceColossus::PreviewSettings m_view;
    EnduranceColossus::Pose m_pose;
    std::future<Result> m_job;
    std::shared_ptr<std::atomic_bool> m_cancel;
    std::shared_ptr<std::atomic_int> m_stage;
    JobKind m_jobKind=JobKind::None;
    unsigned m_revision=0,m_submittedRevision=0;
    bool m_dirty=true,m_generateRequested=false,m_generationFailed=false;
    bool m_gpuRunning=false;
    bool m_resetDock=true,m_testIk=false,m_poseDirty=true;
    int m_testLeg=0;
    glm::vec3 m_footOffset{0.0f}; // Fraction of authored height, model-space.
    ImGuiID m_settingsDock=0,m_previewDock=0;
    double m_lastEdit=0,m_jobStarted=0;
    std::string m_status,m_error,m_pendingExportPath;
    bool busy() const;
    void edited();
    void startGenerate(bool exportModel);
    void startCpu(EnduranceColossus::GpuSurface&&,
        std::shared_ptr<EnduranceColossus::Colossus> previous={});
    void finishFailure(const std::string&);
    void poll();
    bool requestCancellation(); // False once an export owns publication.
    void cancel();
    void buildDock(ImGuiID,ImVec2);
    void drawSettings();
    void drawPreview();
    void updatePose();
};
#endif
