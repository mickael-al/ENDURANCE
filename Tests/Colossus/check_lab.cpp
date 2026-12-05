// Real component/panel, generated skinned meshes, GL preview and ImGui.
// Only service discovery and HUD ownership are fixtures.
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>
#include "Behaviour.hpp"
#include "ImguiBlock.hpp"
#include "Engine.hpp"
#include "Hud.hpp"
#include "Debug.hpp"
#include "glcore.hpp"
#include "hv/cpputil/json.hpp"
#include "imgui_internal.h"
#include "ProceduralColossusExport.hpp"
#include "gpu_test_helpers.hpp"
#define private public
#include "StoneColossusGeneratorLab.hpp"
#include "StoneColossusGeneratorLabPanel.hpp"
#undef private

#define __ENGINE_POINTEUR_CLASS__
struct ptrClass { Ge::Hud* hud=nullptr; };
namespace {
const ptrClass* services=nullptr;
unsigned additions=0,removals=0,warnings=0;
}
const ptrClass* Ge::Engine::getPtrClassAddr() { return services; }
Ge::Hud::Hud() : m_gdm(nullptr),m_engineInfo(nullptr),m_console(nullptr),m_io(nullptr) {}
Ge::Hud::~Hud()=default;
bool Ge::Hud::initialize(GraphicsDataMisc*) { return true; }
void Ge::Hud::release() {}
void Ge::Hud::addImgui(ImguiBlock* block)
{ ++additions; m_imguiBlock.push_back(block); block->init(m_gdm); }
void Ge::Hud::removeImgui(ImguiBlock* block)
{ ++removals; m_imguiBlock.erase(std::remove(m_imguiBlock.begin(),m_imguiBlock.end(),block),m_imguiBlock.end()); }
void Ge::Debug::Warn(const char*,...) { ++warnings; }
#include "../../ANTAGONIZ/Source/ProjectUser/StoneColossusGeneratorLab.cpp"
#include "../../ANTAGONIZ/Source/ProjectUser/StoneColossusGeneratorLabPanel.cpp"

