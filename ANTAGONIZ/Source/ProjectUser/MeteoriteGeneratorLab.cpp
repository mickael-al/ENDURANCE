#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "MeteoriteGeneratorLab.hpp"
#define CLEAR_REGISTRY
#include "MeteoriteGeneratorLabPanel.hpp"
#include "Engine.hpp"
#include "PointeurClass.hpp"
#include "Hud.hpp"
#include "Debug.hpp"

// Match the guarded vec3 representation used by the engine scene serializer.
#ifndef VEC3_JS
#define VEC3_JS
JS_OBJ_EXT(glm::vec3,x,y,z);
#endif
JS_OBJ_EXT(EnduranceMeteorite::Params,seed,diameter,subdivisions,elongation,
    fractureStrength,erosionStrength,noiseOctaves,craterCount,craterStrength,rockLow,rockHigh);
REGISTER(Behaviour,MeteoriteGeneratorLabComponent,parameters,exportPath,autoGenerate,showWindow);

MeteoriteGeneratorLabComponent::MeteoriteGeneratorLabComponent()=default;
MeteoriteGeneratorLabComponent::~MeteoriteGeneratorLabComponent() { stop(); }
void MeteoriteGeneratorLabComponent::start()
{
    stop();m_error.clear();
    m_pc=Ge::Engine::getPtrClassAddr();
    if(!m_pc || !m_pc->hud) { m_error="Meteorite Generator Lab requires the ImGui HUD.";return; }
    m_panel=std::make_unique<MeteoriteGeneratorLabPanel>(*this);
    m_pc->hud->addImgui(m_panel.get());
}
void MeteoriteGeneratorLabComponent::stop()
{
    if(m_panel && m_pc && m_pc->hud) m_pc->hud->removeImgui(m_panel.get());
    m_panel.reset();m_pc=nullptr;
}
void MeteoriteGeneratorLabComponent::onGUI()
{
    ImGui::TextUnformatted("Meteorite Generator Lab");
    ImGui::Checkbox("Afficher le laboratoire",&showWindow);
    ImGui::TextWrapped("Ouvrez MeteoriteGeneratorLab.scene puis lancez Play. Creez un fragment lunaire isole et exportez ses trois LOD dans un GLB.");
    if(!m_error.empty()) ImGui::TextWrapped("%s",m_error.c_str());
}
std::string MeteoriteGeneratorLabComponent::serialize()
{ parameters=EnduranceMeteorite::sanitize(parameters);return JS::serializeStruct(*this); }
void MeteoriteGeneratorLabComponent::load(std::string data)
{
    JS::ParseContext context(data);
    if(context.parseTo(*this)!=JS::Error::NoError) Ge::Debug::Warn("Invalid MeteoriteGeneratorLabComponent settings.");
    parameters=EnduranceMeteorite::sanitize(parameters);
}
