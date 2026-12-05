#pragma once
#include "ImguiBlock.hpp"
#include "ProceduralMeteorite.hpp"
#include "MoonMeshPreview.hpp"
#include <array>
#include <atomic>
#include <future>
#include <memory>
#include <string>
class MeteoriteGeneratorLabComponent;
class MeteoriteGeneratorLabPanel final : public Ge::ImguiBlock
{
public:
    explicit MeteoriteGeneratorLabPanel(MeteoriteGeneratorLabComponent&);
    ~MeteoriteGeneratorLabPanel() override;
    void init(GraphicsDataMisc*) override;
    void render(GraphicsDataMisc*) override;
private:
    using PreviewLods=std::array<EnduranceMoon::Geometry,3>;
    enum class JobKind { None,Generate,Export };
    struct Result {
        std::shared_ptr<EnduranceMeteorite::Meteorite> asset;
        std::shared_ptr<PreviewLods> previews;
        double milliseconds=0;
        bool cancelled=false;
        std::string path,error;
    };
    MeteoriteGeneratorLabComponent& m_owner;
    std::shared_ptr<EnduranceMeteorite::Meteorite> m_asset;
    std::shared_ptr<PreviewLods> m_previews;
    EnduranceMoon::MoonMeshPreview m_preview;
    EnduranceMoon::MeshPreviewSettings m_view;
    std::future<Result> m_job;
    std::shared_ptr<std::atomic_bool> m_cancel;
    std::shared_ptr<std::atomic_int> m_stage;
    JobKind m_jobKind=JobKind::None;
    unsigned m_revision=0,m_submittedRevision=0;
    bool m_dirty=true,m_generateRequested=false,m_failed=false,m_resetDock=true;
    int m_lod=0,m_uploadedLod=-1;
    ImGuiID m_settingsDock=0,m_previewDock=0;
    double m_lastEdit=0,m_jobStarted=0,m_generationMilliseconds=0;
    std::string m_status,m_error;
    bool busy() const;
    void edited();
    void startJob(bool exporting);
    bool requestCancellation();
    void cancel();
    void poll();
    bool uploadLod();
    void buildDock(ImGuiID,ImVec2);
    void drawSettings();
    void drawPreview();
};