namespace {
namespace C=EnduranceColossus;
using Json=nlohmann::json;
void requireLab(bool condition,const std::string& message)
{ if(!condition) throw std::runtime_error(message); }
void waitLab(StoneColossusGeneratorLabPanel& panel)
{
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(240);
    do {
        panel.poll();
        requireLab(std::chrono::steady_clock::now()<deadline,"Colossus Lab operation timed out");
        if(panel.busy()) std::this_thread::sleep_for(std::chrono::milliseconds(2));
    } while(panel.busy());
}
std::vector<std::uint8_t> fileBytes(const std::filesystem::path& path)
{
    std::ifstream input(path,std::ios::binary);
    requireLab(bool(input),"Cannot read file: "+path.string());
    return {std::istreambuf_iterator<char>(input),std::istreambuf_iterator<char>()};
}
std::vector<std::uint8_t> textureBytes(unsigned texture)
{
    requireLab(texture && glIsTexture(texture),"Preview texture missing");
    GLint width=0,height=0;
    glGetTextureLevelParameteriv(texture,0,GL_TEXTURE_WIDTH,&width);
    glGetTextureLevelParameteriv(texture,0,GL_TEXTURE_HEIGHT,&height);
    requireLab(width>0 && height>0,"Preview texture has no storage");
    glBindBuffer(GL_PIXEL_PACK_BUFFER,0);
    glPixelStorei(GL_PACK_ALIGNMENT,1); glPixelStorei(GL_PACK_ROW_LENGTH,0);
    glPixelStorei(GL_PACK_SKIP_PIXELS,0); glPixelStorei(GL_PACK_SKIP_ROWS,0);
    std::vector<std::uint8_t> result(std::size_t(width)*height*4);
    glGetTextureImage(texture,0,GL_RGBA,GL_UNSIGNED_BYTE,GLsizei(result.size()),result.data());
    return result;
}
void dumpPreview(const C::StoneColossusPreview& preview,const char* name)
{
    const char* folder=std::getenv("ENDURANCE_COLOSSUS_CAPTURE_DIR");
    if(!folder || !*folder) return;
    std::filesystem::create_directories(folder);
    const auto bytes=textureBytes(preview.texture());
    std::ofstream output(std::filesystem::path(folder)/(std::string(name)+".ppm"),std::ios::binary);
    output<<"P6\n"<<preview.width()<<' '<<preview.height()<<"\n255\n";
    for(int y=preview.height()-1;y>=0;--y) for(int x=0;x<preview.width();++x)
        output.write(reinterpret_cast<const char*>(bytes.data()+(std::size_t(y)*preview.width()+x)*4),3);
}
void frame(StoneColossusGeneratorLabPanel& panel,ImVec2 size={1400,1000},bool moved=false)
{
    auto& io=ImGui::GetIO(); io.DisplaySize=size;
    ImGui::NewFrame();
    auto* main=ImGui::GetMainViewport();
    if(moved) { main->Pos={120,70}; main->WorkPos={120,95}; main->WorkSize={size.x,size.y-25}; }
    panel.render(nullptr); ImGui::Render();
    requireLab(ImGui::GetDrawData()->TotalVtxCount>0,"Colossus Lab rendered no widgets");
}
void checkSettings()
{
    std::unique_ptr<Behaviour> registered(FACTORY(Behaviour).create("StoneColossusGeneratorLabComponent"));
    requireLab(bool(registered),"Colossus Lab absent from factory");
    StoneColossusGeneratorLabComponent settings;
    requireLab(settings.parameters.height==1 && settings.parameters.resolution==512,"Default settings are not one metre / 512^3");
    settings.parameters.seed=1234; settings.parameters.resolution=128;
    settings.parameters.baseRadius=1.2f; settings.parameters.fractureStrength=.4f;
    settings.exportPath="../custom/colossus.glb"; settings.autoGenerate=false; settings.showWindow=false;
    const auto saved=settings.serialize(); const auto json=Json::parse(saved);
    for(const char* name:{"seed","height","resolution","baseRadius","mountainHeight","baseThickness","legHeight","legThickness",
                         "legInset","legSplay","strataScale","fractureStrength","erosionStrength","detailStrength","noiseOctaves","rockLow","rockHigh"})
        requireLab(json.at("parameters").contains(name),std::string("Missing serialized parameter: ")+name);
    StoneColossusGeneratorLabComponent restored; restored.load(saved);
    requireLab(Json::parse(restored.serialize())==json,"Scene round trip changed controls");
    StoneColossusGeneratorLabComponent legacy; const auto defaults=Json::parse(legacy.serialize());
    legacy.load("{}"); requireLab(Json::parse(legacy.serialize())==defaults,"Empty scene lost defaults");
    restored.load("{\"parameters\":{\"height\":-100,\"resolution\":2000000}}");
    requireLab(restored.parameters.height>0 && restored.parameters.resolution<=512,"Scene load accepted unsafe settings");
    const auto count=warnings; restored.load("{not valid json}");
    requireLab(warnings>count,"Invalid scene silently accepted");
    if(const char* path=std::getenv("ENDURANCE_COLOSSUS_SCENE"))
    {
        std::ifstream input(path); Json scene; input>>scene;
        const auto& script=scene.at("emptyData").at(0).at("scripts").at(0);
        requireLab(script.at("pathName")=="StoneColossusGeneratorLabComponent","Scene references wrong component");
        StoneColossusGeneratorLabComponent fromScene; fromScene.load(script.at("data").get<std::string>());
        requireLab(fromScene.parameters.height==1 && fromScene.parameters.resolution==512,"Scene defaults are not one metre / 512^3");
    }
    std::cout<<"PASS scene registration, settings persistence, bounds and 1 m defaults\n"<<std::flush;
}
void checkGlState(C::StoneColossusPreview& preview,const C::PreviewSettings& settings,
                  const C::Colossus& asset,const C::Pose& pose)
{
    GLuint pbo=0,vao=0,texture=0,sampler=0;
    glCreateBuffers(1,&pbo); glNamedBufferData(pbo,256,nullptr,GL_STATIC_DRAW);
    glCreateVertexArrays(1,&vao); glBindVertexArray(vao);
    glCreateTextures(GL_TEXTURE_2D,1,&texture); glTextureStorage2D(texture,1,GL_RGBA8,2,2);
    glCreateSamplers(1,&sampler); glBindSampler(0,sampler);
    glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D,texture); glActiveTexture(GL_TEXTURE3);
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER,pbo); glBindBuffer(GL_PIXEL_PACK_BUFFER,pbo);
    glPixelStorei(GL_UNPACK_ALIGNMENT,8); glPixelStorei(GL_UNPACK_ROW_LENGTH,11);
    glPixelStorei(GL_PACK_ALIGNMENT,8); glPixelStorei(GL_PACK_ROW_LENGTH,11);
    glViewport(11,12,13,14); glScissor(1,2,3,4); glEnable(GL_SCISSOR_TEST);
    glEnable(GL_RASTERIZER_DISCARD); glDisable(GL_DEPTH_TEST); glDepthMask(GL_FALSE);
    glDepthFunc(GL_GREATER); glDepthRange(.2,.8); glClipControl(GL_UPPER_LEFT,GL_ZERO_TO_ONE);
    glPolygonMode(GL_FRONT_AND_BACK,GL_LINE); glColorMaski(0,GL_FALSE,GL_TRUE,GL_FALSE,GL_FALSE);
    glEnablei(GL_BLEND,0); glEnable(GL_CULL_FACE); glCullFace(GL_FRONT); glFrontFace(GL_CW);
    requireLab(preview.upload(asset),"Upload with hostile HUD state failed: "+preview.error());
    auto view=settings; view.yaw+=7;
    requireLab(preview.render(view,pose),"Draw with hostile HUD state failed: "+preview.error());
    GLint current=0; std::array<GLint,4> viewport{};
    glGetIntegerv(GL_VIEWPORT,viewport.data()); requireLab(viewport==std::array<GLint,4>{{11,12,13,14}},"Preview leaked viewport");
    glGetIntegerv(GL_ACTIVE_TEXTURE,&current); requireLab(current==GL_TEXTURE3,"Preview leaked active texture");
    glGetIntegerv(GL_VERTEX_ARRAY_BINDING,&current); requireLab(GLuint(current)==vao,"Preview leaked VAO");
    glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING,&current); requireLab(GLuint(current)==pbo,"Preview leaked upload buffer");
    glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING,&current); requireLab(GLuint(current)==pbo,"Preview leaked readback buffer");
    glGetIntegerv(GL_UNPACK_ROW_LENGTH,&current); requireLab(current==11,"Preview leaked unpack row stride");
    glGetIntegerv(GL_PACK_ROW_LENGTH,&current); requireLab(current==11,"Preview leaked pack row stride");
    glGetIntegerv(GL_DEPTH_FUNC,&current); requireLab(current==GL_GREATER,"Preview leaked depth function");
    GLboolean flag; glGetBooleanv(GL_DEPTH_WRITEMASK,&flag); requireLab(flag==GL_FALSE,"Preview leaked depth mask");
    std::array<GLboolean,4> color{}; glGetBooleani_v(GL_COLOR_WRITEMASK,0,color.data());
    requireLab(color==std::array<GLboolean,4>{{GL_FALSE,GL_TRUE,GL_FALSE,GL_FALSE}},"Preview leaked color mask");
    glGetIntegerv(GL_CULL_FACE_MODE,&current); requireLab(current==GL_FRONT && glIsEnabled(GL_CULL_FACE),"Preview leaked cull mode");
    glGetIntegerv(GL_FRONT_FACE,&current); requireLab(current==GL_CW,"Preview leaked front winding");
    glGetIntegerv(GL_CLIP_ORIGIN,&current); requireLab(current==GL_UPPER_LEFT,"Preview leaked clip origin");
    glGetIntegerv(GL_CLIP_DEPTH_MODE,&current); requireLab(current==GL_ZERO_TO_ONE,"Preview leaked depth convention");
    requireLab(glIsEnabled(GL_SCISSOR_TEST) && glIsEnabled(GL_RASTERIZER_DISCARD) && !glIsEnabled(GL_DEPTH_TEST),"Preview leaked raster capabilities");
    glGetIntegeri_v(GL_SAMPLER_BINDING,0,&current); requireLab(GLuint(current)==sampler,"Preview leaked sampler");
    glActiveTexture(GL_TEXTURE0); glGetIntegerv(GL_TEXTURE_BINDING_2D,&current); requireLab(GLuint(current)==texture,"Preview leaked binding");
    glBindSampler(0,0); glBindTexture(GL_TEXTURE_2D,0); glBindVertexArray(0);
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER,0); glBindBuffer(GL_PIXEL_PACK_BUFFER,0);
    glPixelStorei(GL_UNPACK_ALIGNMENT,4); glPixelStorei(GL_UNPACK_ROW_LENGTH,0);
    glPixelStorei(GL_PACK_ALIGNMENT,4); glPixelStorei(GL_PACK_ROW_LENGTH,0);
    glDisable(GL_SCISSOR_TEST); glDisable(GL_RASTERIZER_DISCARD); glDisablei(GL_BLEND,0);
    glDisable(GL_CULL_FACE); glCullFace(GL_BACK); glFrontFace(GL_CCW);
    glColorMaski(0,GL_TRUE,GL_TRUE,GL_TRUE,GL_TRUE); glDepthMask(GL_TRUE); glDepthFunc(GL_LESS);
    glDepthRange(0,1); glClipControl(GL_LOWER_LEFT,GL_NEGATIVE_ONE_TO_ONE); glPolygonMode(GL_FRONT_AND_BACK,GL_FILL);
    glDeleteTextures(1,&texture); glDeleteSamplers(1,&sampler); glDeleteVertexArrays(1,&vao); glDeleteBuffers(1,&pbo);
    requireLab(glGetError()==GL_NO_ERROR,"Preview produced a GL error under hostile state");
}
void captureHero()
{
    if(!std::getenv("ENDURANCE_COLOSSUS_CAPTURE_DIR")) return;
    C::Params params;
    const char* resolution=std::getenv("ENDURANCE_COLOSSUS_CAPTURE_RESOLUTION");
    params.resolution=resolution?std::atoi(resolution):128;
    const auto asset=ColossusTests::generate(params); C::Pose rest;
    requireLab(C::restPose(asset,rest),"Hero rig failed");
    C::StoneColossusPreview preview;
    requireLab(preview.upload(asset),"Hero upload failed: "+preview.error());
    C::PreviewSettings view; view.width=1200; view.height=1000; view.yaw=40; view.pitch=16;
    requireLab(preview.render(view,rest),"Hero render failed"); dumpPreview(preview,"colossus-default-lod0");
    view.lod=2; requireLab(preview.render(view,rest),"Hero LOD2 failed"); dumpPreview(preview,"colossus-default-lod2");
    view.lod=0; view.yaw=-140; requireLab(preview.render(view,rest),"Hero rear failed"); dumpPreview(preview,"colossus-rear-lod0");
    view.yaw=40; view.pitch=73; view.showGround=false;
    requireLab(preview.render(view,rest),"Hero top failed"); dumpPreview(preview,"colossus-top-lod0");
    view.pitch=-18;
    requireLab(preview.render(view,rest),"Hero underside failed"); dumpPreview(preview,"colossus-underside-lod0");
    view.pitch=16; view.showGround=true; view.showBones=true;
    C::Pose posed; const auto ankle=asset.legs[1].joints[2];
    requireLab(C::solveLegPose(asset,1,glm::vec3(rest.global[ankle][3])+glm::vec3(0,.07f,.05f),posed),"Hero IK failed");
    requireLab(preview.render(view,posed),"Hero posed render failed"); dumpPreview(preview,"colossus-ik-skeleton");
    std::cout<<"PASS GPU captures: default LOD0/LOD2, rear and IK skeleton\n"<<std::flush;
}
void runLab()
{
    ImGui::CreateContext();
    struct ReleaseContext { ~ReleaseContext() { ImGui::DestroyContext(); } } context;
    auto& io=ImGui::GetIO(); io.IniFilename=nullptr; io.ConfigFlags|=ImGuiConfigFlags_DockingEnable;
    io.DisplaySize={1400,1000}; io.DeltaTime=1.f/60.f;
    unsigned char* font=nullptr; int fw=0,fh=0; io.Fonts->GetTexDataAsRGBA32(&font,&fw,&fh);
    checkSettings();
    Ge::Hud hud; ptrClass pc{&hud}; StoneColossusGeneratorLabComponent owner;
    owner.autoGenerate=false; owner.parameters.resolution=64;
    owner.exportPath="../baked/colossus.glb";
    const auto path=std::filesystem::u8path(owner.exportPath);
    std::filesystem::create_directories(path.parent_path());
    { std::ofstream sentinel(path); sentinel<<"Old asset must survive preview work."; }
    const auto original=fileBytes(path);
    owner.start(); requireLab(!owner.m_panel && !owner.m_error.empty(),"Missing HUD not reported"); owner.stop();
    services=&pc; owner.start(); owner.start();
    requireLab(owner.m_panel && hud.m_imguiBlock.size()==1 && additions==2 && removals==1,"Repeated Play duplicated panel");
    auto& panel=*owner.m_panel;
    panel.startGenerate(false);
    requireLab(panel.busy() && panel.m_gpuRunning,"Generation did not start its GPU job");
    requireLab(!panel.m_asset,"GPU start published a partial preview");
    waitLab(panel);
    requireLab(!panel.busy() && panel.m_asset && panel.m_error.empty(),"Generation failed: "+panel.m_error);
    requireLab(fileBytes(path)==original,"Preview overwrote export");
    panel.updatePose(); auto& preview=panel.m_preview;
    C::PreviewSettings view; view.width=view.height=640; view.showGround=false;
    requireLab(preview.render(view,panel.m_pose),"Real mesh render failed: "+preview.error());
    const auto first=textureBytes(preview.texture());
    std::size_t coverage=0;
    for(std::size_t i=0;i<first.size();i+=4)
        if(first[i]!=first[0] || first[i+1]!=first[1] || first[i+2]!=first[2]) ++coverage;
    requireLab(coverage>10000,"Preview is empty or too small");
    GLuint cacheQuery=0; glGenQueries(1,&cacheQuery);
    glBeginQuery(GL_PRIMITIVES_GENERATED,cacheQuery);
    const bool cached=preview.render(view,panel.m_pose);
    glEndQuery(GL_PRIMITIVES_GENERATED);
    GLuint64 emitted=1; glGetQueryObjectui64v(cacheQuery,GL_QUERY_RESULT,&emitted); glDeleteQueries(1,&cacheQuery);
    requireLab(cached && emitted==0 && textureBytes(preview.texture())==first,
        "Unchanged cached frame redraws geometry or changes its texture");
    const auto asset=panel.m_asset;
    for(int lod=1;lod<3;++lod)
    { view.lod=lod; requireLab(preview.render(view,panel.m_pose) && textureBytes(preview.texture())!=first,"LOD selection has no effect"); }
    view.lod=0; view.normals=true;
    requireLab(preview.render(view,panel.m_pose) && textureBytes(preview.texture())!=first,"Normal display has no effect"); view.normals=false;
    panel.m_testIk=true; panel.m_testLeg=1; panel.m_footOffset={0,.09f,.06f}; panel.m_poseDirty=true; panel.updatePose();
    requireLab(preview.render(view,panel.m_pose) && textureBytes(preview.texture())!=first,"GPU skinning does not respond to IK");
    requireLab(panel.m_asset==asset,"Pose/LOD edit regenerated geometry");
    panel.m_testIk=false; panel.m_poseDirty=true; panel.updatePose();
    checkGlState(preview,view,*asset,panel.m_pose);
    std::cout<<"PASS async GPU publication, actual three-LOD GPU rendering, IK and GL state restoration\n"<<std::flush;

    owner.parameters.seed+=19; panel.startGenerate(false); panel.edited(); waitLab(panel);
    requireLab(panel.m_asset==asset && panel.m_dirty,"Stale revision published");
    panel.startGenerate(false); waitLab(panel);
    requireLab(panel.m_asset!=asset && panel.m_error.empty(),"Generation did not recover after stale revision");
    const auto current=panel.m_asset;
    panel.edited(); panel.startGenerate(false); panel.cancel(); waitLab(panel);
    requireLab(panel.m_asset==current,"Cancellation replaced asset");
    owner.parameters.seed+=41; panel.edited(); panel.startGenerate(true); waitLab(panel);
    requireLab(panel.m_error.empty() && fileBytes(path)!=original,"GPU generation + explicit export failed: "+panel.m_error);
    // Export the cached valid asset again to observe the non-cancellable publication
    // boundary without requiring any timing assumption about GPU completion.
    panel.startGenerate(true);
    requireLab(panel.m_job.valid() && !panel.m_gpuRunning,"Clean export did not reuse the completed GPU mesh");
    const auto publicationDeadline=std::chrono::steady_clock::now()+std::chrono::seconds(240);
    while(panel.m_stage->load()<2 && panel.m_job.wait_for(std::chrono::milliseconds(2))!=std::future_status::ready)
        requireLab(std::chrono::steady_clock::now()<publicationDeadline,"Export did not reach publication");
    requireLab(panel.m_stage->load()>=2,"Export failed before publication boundary");
    const auto publicationToken=panel.m_cancel;
    panel.cancel();
    requireLab(!publicationToken->load() && !panel.m_generationFailed,
        "Cancel during file publication incorrectly reported an aborted export");
    waitLab(panel);
    requireLab(panel.m_error.empty() && fileBytes(path)!=original,"Explicit export failed: "+panel.m_error);
    const auto exported=fileBytes(path);
    const auto exportedAsset=panel.m_asset;
    // Race a real cached-asset export against cancellation. The worker's atomic
    // publication boundary must either prevent every file write or reject cancel.
    owner.exportPath="../baked/cancel-race.glb";
    const auto racePath=std::filesystem::u8path(owner.exportPath);
    requireLab(!std::filesystem::exists(racePath),"Cancellation race fixture already exists");
    panel.startGenerate(true);
    requireLab(panel.m_job.valid() && !panel.m_gpuRunning,"Cancellation race did not use cached geometry");
    const auto raceToken=panel.m_cancel;
    panel.cancel();
    const bool cancellationWon=raceToken->load();
    waitLab(panel);
    if(cancellationWon)
        requireLab(!std::filesystem::exists(racePath),"Acknowledged cancellation still published an export");
    else
        requireLab(panel.m_error.empty() && fileBytes(racePath)==exported,
            "Publication won cancellation race without a complete export");
    requireLab(panel.m_asset==exportedAsset,"Cached export cancellation replaced geometry");
    owner.exportPath=path.u8string();
    owner.parameters.resolution=512; owner.parameters.seed+=7;
    panel.edited(); panel.startGenerate(true); panel.cancel(); waitLab(panel);
    requireLab(fileBytes(path)==exported && panel.m_asset==exportedAsset,"Cancelled export replaced file/preview");
    owner.parameters.resolution=64; owner.exportPath="../directory.glb"; std::filesystem::create_directory(owner.exportPath);
    panel.startGenerate(true); waitLab(panel);
    requireLab(!panel.m_error.empty() && std::filesystem::is_directory(owner.exportPath),"Export to directory succeeded");
    owner.exportPath=path.u8string(); panel.startGenerate(false); waitLab(panel);
    requireLab(panel.m_error.empty(),"Successful retry kept stale error");
    std::cout<<"PASS stale revisions, cancellation, explicit export and safe failures\n"<<std::flush;

    for(int i=0;i<6;++i)
    {
        frame(panel,i<3?ImVec2(1400,1000):ImVec2(1920,1080),i>=3);
        const auto* main=ImGui::GetMainViewport();
        const auto* host=ImGui::FindWindowByName("Stone Colossus Generator Lab");
        requireLab(host && host->Viewport==main && host->Pos.x==main->WorkPos.x && host->Pos.y==main->WorkPos.y &&
            host->Size.x==main->WorkSize.x && host->Size.y==main->WorkSize.y,"Lab did not follow main work area");
        for(const char* name:{"Reglages##ColossusLab","Apercu du colosse##ColossusLab"})
        {
            const auto* child=ImGui::FindWindowByName(name);
            requireLab(child && child->DockId && child->Viewport==main && child->DockNode &&
                (child->DockNode->MergedFlags&ImGuiDockNodeFlags_NoUndocking),"Child escaped main dockspace");
        }
    }
    requireLab(glGetError()==GL_NO_ERROR,"GL error from panel render/resize");
    const GLuint texture=preview.texture(); owner.parameters.resolution=512; panel.edited(); panel.startGenerate(false); owner.stop();
    requireLab(!owner.m_panel && hud.m_imguiBlock.empty() && !glIsTexture(texture),"Stop leaked panel, worker or texture");
    requireLab(fileBytes(path)==exported,"Stop changed exported asset"); owner.stop();
    owner.parameters.resolution=64; owner.autoGenerate=true; owner.start();
    auto& reopened=*owner.m_panel; frame(reopened); waitLab(reopened);
    requireLab(reopened.m_asset && reopened.m_error.empty(),"Automatic preview failed after reopen");
    requireLab(fileBytes(path)==exported,"Reopening wrote an asset"); owner.stop(); services=nullptr;
    requireLab(hud.m_imguiBlock.empty() && additions==removals && glGetError()==GL_NO_ERROR,"Lab ownership/GL shutdown failure");
    std::cout<<"PASS editor widgets, resize, reopen, worker join and resource release\n"<<std::flush;
    captureHero();
}
}
extern "C" int colossus_lab_tests()
{
    try {
        glewExperimental=GL_TRUE; const auto status=glewInit();
        requireLab(status==GLEW_OK || status==GLEW_ERROR_NO_GLX_DISPLAY,"GLEW initialization failed");
        while(glGetError()!=GL_NO_ERROR) {}
        runLab(); return 0;
    } catch(const std::exception& error) { std::cerr<<"FAIL Colossus Lab: "<<error.what()<<'\n'; return 1; }
}
