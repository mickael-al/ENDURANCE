// Real authoring component/panel, generation, export and GL preview. Only HUD
// ownership and the engine service locator are narrow boundary fixtures.
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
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
#define private public
#include "MeteoriteGeneratorLab.hpp"
#include "MeteoriteGeneratorLabPanel.hpp"
#undef private
#define __ENGINE_POINTEUR_CLASS__
struct ptrClass { Ge::Hud* hud=nullptr; };
namespace { const ptrClass* services=nullptr;unsigned additions=0,removals=0; }
const ptrClass* Ge::Engine::getPtrClassAddr() { return services; }
Ge::Hud::Hud():m_gdm(nullptr),m_engineInfo(nullptr),m_console(nullptr),m_io(nullptr) {}
Ge::Hud::~Hud()=default;
bool Ge::Hud::initialize(GraphicsDataMisc*) { return true; }
void Ge::Hud::release() {}
void Ge::Hud::addImgui(ImguiBlock* block) { ++additions;m_imguiBlock.push_back(block);block->init(m_gdm); }
void Ge::Hud::removeImgui(ImguiBlock* block)
{ ++removals;m_imguiBlock.erase(std::remove(m_imguiBlock.begin(),m_imguiBlock.end(),block),m_imguiBlock.end()); }
void Ge::Debug::Warn(const char*,...) {}
#include "../../ANTAGONIZ/Source/ProjectUser/MeteoriteGeneratorLab.cpp"
#include "../../ANTAGONIZ/Source/ProjectUser/MeteoriteGeneratorLabPanel.cpp"

