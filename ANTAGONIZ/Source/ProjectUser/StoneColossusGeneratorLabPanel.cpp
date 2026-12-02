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
    constexpr int levels[]{64,128,256,512};
    int selection=0;
    while(selection<3 && levels[selection+1]<=resolution) ++selection;
    if(!ImGui::Combo("Grille GPU",&selection,"64 x 64 x 64\0" "128 x 128 x 128\0" "256 x 256 x 256\0" "512 x 512 x 512\0")) return false;
    resolution=levels[selection]; return true;
}
}
StoneColossusGeneratorLabPanel::StoneColossusGeneratorLabPanel(StoneColossusGeneratorLabComponent& owner):m_owner(owner) {}
StoneColossusGeneratorLabPanel::~StoneColossusGeneratorLabPanel()
{
    requestCancellation();
    // Both GPU retirement and preview destruction happen on the owning GL
    // thread. Only mesh assembly and file IO run in the CPU worker.
    m_gpu.cancel(); m_gpu.release();
    if(m_job.valid()) m_job.wait();
}
bool StoneColossusGeneratorLabPanel::busy() const { return m_jobKind!=JobKind::None; }
void StoneColossusGeneratorLabPanel::init(GraphicsDataMisc*)
{
    m_generateRequested=m_owner.autoGenerate;
    m_status="Montagne circulaire sur six pattes : un volume GPU, trois LOD et un rig partage.";
}
void StoneColossusGeneratorLabPanel::edited()
{
    ++m_revision; m_dirty=true; m_generationFailed=false; m_lastEdit=ImGui::GetTime();
    if(m_jobKind==JobKind::Generate)
    {
        if(m_cancel) m_cancel->store(true);
        if(m_gpuRunning) m_gpu.cancel();
    }
}
bool StoneColossusGeneratorLabPanel::requestCancellation()
{
    // The CPU worker claims publication with the same atomic phase. Exactly
    // one side can win: -1 cancels before writing; 2 owns file publication.
    if(m_jobKind==JobKind::Export && !m_gpuRunning && m_stage)
    {
        int phase=m_stage->load();
        while(phase>=0 && phase<2)
            if(m_stage->compare_exchange_weak(phase,-1)) break;
        if(phase>=2) return false;
    }
    if(m_cancel) m_cancel->store(true);
    if(m_gpuRunning) m_gpu.cancel();
    return true;
}
void StoneColossusGeneratorLabPanel::cancel()
{
    if(!busy()) return;
    if(!requestCancellation())
    {
        m_status="Ecriture du fichier en cours : attendez la fin de l'export.";
        return;
    }
    m_generateRequested=false; m_generationFailed=true;
    m_status="Annulation demandee : attente du travail en cours.";
}
void StoneColossusGeneratorLabPanel::finishFailure(const std::string& error)
{
    m_jobKind=JobKind::None; m_gpuRunning=false;
    m_cancel.reset(); m_stage.reset(); m_pendingExportPath.clear();
    m_error=error; m_generationFailed=true; m_generateRequested=false;
    m_status="Echec : le dernier modele est conserve.";
}
void StoneColossusGeneratorLabPanel::startCpu(EnduranceColossus::GpuSurface&& surface,
    std::shared_ptr<EnduranceColossus::Colossus> previous)
{
    const auto token=m_cancel;
    const auto stage=m_stage;
    const auto path=m_pendingExportPath;
    m_status=previous?"Preparation de l'export...":"Assemblage des maillages et du rig sur CPU...";
    m_job=std::async(std::launch::async,[surface=std::move(surface),previous,path,token,stage]() mutable {
        Result result;
        try
        {
            auto asset=previous;
            if(!asset)
                asset=std::make_shared<EnduranceColossus::Colossus>(
                    EnduranceColossus::buildColossus(std::move(surface),token.get()));
            if(token->load() || asset->cancelled) { result.cancelled=true; return result; }
            int phase=0;
            if(!stage->compare_exchange_strong(phase,1))
            { result.cancelled=true; return result; }
            if(!EnduranceColossus::validateRig(*asset,result.error)) return result;
            for(const auto& lod:asset->lods) if(lod.vertices.empty() || lod.indices.empty())
                throw std::runtime_error("Le calcul n'a pas produit trois LOD complets.");
            if(token->load()) { result.cancelled=true; return result; }
            phase=1;
            if(!stage->compare_exchange_strong(phase,2))
            { result.cancelled=true; return result; }
            if(!path.empty())
            {
                if(!EnduranceColossus::saveModel(*asset,path,result.error)) return result;
                result.path=path;
            }
            result.asset=std::move(asset); stage->store(3);
        }
        catch(const std::exception& e) { result.error=e.what(); }
        catch(...) { result.error="Erreur inconnue pendant l'assemblage du colosse."; }
        return result;
    });
}
void StoneColossusGeneratorLabPanel::startGenerate(bool exporting)
{
    if(busy()) return;
    if(exporting && std::filesystem::u8path(m_owner.exportPath).extension()!=".glb")
    { m_error="Choisissez un fichier .glb pour conserver le squelette et les trois LOD."; return; }
    try
    {
        m_owner.parameters=EnduranceColossus::sanitize(m_owner.parameters);
        m_cancel=std::make_shared<std::atomic_bool>(false);
        m_stage=std::make_shared<std::atomic_int>(0);
        m_pendingExportPath=exporting?m_owner.exportPath:std::string{};
        m_submittedRevision=m_revision;
        m_jobKind=exporting?JobKind::Export:JobKind::Generate;
        m_jobStarted=ImGui::GetTime(); m_generateRequested=false; m_generationFailed=false;
        m_error.clear();
        if(exporting && !m_dirty && m_asset)
            startCpu(EnduranceColossus::GpuSurface{},m_asset);
        else
        {
            if(!m_gpu.start(m_owner.parameters))
            { finishFailure(m_gpu.error()); return; }
            m_gpuRunning=true;
            m_status="Generation du volume et des trois LOD sur GPU...";
        }
    }
    catch(const std::exception& e)
    {
        if(m_gpuRunning) { m_gpu.cancel(); m_gpu.release(); }
        finishFailure(e.what());
    }
}
void StoneColossusGeneratorLabPanel::poll()
{
    if(m_gpuRunning)
    {
        m_gpu.tick();
        if(m_gpu.busy()) return;
        m_gpuRunning=false;
        const bool cancelled=m_cancel && m_cancel->load();
        if(cancelled || m_revision!=m_submittedRevision)
        {
            EnduranceColossus::GpuSurface discarded;
            if(m_gpu.ready()) m_gpu.takeResult(discarded);
            m_jobKind=JobKind::None; m_cancel.reset(); m_stage.reset(); m_pendingExportPath.clear();
            m_status="Calcul annule. Le dernier modele reste affiche.";
            return;
        }
        EnduranceColossus::GpuSurface surface;
        if(!m_gpu.takeResult(surface))
        {
            finishFailure(m_gpu.error().empty()?"Le calcul GPU n'a pas produit de surface complete.":m_gpu.error());
            return;
        }
        try { startCpu(std::move(surface)); }
        catch(const std::exception& e) { finishFailure(e.what()); return; }
    }
    if(!m_job.valid() || m_job.wait_for(std::chrono::seconds(0))!=std::future_status::ready) return;
    const bool cancelled=m_cancel && m_cancel->load();
    m_jobKind=JobKind::None;
    Result result;
    try { result=m_job.get(); }
    catch(const std::exception& e) { result.error=e.what(); }
    catch(...) { result.error="Erreur inconnue pendant le travail CPU."; }
    m_cancel.reset(); m_stage.reset(); m_pendingExportPath.clear();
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
    // Exporting an already displayed asset does not reallocate its potentially
    // large GPU meshes or reset the inspection pose.
    if(result.asset==m_asset)
    {
        m_error.clear();
        m_status="Modele rigge exporte : "+result.path;
        return;
    }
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
    ImGui::TextWrapped("Montagne presque circulaire portee par six pattes de pierre, attachees sous le massif et en retrait du bord. Les trois LOD partagent le meme rig.");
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
    const double densityMiB=double(p.resolution)*p.resolution*p.resolution*sizeof(float)/(1024.0*1024.0);
    ImGui::Text("Densite : %.0f Mio + maillages et buffers de travail",densityMiB);
    ImGui::TextDisabled("Le volume entier reste sur GPU ; aucune reduction automatique de grille.");
    const auto flags=ImGuiSliderFlags_AlwaysClamp;
    if(ImGui::CollapsingHeader("Silhouette",ImGuiTreeNodeFlags_DefaultOpen))
    {
        changed|=ImGui::SliderFloat("Hauteur totale",&p.height,.25f,10.f,"%.2f m",flags|ImGuiSliderFlags_Logarithmic);
        changed|=ImGui::SliderFloat("Rayon du massif",&p.baseRadius,.75f,1.5f,"%.2f",flags);
        changed|=ImGui::SliderFloat("Hauteur de montagne",&p.mountainHeight,.45f,1.4f,"%.2f",flags);
        changed|=ImGui::SliderFloat("Epaisseur du socle",&p.baseThickness,.12f,.32f,"%.2f",flags);
        changed|=ImGui::SliderFloat("Hauteur des pattes",&p.legHeight,.30f,.85f,"%.2f",flags);
        changed|=ImGui::SliderFloat("Retrait des attaches",&p.legInset,.24f,.45f,"%.2f R",flags);
        changed|=ImGui::SliderFloat("Ecartement des pieds",&p.legSplay,.08f,.32f,"%.2f R",flags);
        const float maxThickness=(std::min)(.22f,p.baseRadius*(p.legInset-.06f)/1.3f);
        changed|=ImGui::SliderFloat("Epaisseur des pattes",&p.legThickness,.06f*p.baseRadius,maxThickness,"%.3f",flags);
        ImGui::TextDisabled("R = rayon du massif. Les attaches restent sous le bord.");
        ImGui::TextDisabled("La hauteur inclut les pieds et le sommet de la montagne.");
    }
    if(ImGui::CollapsingHeader("Geologie",ImGuiTreeNodeFlags_DefaultOpen))
    {
        changed|=ImGui::SliderFloat("Echelle des strates",&p.strataScale,.6f,2.f,"%.2f",flags);
        changed|=ImGui::SliderFloat("Fractures",&p.fractureStrength,0.f,1.5f,"%.2f",flags);
        changed|=ImGui::SliderFloat("Erosion",&p.erosionStrength,0.f,1.5f,"%.2f",flags);
        changed|=ImGui::SliderFloat("Relief fin",&p.detailStrength,0.f,1.5f,"%.2f",flags);
        changed|=ImGui::SliderInt("Octaves de bruit",&p.noiseOctaves,3,8,"%d",flags);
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
        if(m_gpuRunning)
        {
            ImGui::TextWrapped("%s",m_gpu.status().c_str());
            ImGui::ProgressBar(m_gpu.progress(),ImVec2(-1,0),"Volume GPU et marching cubes");
        }
        else
        {
            const char* label=stage<0?"Annulation du travail CPU":stage==0?"Assemblage des maillages et poids":
                stage==1?"Verification du rig":m_jobKind==JobKind::Export?"Ecriture du modele":"Finalisation du modele";
            ImGui::TextUnformatted(label);
            ImGui::ProgressBar(float((std::max)(stage,0))/3.f,ImVec2(-1,0),"Etapes CPU terminees");
        }
        ImGui::Text("Temps ecoule : %.1f s",ImGui::GetTime()-m_jobStarted);
        const bool publishing=m_jobKind==JobKind::Export && !m_gpuRunning && stage>=2;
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
        ImGui::Text("%zu os - %zu chaines IK",m_asset->bones.size(),m_asset->legs.size());
        for(std::size_t i=0;i<EnduranceColossus::LodCount;++i)
            ImGui::Text("LOD %zu : %zu sommets, %zu triangles",i,m_asset->lods[i].vertices.size(),m_asset->lods[i].indices.size()/3);
        ImGui::Text("Generation totale : %.1f ms",m_asset->statistics.generationMilliseconds);
        ImGui::Text("Temps GPU : %.1f ms",m_asset->statistics.gpuMilliseconds);
        ImGui::Text("Pic de memoire GPU : %.1f Mio",double(m_asset->statistics.peakGpuBytes)/(1024.0*1024.0));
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
        const auto ankle=m_asset->legs[std::clamp(m_testLeg,0,int(EnduranceColossus::LegCount)-1)].joints[2];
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
        m_poseDirty|=ImGui::Combo("Jambe",&m_testLeg,"Patte 1\0Patte 2\0Patte 3\0Patte 4\0Patte 5\0Patte 6\0");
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
