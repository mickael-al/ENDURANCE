#ifndef ENDURANCE_STONE_COLOSSUS_GENERATOR_LAB_HPP
#define ENDURANCE_STONE_COLOSSUS_GENERATOR_LAB_HPP
#include "Behaviour.hpp"
#include "ProceduralColossus.hpp"
#include <memory>
#include <string>
struct ptrClass;
class StoneColossusGeneratorLabPanel;
// Offline authoring scene. It does not alter terrain or instantiate a game event.
class StoneColossusGeneratorLabComponent final : public Behaviour
{
public:
    StoneColossusGeneratorLabComponent();
    ~StoneColossusGeneratorLabComponent() override;
    void start() override;
    void stop() override;
    void fixedUpdate() override {}
    void update() override {}
    void onGUI() override;
    std::string serialize() override;
    void load(std::string data) override;
    EnduranceColossus::Params parameters;
    std::string exportPath="../ENDURANCE/Ressources/Model/Colossus/Baked/stone_colossus.glb";
    bool autoGenerate=true, showWindow=true;
private:
    std::unique_ptr<StoneColossusGeneratorLabPanel> m_panel;
    const ptrClass* m_pc=nullptr;
    std::string m_error;
};
#endif
