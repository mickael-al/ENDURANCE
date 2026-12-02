#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "StoneColossusGeneratorLab.hpp"
#define CLEAR_REGISTRY
#include "StoneColossusGeneratorLabPanel.hpp"
#include "Engine.hpp"
#include "PointeurClass.hpp"
#include "Hud.hpp"
#include "Debug.hpp"
// Match the engine's guarded glm::vec3 JSON representation.
#ifndef VEC3_JS
#define VEC3_JS
JS_OBJ_EXT(glm::vec3,x,y,z);
#endif
JS_OBJ_EXT(EnduranceColossus::Params,seed,height,resolution,baseRadius,mountainHeight,
    baseThickness,legHeight,legThickness,legInset,legSplay,strataScale,fractureStrength,
    erosionStrength,detailStrength,noiseOctaves,rockLow,rockHigh);
REGISTER(Behaviour,StoneColossusGeneratorLabComponent,parameters,exportPath,autoGenerate,showWindow);
StoneColossusGeneratorLabComponent::StoneColossusGeneratorLabComponent()=default;
StoneColossusGeneratorLabComponent::~StoneColossusGeneratorLabComponent() { stop(); }
void StoneColossusGeneratorLabComponent::start()
{
    stop(); m_error.clear();
    m_pc=Ge::Engine::getPtrClassAddr();
    if(!m_pc || !m_pc->hud)
    { m_error="Stone Colossus Generator Lab requires the ImGui HUD."; return; }
    m_panel=std::make_unique<StoneColossusGeneratorLabPanel>(*this);
    m_pc->hud->addImgui(m_panel.get());
}
void StoneColossusGeneratorLabComponent::stop()
{
    if(m_panel && m_pc && m_pc->hud) m_pc->hud->removeImgui(m_panel.get());
    m_panel.reset(); // Cancel/join CPU work before releasing the GL context.
    m_pc=nullptr;
}
void StoneColossusGeneratorLabComponent::onGUI()
{
    ImGui::TextUnformatted("Colosse de pierre - laboratoire de generation");
    ImGui::Checkbox("Afficher le laboratoire",&showWindow);
    ImGui::TextWrapped("Ouvrez StoneColossusGeneratorLab.scene puis lancez Play. Une montagne sur six pattes est generee dans un volume GPU de 512 x 512 x 512 par defaut. Trois LOD partagent un rig IK. Hauteur de reference : 1 metre.");
    if(!m_error.empty()) ImGui::TextWrapped("%s",m_error.c_str());
}
std::string StoneColossusGeneratorLabComponent::serialize()
{
    parameters=EnduranceColossus::sanitize(parameters);
    return JS::serializeStruct(*this);
}
void StoneColossusGeneratorLabComponent::load(std::string data)
{
    JS::ParseContext context(data);
    if(context.parseTo(*this)!=JS::Error::NoError)
        Ge::Debug::Warn("Invalid StoneColossusGeneratorLabComponent settings.");
    parameters=EnduranceColossus::sanitize(parameters);
}
