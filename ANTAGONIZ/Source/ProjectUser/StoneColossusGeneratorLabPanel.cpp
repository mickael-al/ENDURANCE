#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "StoneColossusGeneratorLabPanel.hpp"
#include "StoneColossusGeneratorLab.hpp"
#include "ProceduralColossusExport.hpp"
#include "imgui-cmake/Header/imgui_internal.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <stdexcept>
namespace
{
bool colossusPath(const char* label,std::string& value)
{
    std::array<char,2048> buffer{};
    std::memcpy(buffer.data(),value.data(),(std::min)(value.size(),buffer.size()-1));
    if(!ImGui::InputText(label,buffer.data(),buffer.size())) return false;
    value=buffer.data(); return true;
}
ImTextureID colossusTexture(unsigned id)
{ return reinterpret_cast<ImTextureID>(static_cast<std::intptr_t>(id)); }
bool colossusResolution(int& resolution)
{
    constexpr int levels[]{32,48,64,80,96,112};
    int selection=0;
    while(selection<5 && levels[selection+1]<=resolution) ++selection;
    if(!ImGui::Combo("Precision LOD 0",&selection,"32\0" "48\0" "64\0" "80\0" "96\0" "112\0")) return false;
    resolution=levels[selection]; return true;
}
}
StoneColossusGeneratorLabPanel::StoneColossusGeneratorLabPanel(StoneColossusGeneratorLabComponent& owner):m_owner(owner) {}
StoneColossusGeneratorLabPanel::~StoneColossusGeneratorLabPanel()
{
    if(m_cancel) m_cancel->store(true);
    if(m_job.valid()) m_job.wait();
    // Preview destruction stays on this same owning GL thread.
}
bool StoneColossusGeneratorLabPanel::busy() const { return m_jobKind!=JobKind::None; }
void StoneColossusGeneratorLabPanel::init(GraphicsDataMisc*)
{
    m_generateRequested=m_owner.autoGenerate;
    m_status="Colosse de reference : 1 metre. Generez, examinez les trois LOD puis exportez.";
}
void StoneColossusGeneratorLabPanel::edited()
{
    ++m_revision; m_dirty=true; m_generationFailed=false; m_lastEdit=ImGui::GetTime();
    if(m_jobKind==JobKind::Generate && m_cancel) m_cancel->store(true);
}
void StoneColossusGeneratorLabPanel::cancel()
{
    // saveModel publishes a complete file and has no cancellation token. Once
    // publication starts, keep reporting its actual result instead of claiming
    // that a cancellation can retract the write.
    if(m_jobKind==JobKind::Export && m_stage && m_stage->load()>=2)
    {
        m_status="Ecriture du fichier en cours : attendez la fin de l'export.";
        return;
    }
    if(m_cancel) m_cancel->store(true);
    m_generateRequested=false; m_generationFailed=true;
}
void StoneColossusGeneratorLabPanel::startGenerate(bool exporting)
{
    if(busy()) return;
    if(exporting && std::filesystem::path(m_owner.exportPath).extension()!=".glb")
    { m_error="Choisissez un fichier .glb pour conserver le squelette et les trois LOD."; return; }
    try
    {
        m_owner.parameters=EnduranceColossus::sanitize(m_owner.parameters);
        const auto params=m_owner.parameters;
        const auto previous=(!m_dirty && m_asset)?m_asset:nullptr;
        const auto path=exporting?m_owner.exportPath:std::string{};
        m_cancel=std::make_shared<std::atomic_bool>(false);
        m_stage=std::make_shared<std::atomic_int>(0);
        const auto token=m_cancel;
        const auto stage=m_stage;
        m_submittedRevision=m_revision;
        m_job=std::async(std::launch::async,[params,previous,path,token,stage]() {
            Result result;
            try
            {
                auto asset=previous;
                if(!asset) asset=std::make_shared<EnduranceColossus::Colossus>(EnduranceColossus::generate(params,token.get()));
                if(token->load() || asset->cancelled) { result.cancelled=true; return result; }
                stage->store(1);
                if(!EnduranceColossus::validateRig(*asset,result.error)) return result;
                for(const auto& lod:asset->lods) if(lod.vertices.empty() || lod.indices.empty())
                    throw std::runtime_error("Le calcul n'a pas produit trois LOD complets.");
                stage->store(2);
                if(token->load()) { result.cancelled=true; return result; }
                if(!path.empty())
                {
                    if(!EnduranceColossus::saveModel(*asset,path,result.error)) return result;
                    result.path=path;
                }
                result.asset=std::move(asset); stage->store(3);
            }
            catch(const std::exception& e) { result.error=e.what(); }
            catch(...) { result.error="Erreur inconnue pendant la generation du colosse."; }
            return result;
        });
        m_jobKind=exporting?JobKind::Export:JobKind::Generate;
        m_jobStarted=ImGui::GetTime(); m_generateRequested=false; m_generationFailed=false;
        m_error.clear();
        m_status=exporting?"Preparation du modele rigge...":"Generation des trois LOD sur CPU...";
    }
    catch(const std::exception& e)
    { m_error=e.what(); m_generationFailed=true; m_generateRequested=false; }
}
void StoneColossusGeneratorLabPanel::poll()
{
    if(!m_job.valid() || m_job.wait_for(std::chrono::seconds(0))!=std::future_status::ready) return;
    const bool cancelled=m_cancel && m_cancel->load();
    m_jobKind=JobKind::None;
    Result result;
    try { result=m_job.get(); }
    catch(const std::exception& e) { result.error=e.what(); }
    catch(...) { result.error="Erreur inconnue pendant le travail CPU."; }
    m_cancel.reset(); m_stage.reset();
    if((cancelled || result.cancelled) && result.path.empty())
    { m_status="Calcul annule. Le dernier modele reste affiche."; return; }
    if(!result.error.empty())
    { m_error=result.error; m_generationFailed=true; m_status="Echec : le dernier modele est conserve."; return; }
    if(m_revision!=m_submittedRevision)
    {
        if(!result.path.empty()) m_status="Modele exporte : "+result.path+". Les reglages ont ensuite change.";
        return;
    }
    if(!result.asset)
    { m_error="Le calcul n'a produit aucun modele complet."; m_generationFailed=true; return; }
    EnduranceColossus::Pose pose;
    if(!EnduranceColossus::restPose(*result.asset,pose) || !m_preview.upload(*result.asset))
    {
        m_error=m_preview.error().empty()?"Impossible de preparer la pose de reference.":m_preview.error();
        m_generationFailed=true;
        if(!result.path.empty()) m_status="Modele exporte : "+result.path+". Apercu GPU indisponible.";
        return;
    }
    m_asset=std::move(result.asset); m_pose=std::move(pose); m_poseDirty=true;
    m_dirty=false; m_error.clear();
    m_status=result.path.empty()?"Modele pret. Aucun fichier ecrit.":"Modele rigge exporte : "+result.path;
}
void StoneColossusGeneratorLabPanel::buildDock(ImGuiID id,ImVec2 size)
{
    ImGui::DockBuilderRemoveNode(id);
    ImGui::DockBuilderAddNode(id,ImGuiDockNodeFlags_DockSpace|ImGuiDockNodeFlags_NoUndocking);
    ImGui::DockBuilderSetNodeSize(id,size);
    m_previewDock=id;
    m_settingsDock=ImGui::DockBuilderSplitNode(id,ImGuiDir_Left,.32f,nullptr,&m_previewDock);
    ImGui::DockBuilderDockWindow("Reglages##ColossusLab",m_settingsDock);
    ImGui::DockBuilderDockWindow("Apercu du colosse##ColossusLab",m_previewDock);
    ImGui::DockBuilderFinish(id); m_resetDock=false;
}
void StoneColossusGeneratorLabPanel::render(GraphicsDataMisc*)
{
    poll();
    if(!m_owner.showWindow) return;
    const auto* viewport=ImGui::GetMainViewport();
    ImGui::SetNextWindowViewport(viewport->ID);
    ImGui::SetNextWindowPos(viewport->WorkPos,ImGuiCond_Always);
    ImGui::SetNextWindowSize(viewport->WorkSize,ImGuiCond_Always);
    ImGui::SetNextWindowDockID(0,ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding,0.f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize,0.f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,ImVec2(0,0));
    const bool visible=ImGui::Begin("Stone Colossus Generator Lab",nullptr,ImGuiWindowFlags_MenuBar|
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
        const auto dock=ImGui::GetID("StoneColossusLabDock");
        if(m_resetDock || !ImGui::DockBuilderGetNode(dock)) buildDock(dock,ImGui::GetContentRegionAvail());
        ImGui::DockSpace(dock,ImVec2(0,0),ImGuiDockNodeFlags_NoUndocking);
    }
    ImGui::End();
    if(!visible) return;
    drawSettings(); drawPreview();
    if(!busy() && (m_generateRequested || (m_dirty && !m_generationFailed && m_owner.autoGenerate &&
        ImGui::GetTime()-m_lastEdit>.35))) startGenerate(false);
}
void StoneColossusGeneratorLabPanel::drawSettings()
{
    ImGui::SetNextWindowViewport(ImGui::GetMainViewport()->ID);
    ImGui::SetNextWindowDockID(m_settingsDock,ImGuiCond_Always);
    if(!ImGui::Begin("Reglages##ColossusLab")) { ImGui::End(); return; }
    ImGui::TextWrapped("Quadrupede rocheux, tete en surplomb et montagne sur le dos. Les trois LOD partagent le meme squelette.");
    auto& p=m_owner.parameters;
    bool changed=false;
    ImGui::BeginDisabled(m_jobKind==JobKind::Export);
    changed|=ImGui::InputScalar("Seed",ImGuiDataType_U32,&p.seed);
    if(ImGui::Button("Variante suivante")) { ++p.seed; changed=true; }
    ImGui::SameLine();
    if(ImGui::Button("Regenerer"))
    { edited(); m_generateRequested=true; }
    ImGui::Checkbox("Apercu automatique",&m_owner.autoGenerate);
    changed|=colossusResolution(p.resolution);
    const auto flags=ImGuiSliderFlags_AlwaysClamp;
    if(ImGui::CollapsingHeader("Silhouette",ImGuiTreeNodeFlags_DefaultOpen))
    {
        changed|=ImGui::SliderFloat("Hauteur totale",&p.height,.25f,10.f,"%.2f m",flags|ImGuiSliderFlags_Logarithmic);
        changed|=ImGui::SliderFloat("Longueur du corps",&p.bodyLength,.7f,1.6f,"%.2f",flags);
        changed|=ImGui::SliderFloat("Largeur du corps",&p.bodyWidth,.55f,1.0f,"%.2f",flags);
        changed|=ImGui::SliderFloat("Epaisseur des jambes",&p.legThickness,.10f,.21f,"%.3f",flags);
        changed|=ImGui::SliderFloat("Hauteur de montagne",&p.mountainHeight,.18f,.8f,"%.2f",flags);
        changed|=ImGui::SliderFloat("Longueur de tete",&p.headLength,.2f,.48f,"%.2f",flags);
        ImGui::TextDisabled("La hauteur inclut les pieds et le sommet de la montagne.");
    }
    if(ImGui::CollapsingHeader("Geologie",ImGuiTreeNodeFlags_DefaultOpen))
    {
        changed|=ImGui::SliderFloat("Echelle des strates",&p.strataScale,.6f,2.f,"%.2f",flags);
        changed|=ImGui::SliderFloat("Fractures",&p.fractureStrength,0.f,1.5f,"%.2f",flags);
        changed|=ImGui::SliderFloat("Erosion",&p.erosionStrength,0.f,1.5f,"%.2f",flags);
        changed|=ImGui::ColorEdit3("Roche sombre",&p.rockLow.x);
        changed|=ImGui::ColorEdit3("Roche claire",&p.rockHigh.x);
    }
    if(changed) { p=EnduranceColossus::sanitize(p); edited(); }
    ImGui::EndDisabled();
    ImGui::Separator();
    ImGui::TextUnformatted("Modele rigge");
    ImGui::BeginDisabled(busy());
    colossusPath("Fichier GLB",m_owner.exportPath);
    if(ImGui::Button("Exporter les trois LOD et le rig")) startGenerate(true);
    ImGui::EndDisabled();
    ImGui::TextWrapped("L'export conserve la pose de reference. Chaque LOD est dans une scene distincte du GLB ; le LOD 0 est affiche par defaut.");
    if(busy())
    {
        const int stage=m_stage?m_stage->load():0;
        const char* label=stage==0?"Geometrie des trois LOD":stage==1?"Verification du rig":"Export du modele";
        ImGui::Text("%s - %.1f s",label,ImGui::GetTime()-m_jobStarted);
        ImGui::ProgressBar(float(stage)/3.f,ImVec2(-1,0),"Etapes terminees");
        const bool publishing=m_jobKind==JobKind::Export && stage>=2;
        ImGui::BeginDisabled(publishing);
        if(ImGui::Button("Annuler")) cancel();
        ImGui::EndDisabled();
        if(publishing) ImGui::TextDisabled("Ecriture du fichier en cours : annulation indisponible.");
    }
    if(m_dirty) ImGui::TextDisabled("Reglages modifies : le modele affiche peut etre precedent.");
    if(!m_status.empty()) ImGui::TextWrapped("%s",m_status.c_str());
    if(!m_error.empty()) ImGui::TextColored(ImVec4(1,.4f,.3f,1),"%s",m_error.c_str());
    if(m_asset)
    {
        ImGui::Separator();
        ImGui::Text("Hauteur generee : %.3f m",m_asset->boundsMax.y-m_asset->boundsMin.y);
        ImGui::Text("%zu os - 4 chaines de jambes",m_asset->bones.size());
        for(std::size_t i=0;i<EnduranceColossus::LodCount;++i)
            ImGui::Text("LOD %zu : %zu sommets, %zu triangles",i,m_asset->lods[i].vertices.size(),m_asset->lods[i].indices.size()/3);
        ImGui::Text("Dernier calcul CPU : %.1f ms",m_asset->statistics.generationMilliseconds);
    }
    ImGui::End();
}
void StoneColossusGeneratorLabPanel::updatePose()
{
    if(!m_asset || !m_poseDirty) return;
    EnduranceColossus::Pose pose;
    bool ok=EnduranceColossus::restPose(*m_asset,pose);
    if(ok && m_testIk)
    {
        const auto ankle=m_asset->legs[std::clamp(m_testLeg,0,3)].joints[2];
        const glm::vec3 target=glm::vec3(pose.global[ankle][3])+m_footOffset*m_asset->params.height;
        ok=EnduranceColossus::solveLegPose(*m_asset,std::size_t(m_testLeg),target,pose);
    }
    if(ok) m_pose=std::move(pose);
    else m_error="La cible IK ne permet pas de calculer une pose valide.";
    m_poseDirty=false;
}
void StoneColossusGeneratorLabPanel::drawPreview()
{
    ImGui::SetNextWindowViewport(ImGui::GetMainViewport()->ID);
    ImGui::SetNextWindowDockID(m_previewDock,ImGuiCond_Always);
    if(!ImGui::Begin("Apercu du colosse##ColossusLab")) { ImGui::End(); return; }
    ImGui::Combo("Niveau de detail",&m_view.lod,"LOD 0 - proche\0LOD 1 - moyen\0LOD 2 - lointain\0");
    ImGui::Checkbox("Fil de fer",&m_view.wireframe); ImGui::SameLine();
    ImGui::Checkbox("Squelette",&m_view.showBones); ImGui::SameLine();
    ImGui::Checkbox("Sol",&m_view.showGround); ImGui::SameLine();
    ImGui::Checkbox("Normales",&m_view.normals);
    if(ImGui::TreeNode("Tester une jambe par IK"))
    {
        m_poseDirty|=ImGui::Checkbox("Activer le test IK",&m_testIk);
        m_poseDirty|=ImGui::Combo("Jambe",&m_testLeg,"Avant gauche\0Avant droite\0Arriere gauche\0Arriere droite\0");
        m_poseDirty|=ImGui::SliderFloat3("Decalage de cheville",&m_footOffset.x,-.15f,.15f,"%.3f H",ImGuiSliderFlags_AlwaysClamp);
        if(ImGui::Button("Lever le pied")) { m_testIk=true; m_footOffset={0,.08f,.04f}; m_poseDirty=true; }
        ImGui::SameLine();
        if(ImGui::Button("Pose de reference")) { m_testIk=false; m_footOffset={0,0,0}; m_poseDirty=true; }
        ImGui::TextDisabled("H = hauteur du colosse. Ce test n'est pas une animation de marche.");
        ImGui::TreePop();
    }
    if(ImGui::TreeNode("Eclairage"))
    {
        ImGui::SliderFloat("Direction du soleil",&m_view.sunYaw,-180,180,"%.0f deg");
        ImGui::SliderFloat("Elevation du soleil",&m_view.sunElevation,2,89,"%.0f deg");
        ImGui::SliderFloat("Exposition",&m_view.exposure,.2f,3.f,"%.2f");
        ImGui::ColorEdit3("Fond",&m_view.background.x);
        ImGui::TreePop();
    }
    if(ImGui::Button("Recentrer la vue")) { m_view.yaw=35; m_view.pitch=15; m_view.distance=2.8f; }
    ImGui::SameLine(); ImGui::TextDisabled("Glisser : tourner. Molette : zoomer.");
    updatePose();
    const auto available=ImGui::GetContentRegionAvail();
    const float width=(std::max)(1.f,available.x),height=(std::max)(1.f,available.y);
    const auto scale=ImGui::GetIO().DisplayFramebufferScale;
    const float pw=(std::max)(1.f,width*scale.x),ph=(std::max)(1.f,height*scale.y);
    const float renderScale=(std::min)(1.f,1600.f/(std::max)(pw,ph));
    m_view.width=std::clamp(int(pw*renderScale),64,1600);
    m_view.height=std::clamp(int(ph*renderScale),64,1600);
    if(m_asset)
    {
        if(!m_preview.render(m_view,m_pose)) m_error=m_preview.error();
        if(m_preview.texture())
        {
            ImGui::Image(colossusTexture(m_preview.texture()),ImVec2(width,height),ImVec2(0,1),ImVec2(1,0));
            if(ImGui::IsItemHovered())
            {
                const auto& io=ImGui::GetIO();
                if(ImGui::IsMouseDragging(ImGuiMouseButton_Left))
                {
                    m_view.yaw=std::fmod(m_view.yaw-io.MouseDelta.x*.35f,360.f);
                    m_view.pitch=std::clamp(m_view.pitch+io.MouseDelta.y*.35f,-80.f,85.f);
                }
                if(io.MouseWheel!=0) m_view.distance=std::clamp(m_view.distance*std::pow(.88f,io.MouseWheel),1.3f,15.f);
            }
        }
    }
    else ImGui::TextWrapped("Generez le colosse pour examiner sa silhouette, ses LOD et son squelette.");
    ImGui::End();
}