namespace
{
void check(bool v,const std::string& why) { if(!v) throw std::runtime_error(why); }
void wait(MeteoriteGeneratorLabPanel& panel)
{
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(60);
    do {
        panel.poll();check(std::chrono::steady_clock::now()<deadline,"Worker timeout");
        if(panel.busy()) std::this_thread::sleep_for(std::chrono::milliseconds(2));
    } while(panel.busy());
}
void frame(MeteoriteGeneratorLabPanel& panel,ImVec2 size={1400,1000})
{
    ImGui::GetIO().DisplaySize=size;ImGui::NewFrame();panel.render(nullptr);ImGui::Render();
    check(ImGui::GetDrawData()->TotalVtxCount>0,"Lab produced no widgets");
}
std::vector<char> bytes(const std::filesystem::path& path)
{ std::ifstream f(path,std::ios::binary);return {std::istreambuf_iterator<char>(f),std::istreambuf_iterator<char>()}; }
void capture(EnduranceMoon::MoonMeshPreview& preview,const char* name)
{
    const char* folder=std::getenv("ENDURANCE_METEORITE_CAPTURE_DIR");if(!folder || !*folder) return;
    std::filesystem::create_directories(folder);
    glBindBuffer(GL_PIXEL_PACK_BUFFER,0);glPixelStorei(GL_PACK_ALIGNMENT,1);
    glPixelStorei(GL_PACK_ROW_LENGTH,0);glPixelStorei(GL_PACK_SKIP_PIXELS,0);glPixelStorei(GL_PACK_SKIP_ROWS,0);
    std::vector<unsigned char> data(std::size_t(preview.width())*preview.height()*4);
    glGetTextureImage(preview.texture(),0,GL_RGBA,GL_UNSIGNED_BYTE,GLsizei(data.size()),data.data());
    std::ofstream out(std::filesystem::path(folder)/(std::string(name)+".ppm"),std::ios::binary);
    out<<"P6\n"<<preview.width()<<' '<<preview.height()<<"\n255\n";
    for(int y=preview.height()-1;y>=0;--y) for(int x=0;x<preview.width();++x)
        out.write(reinterpret_cast<char*>(data.data()+(std::size_t(y)*preview.width()+x)*4),3);
}
void run()
{
    auto* context=ImGui::CreateContext();
    auto& io=ImGui::GetIO();io.ConfigFlags|=ImGuiConfigFlags_DockingEnable;io.IniFilename=nullptr;
    unsigned char* pixels=nullptr;int w=0,h=0;io.Fonts->GetTexDataAsRGBA32(&pixels,&w,&h);
    io.DeltaTime=1.f/60;
    Ge::Hud hud;ptrClass pc{&hud};services=&pc;
    {
        std::unique_ptr<Behaviour> made(FACTORY(Behaviour).create("MeteoriteGeneratorLabComponent"));
        check(bool(made),"Component missing from Factory");
        MeteoriteGeneratorLabComponent owner;owner.autoGenerate=false;owner.parameters.subdivisions=4;
        owner.parameters.seed=1234;owner.parameters.diameter=30;
        const auto serialized=owner.serialize();MeteoriteGeneratorLabComponent restored;restored.load(serialized);
        check(nlohmann::json::parse(serialized)==nlohmann::json::parse(restored.serialize()),"Settings roundtrip changed values");
        restored.load("{\"parameters\":{\"subdivisions\":100,\"diameter\":-1}}");
        check(restored.parameters.subdivisions<=7 && restored.parameters.diameter>0,"Unsafe geometry parameters accepted");
        if(const auto scenePath=std::getenv("ENDURANCE_METEORITE_SCENE"))
        {
            std::ifstream file(scenePath);nlohmann::json scene;file>>scene;
            const auto& script=scene.at("emptyData").at(0).at("scripts").at(0);
            check(script.at("pathName")=="MeteoriteGeneratorLabComponent","Scene references wrong component");
            MeteoriteGeneratorLabComponent initial;initial.load(script.at("data").get<std::string>());
            check(initial.parameters.diameter==20 && initial.parameters.subdivisions==6,"Scene defaults wrong");
            MeteoriteGeneratorLabComponent defaults;
            check(nlohmann::json::parse(initial.serialize())["parameters"]==nlohmann::json::parse(defaults.serialize())["parameters"],"Scene parameters drifted from generator defaults");
        }
        owner.exportPath="../meteor-test.glb";owner.start();check(owner.m_panel && additions==1,"Panel not registered");
        auto& panel=*owner.m_panel;
        panel.startJob(false);check(panel.busy(),"Generate did not create asynchronous job");wait(panel);
        check(panel.m_asset && panel.m_error.empty() && !panel.m_dirty,"Generation/preview failed: "+panel.m_error);
        check(!std::filesystem::exists(owner.exportPath),"Preview wrote an export");
        const auto initial=panel.m_asset;
        for(int lod=0;lod<3;++lod)
        {
            panel.m_lod=lod;check(panel.uploadLod(),"LOD upload failed");
            panel.m_view.width=512;panel.m_view.height=512;
            check(panel.m_preview.render(panel.m_view),"LOD rendering failed");
            const auto mesh=(*panel.m_previews)[lod];
            check(!mesh.indices.empty(),"Preview LOD empty");
            for(const auto& v:mesh.vertices) check(std::abs(v.position.x)<=1.001f && std::abs(v.position.y)<=1.001f && std::abs(v.position.z)<=1.001f,"Preview normalization lost scale");
        }
        check(panel.m_asset==initial,"LOD change regenerated model");
        panel.startJob(true);wait(panel);
        check(panel.m_error.empty() && panel.m_asset==initial,"Unchanged export did not reuse geometry");
        const auto exported=bytes(owner.exportPath);check(exported.size()>100 && exported[0]=='g' && exported[1]=='l',"GLB export missing");
        ++owner.parameters.seed;panel.edited();panel.startJob(false);panel.cancel();wait(panel);
        check(panel.m_asset==initial && panel.m_dirty,"Cancelled generation replaced last good model");
        check(bytes(owner.exportPath)==exported,"Cancellation modified export");
        panel.startJob(false);++owner.parameters.seed;panel.edited();wait(panel);
        check(panel.m_asset==initial,"Stale worker replaced current model");
        panel.startJob(false);wait(panel);check(panel.m_asset!=initial && panel.m_error.empty(),"Generation retry failed");
        const auto beforeFailure=panel.m_asset;
        owner.exportPath="../blocked.glb";std::filesystem::create_directory(owner.exportPath);
        panel.startJob(true);wait(panel);
        check(!panel.m_error.empty() && panel.m_asset==beforeFailure,"Failed export lost last good model");
        owner.exportPath="../meteor-test.glb";
        panel.startJob(false);wait(panel);
        for(int i=0;i<5;++i) frame(panel,i<3?ImVec2(1400,1000):ImVec2(1700,1100));
        for(const auto* name:{"Reglages##MeteoriteLab","Meteorite 3D##MeteoriteLab"})
        {
            const auto* child=ImGui::FindWindowByName(name);
            check(child && child->DockId && child->DockNode &&
                (child->DockNode->MergedFlags&ImGuiDockNodeFlags_NoUndocking),"Panel escaped dockspace");
        }
        if(std::getenv("ENDURANCE_METEORITE_CAPTURE_DIR"))
        {
            owner.parameters=EnduranceMeteorite::Params{};panel.edited();panel.m_lod=0;
            panel.startJob(false);wait(panel);check(panel.m_error.empty(),panel.m_error);
            panel.m_view.width=1100;panel.m_view.height=1000;
            check(panel.m_preview.render(panel.m_view),"Default capture failed");capture(panel.m_preview,"meteorite-default");
            ++owner.parameters.seed;panel.edited();panel.startJob(false);wait(panel);
            check(panel.m_preview.render(panel.m_view),"Variant capture failed");capture(panel.m_preview,"meteorite-variant");
        }
        const auto texture=panel.m_preview.texture();panel.edited();panel.startJob(false);owner.stop();
        check(!owner.m_panel && hud.m_imguiBlock.empty() && !glIsTexture(texture),"Stop leaked preview, worker or panel");
        owner.autoGenerate=true;owner.parameters.subdivisions=4;owner.start();
        for(unsigned i=0;i<1000 && !owner.m_panel->m_asset;++i) { frame(*owner.m_panel);std::this_thread::sleep_for(std::chrono::milliseconds(2)); }
        wait(*owner.m_panel);check(bool(owner.m_panel->m_asset),"Automatic generation failed after reopen");owner.stop();
        check(additions==removals && glGetError()==GL_NO_ERROR,"Resource shutdown imbalance/GL error");
    }
    services=nullptr;ImGui::DestroyContext(context);
    std::cout<<"PASS meteorite laboratory: Factory/settings, async generation, 3 LOD preview, cancellation/stale result, cached GLB export, dock/resize and resource cleanup\n";
}
}
extern "C" int meteorite_lab_tests()
{
    try {
        glewExperimental=GL_TRUE;const auto status=glewInit();
        check(status==GLEW_OK || status==GLEW_ERROR_NO_GLX_DISPLAY,"GLEW initialization failed");
        while(glGetError()!=GL_NO_ERROR) {}
        run();return 0;
    } catch(const std::exception& e) { std::cerr<<"FAIL meteorite lab: "<<e.what()<<'\n';return 1; }
}
