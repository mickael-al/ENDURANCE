#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "MeteoriteGeneratorLabPanel.hpp"
#include "MeteoriteGeneratorLab.hpp"
#include "ProceduralMeteoriteExport.hpp"
#include "imgui-cmake/Header/imgui_internal.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <stdexcept>

namespace
{
ImTextureID meteorTexture(unsigned id)
{ return reinterpret_cast<ImTextureID>(static_cast<std::intptr_t>(id)); }
EnduranceMoon::Surface whiteSurface()
{
    EnduranceMoon::Surface surface;surface.width=2;surface.height=1;surface.meanAlbedo=1;
    surface.pixels={128,128,255,255,128,128,255,255};return surface;
}
bool meteorPath(std::string& value)
{
    std::array<char,2048> buffer{};
    std::memcpy(buffer.data(),value.data(),(std::min)(value.size(),buffer.size()-1));
    if(!ImGui::InputText("Fichier GLB",buffer.data(),buffer.size())) return false;
    value=buffer.data();return true;
}
}
MeteoriteGeneratorLabPanel::MeteoriteGeneratorLabPanel(MeteoriteGeneratorLabComponent& owner):m_owner(owner)
{
    m_view.yaw=35;m_view.pitch=18;m_view.distance=4.2f;
    m_view.exposure=.85f;m_view.ambient=.075f;
    m_view.background={{.028f,.033f,.045f}};
}
MeteoriteGeneratorLabPanel::~MeteoriteGeneratorLabPanel()
{
    requestCancellation();
    if(m_job.valid()) m_job.wait();
    // MoonMeshPreview owns GL resources and is destroyed on this same thread.
}
bool MeteoriteGeneratorLabPanel::busy() const { return m_jobKind!=JobKind::None; }
void MeteoriteGeneratorLabPanel::init(GraphicsDataMisc*)
{
    m_generateRequested=m_owner.autoGenerate;
    m_status="Fragment lunaire isole : roche fracturee, crateres et trois LOD.";
}
void MeteoriteGeneratorLabPanel::edited()
{
    ++m_revision;m_dirty=true;m_failed=false;m_lastEdit=ImGui::GetTime();
    if(m_jobKind==JobKind::Generate && m_cancel) m_cancel->store(true);
}
bool MeteoriteGeneratorLabPanel::requestCancellation()
{
    // Once export publication owns phase2, finish it; Cancel cannot report a
    // write as cancelled after replacing the destination.
    if(m_jobKind==JobKind::Export && m_stage)
    {
        int phase=m_stage->load();
        while(phase>=0 && phase<2)
            if(m_stage->compare_exchange_weak(phase,-1)) break;
        if(phase>=2) return false;
    }
    if(m_cancel) m_cancel->store(true);
    return true;
}
void MeteoriteGeneratorLabPanel::cancel()
{
    if(!busy()) return;
    if(!requestCancellation()) { m_status="Ecriture en cours : attente de la fin de l'export.";return; }
    m_generateRequested=false;m_failed=true;
    m_status="Annulation demandee. Le modele precedent est conserve.";
}
void MeteoriteGeneratorLabPanel::startJob(bool exporting)
{
    if(busy()) return;
    if(exporting && std::filesystem::u8path(m_owner.exportPath).extension()!=".glb")
    { m_error="Choisissez un fichier .glb pour conserver les trois LOD.";return; }
    try
    {
        const auto params=EnduranceMeteorite::sanitize(m_owner.parameters);m_owner.parameters=params;
        const auto previous=(!m_dirty && m_asset)?m_asset:nullptr;
        const auto views=previous?m_previews:nullptr;
        const auto path=exporting?m_owner.exportPath:std::string{};
        m_cancel=std::make_shared<std::atomic_bool>(false);
        m_stage=std::make_shared<std::atomic_int>(0);
        const auto token=m_cancel;const auto stage=m_stage;
        m_submittedRevision=m_revision;
        m_job=std::async(std::launch::async,[params,previous,views,path,token,stage] {
            Result result;const auto started=std::chrono::steady_clock::now();
            try
            {
                auto asset=previous;
                if(!asset) asset=std::make_shared<EnduranceMeteorite::Meteorite>(EnduranceMeteorite::generate(params,token.get()));
                if(token->load() || asset->cancelled) { result.cancelled=true;return result; }
                for(const auto& lod:asset->lods) if(lod.vertices.empty() || lod.indices.empty())
                    throw std::runtime_error("Le calcul n'a pas produit trois LOD complets.");
                int phase=0;
                if(!stage->compare_exchange_strong(phase,1)) { result.cancelled=true;return result; }
                auto previews=views;
                if(!previews)
                {
                    previews=std::make_shared<PreviewLods>();
                    const glm::vec3 centre=(asset->boundsMin+asset->boundsMax)*.5f;
                    const auto extent=asset->boundsMax-asset->boundsMin;
                    const float scale=2.0f/(std::max)({extent.x,extent.y,extent.z,1.e-5f});
                    for(unsigned lod=0;lod<3;++lod)
                    {
                        auto& target=(*previews)[lod];const auto& source=asset->lods[lod];
                        target.vertices.reserve(source.vertices.size());
                        target.indices=source.indices;
                        for(std::size_t i=0;i<source.vertices.size();++i)
                        {
                            if((i&1023u)==0 && token->load()) { result.cancelled=true;return result; }
                            const auto& v=source.vertices[i];const auto p=(v.position-centre)*scale;
                            EnduranceMoon::MeshVertex vertex;
                            vertex.position={p.x,p.y,p.z};vertex.normal={v.normal.x,v.normal.y,v.normal.z};
                            vertex.u=v.uv.x;vertex.v=v.uv.y;
                            for(unsigned c=0;c<4;++c) vertex.color[c]=v.color[c];
                            target.vertices.push_back(vertex);
                        }
                    }
                }
                if(token->load()) { result.cancelled=true;return result; }
                phase=1;
                if(!stage->compare_exchange_strong(phase,2)) { result.cancelled=true;return result; }
                if(!path.empty())
                {
                    if(!EnduranceMeteorite::saveModel(*asset,path,result.error)) return result;
                    result.path=path;
                }
                result.asset=std::move(asset);result.previews=std::move(previews);
                result.milliseconds=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-started).count();
                stage->store(3);
            }
            catch(const std::exception& e) { result.error=e.what(); }
            catch(...) { result.error="Erreur inconnue pendant la generation de meteorite."; }
            return result;
        });
        m_jobKind=exporting?JobKind::Export:JobKind::Generate;
        m_jobStarted=ImGui::GetTime();m_generateRequested=false;m_failed=false;m_error.clear();
        m_status=exporting?"Preparation du GLB...":"Sculpture des trois LOD...";
    }
    catch(const std::exception& e) { m_error=e.what();m_generateRequested=false;m_failed=true; }
}
void MeteoriteGeneratorLabPanel::poll()
{
    if(!m_job.valid() || m_job.wait_for(std::chrono::seconds(0))!=std::future_status::ready) return;
    const bool cancelled=m_cancel && m_cancel->load();
    Result result;
    try { result=m_job.get(); }
    catch(const std::exception& e) { result.error=e.what(); }
    m_jobKind=JobKind::None;m_cancel.reset();m_stage.reset();
    if((cancelled || result.cancelled) && result.path.empty())
    { m_status="Operation annulee. Le modele precedent est conserve.";return; }
    if(!result.error.empty())
    { m_error=result.error;m_failed=true;m_status="Echec : le modele precedent est conserve.";return; }
    if(m_submittedRevision!=m_revision)
    { if(!result.path.empty()) m_status="Modele exporte : "+result.path;return; }
    if(!result.asset || !result.previews)
    { m_error="Le calcul n'a retourne aucun modele complet.";m_failed=true;return; }
    // The existing preview upload is transactional and keeps its old buffers
    // on failure. Swap CPU ownership only after that succeeds.
    if(!m_preview.upload((*result.previews)[m_lod],whiteSurface()))
    { m_error=m_preview.error();m_failed=true;if(!result.path.empty()) m_status="Modele exporte : "+result.path;return; }
    m_asset=std::move(result.asset);m_previews=std::move(result.previews);m_uploadedLod=m_lod;
    m_generationMilliseconds=result.milliseconds;m_dirty=false;m_error.clear();
    m_status=result.path.empty()?"Modele pret. Aucun fichier ecrit.":"Trois LOD exportes : "+result.path;
}
bool MeteoriteGeneratorLabPanel::uploadLod()
{
    if(!m_previews) return false;
    if(m_uploadedLod==m_lod) return true;
    if(!m_preview.upload((*m_previews)[m_lod],whiteSurface())) { m_error=m_preview.error();return false; }
    m_uploadedLod=m_lod;return true;
}
void MeteoriteGeneratorLabPanel::buildDock(ImGuiID id,ImVec2 size)
{
    ImGui::DockBuilderRemoveNode(id);
    ImGui::DockBuilderAddNode(id,ImGuiDockNodeFlags_DockSpace|ImGuiDockNodeFlags_NoUndocking);
    ImGui::DockBuilderSetNodeSize(id,size);m_previewDock=id;
    m_settingsDock=ImGui::DockBuilderSplitNode(id,ImGuiDir_Left,.30f,nullptr,&m_previewDock);
    ImGui::DockBuilderDockWindow("Reglages##MeteoriteLab",m_settingsDock);
    ImGui::DockBuilderDockWindow("Meteorite 3D##MeteoriteLab",m_previewDock);
    ImGui::DockBuilderFinish(id);m_resetDock=false;
}
void MeteoriteGeneratorLabPanel::render(GraphicsDataMisc*)
{
    poll();if(!m_owner.showWindow) return;
    const auto* viewport=ImGui::GetMainViewport();
    ImGui::SetNextWindowViewport(viewport->ID);ImGui::SetNextWindowPos(viewport->WorkPos,ImGuiCond_Always);
    ImGui::SetNextWindowSize(viewport->WorkSize,ImGuiCond_Always);ImGui::SetNextWindowDockID(0,ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding,0);ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize,0);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,ImVec2(0,0));
    const bool visible=ImGui::Begin("Meteorite Generator Lab",nullptr,ImGuiWindowFlags_MenuBar|
        ImGuiWindowFlags_NoTitleBar|ImGuiWindowFlags_NoMove|ImGuiWindowFlags_NoResize|
        ImGuiWindowFlags_NoCollapse|ImGuiWindowFlags_NoDocking|ImGuiWindowFlags_NoSavedSettings|
        ImGuiWindowFlags_NoScrollbar|ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar(3);
    if(visible)
    {
        if(ImGui::BeginMenuBar())
        {
            if(ImGui::MenuItem("Reinitialiser les panneaux")) m_resetDock=true;
            if(ImGui::MenuItem("Masquer le laboratoire")) m_owner.showWindow=false;
            ImGui::EndMenuBar();
        }
        const auto dock=ImGui::GetID("MeteoriteGeneratorLabDock");
        if(m_resetDock || !ImGui::DockBuilderGetNode(dock)) buildDock(dock,ImGui::GetContentRegionAvail());
        ImGui::DockSpace(dock,ImVec2(0,0),ImGuiDockNodeFlags_NoUndocking);
    }
    ImGui::End();if(!visible) return;
    drawSettings();drawPreview();
    if(!busy() && (m_generateRequested || (m_dirty && !m_failed && m_owner.autoGenerate &&
        ImGui::GetTime()-m_lastEdit>.35))) startJob(false);
}
void MeteoriteGeneratorLabPanel::drawSettings()
{
    ImGui::SetNextWindowViewport(ImGui::GetMainViewport()->ID);
    ImGui::SetNextWindowDockID(m_settingsDock,ImGuiCond_Always);
    if(!ImGui::Begin("Reglages##MeteoriteLab")) { ImGui::End();return; }
    ImGui::TextWrapped("Un fragment lunaire massif : anciennes surfaces creusees et cassures plus fraiches. Trois niveaux de detail partagent la meme forme.");
    auto& p=m_owner.parameters;bool changed=false;
    ImGui::BeginDisabled(m_jobKind==JobKind::Export);
    changed|=ImGui::InputScalar("Seed",ImGuiDataType_U32,&p.seed);
    if(ImGui::Button("Variante suivante")) { ++p.seed;changed=true; }
    ImGui::SameLine();
    if(ImGui::Button("Regenerer"))
    { if(busy() && m_cancel) m_cancel->store(true);m_generateRequested=true;m_failed=false; }
    ImGui::Checkbox("Apercu automatique",&m_owner.autoGenerate);
    changed|=ImGui::SliderInt("Detail LOD0",&p.subdivisions,4,7);
    changed|=ImGui::DragFloat("Diametre (m)",&p.diameter,.5f,.5f,1000);
    changed|=ImGui::SliderFloat("Allongement",&p.elongation,.6f,2.0f);
    changed|=ImGui::SliderFloat("Fractures",&p.fractureStrength,0,1);
    changed|=ImGui::SliderFloat("Erosion",&p.erosionStrength,0,.25f);
    changed|=ImGui::SliderInt("Octaves du relief",&p.noiseOctaves,1,8);
    changed|=ImGui::SliderInt("Nombre de crateres",&p.craterCount,0,32);
    changed|=ImGui::SliderFloat("Profondeur des crateres",&p.craterStrength,0,.4f);
    if(ImGui::TreeNode("Couleurs de roche"))
    {
        changed|=ImGui::ColorEdit3("Roche sombre",&p.rockLow.x);
        changed|=ImGui::ColorEdit3("Roche claire",&p.rockHigh.x);
        ImGui::TreePop();
    }
    if(changed) { p=EnduranceMeteorite::sanitize(p);edited(); }
    ImGui::EndDisabled();ImGui::Separator();
    ImGui::BeginDisabled(busy());meteorPath(m_owner.exportPath);
    if(ImGui::Button("Exporter les trois LOD (GLB)")) startJob(true);
    ImGui::EndDisabled();
    if(busy())
    {
        const int phase=m_stage?m_stage->load():0;
        ImGui::Text("%s - %.1f s",phase<1?"Sculpture":phase<2?"Preparation":"Export",ImGui::GetTime()-m_jobStarted);
        if(ImGui::Button("Annuler")) cancel();
    }
    if(m_dirty) ImGui::TextDisabled("Reglages modifies : l'apercu precedent est conserve.");
    ImGui::TextWrapped("%s",m_status.c_str());
    if(!m_error.empty()) ImGui::TextColored(ImVec4(1,.4f,.3f,1),"%s",m_error.c_str());
    if(m_asset)
    {
        ImGui::Separator();
        for(unsigned i=0;i<3;++i) ImGui::Text("LOD%u : %zu triangles",i,m_asset->lods[i].indices.size()/3);
        ImGui::Text("Dernier calcul : %.1f ms",m_generationMilliseconds);
        ImGui::TextWrapped("Le GLB conserve l'echelle en metres. L'apercu est recentre pour l'examiner.");
    }
    ImGui::End();
}
void MeteoriteGeneratorLabPanel::drawPreview()
{
    ImGui::SetNextWindowViewport(ImGui::GetMainViewport()->ID);
    ImGui::SetNextWindowDockID(m_previewDock,ImGuiCond_Always);
    if(!ImGui::Begin("Meteorite 3D##MeteoriteLab")) { ImGui::End();return; }
    ImGui::Combo("Niveau de detail",&m_lod,"LOD0\0LOD1\0LOD2\0");
    ImGui::SliderFloat("Soleil : direction",&m_view.sunYaw,-180,180);
    ImGui::SliderFloat("Soleil : elevation",&m_view.sunElevation,-85,85);
    ImGui::SliderFloat("Exposition",&m_view.exposure,.2f,4);
    ImGui::Checkbox("Ombres",&m_view.shadows);ImGui::SameLine();
    ImGui::Checkbox("Fil de fer",&m_view.wireframe);ImGui::SameLine();ImGui::Checkbox("Normales",&m_view.normals);
    if(ImGui::Button("Recentrer")) { m_view.yaw=35;m_view.pitch=18;m_view.distance=4.2f; }
    ImGui::SameLine();ImGui::TextDisabled("Glisser : tourner. Molette : zoomer.");
    const auto available=ImGui::GetContentRegionAvail();
    const float width=(std::max)(1.f,available.x),height=(std::max)(1.f,available.y);
    const auto pixelScale=ImGui::GetIO().DisplayFramebufferScale;
    const float pw=(std::max)(1.f,width*pixelScale.x),ph=(std::max)(1.f,height*pixelScale.y);
    const float fit=(std::min)(1.f,1600.f/(std::max)(pw,ph));
    m_view.width=std::clamp(int(pw*fit),64,1600);m_view.height=std::clamp(int(ph*fit),64,1600);
    if(m_asset)
    {
        uploadLod(); // A failed LOD upload retains the last complete preview.
        if(!m_preview.render(m_view)) m_error=m_preview.error();
        if(m_preview.texture())
        {
            ImGui::Image(meteorTexture(m_preview.texture()),ImVec2(width,height),ImVec2(0,1),ImVec2(1,0));
            if(ImGui::IsItemHovered())
            {
                const auto& io=ImGui::GetIO();
                if(ImGui::IsMouseDragging(ImGuiMouseButton_Left))
                { m_view.yaw=std::fmod(m_view.yaw-io.MouseDelta.x*.35f,360.f);m_view.pitch=std::clamp(m_view.pitch+io.MouseDelta.y*.35f,-85.f,85.f); }
                if(io.MouseWheel!=0) m_view.distance=std::clamp(m_view.distance*std::pow(.88f,io.MouseWheel),1.4f,15.f);
            }
        }
    }
    else ImGui::TextWrapped("Generez une meteorite pour inspecter les cassures et les crateres.");
    ImGui::End();
}
