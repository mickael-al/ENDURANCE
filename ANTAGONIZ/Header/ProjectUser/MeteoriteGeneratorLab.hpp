#pragma once
#include "Behaviour.hpp"
#include "ProceduralMeteorite.hpp"
#include <memory>
#include <string>
struct ptrClass;
class MeteoriteGeneratorLabPanel;

// Offline authoring only: prepares standalone fragments for future events.
class MeteoriteGeneratorLabComponent final : public Behaviour
{
public:
    MeteoriteGeneratorLabComponent();
    ~MeteoriteGeneratorLabComponent() override;
    void start() override;
    void stop() override;
    void fixedUpdate() override {}
    void update() override {}
    void onGUI() override;
    std::string serialize() override;
    void load(std::string data) override;
    EnduranceMeteorite::Params parameters;
    std::string exportPath="../ENDURANCE/Ressources/Model/Meteorite/Baked/lunar_meteorite.glb";
    bool autoGenerate=true,showWindow=true;
private:
    std::unique_ptr<MeteoriteGeneratorLabPanel> m_panel;
    const ptrClass* m_pc=nullptr;
    std::string m_error;
};
