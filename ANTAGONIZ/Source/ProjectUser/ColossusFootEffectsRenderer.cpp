#include "ColossusFootEffects.hpp"

namespace EnduranceColossus
{
bool ColossusFootEffects::initialize(const ptrClass* engine)
{
    m_policy.clear();
    return m_particles.initialize(engine);
}
bool ColossusFootEffects::plant(const FootImpactEffect& impact, const glm::dvec3& listener)
{
    FootEffectRecipe recipe;
    if (!m_policy.accept(impact, listener, recipe)) return false;
    Endurance::sceneCameraEffects().emitImpact(recipe.camera);
    bool emitted = false;
    for (unsigned i = 0; i < recipe.count; ++i)
        emitted = m_particles.emit(recipe.bursts[i]) || emitted;
    return emitted;
}
void ColossusFootEffects::update(float seconds, const glm::vec3& wind) { m_particles.update(seconds, wind); }
void ColossusFootEffects::clear() { m_policy.clear(); m_particles.clear(); }
void ColossusFootEffects::release() { m_policy.clear(); m_particles.release(); }
const EnduranceCharacter::FootstepParticleDiagnostics& ColossusFootEffects::diagnostics() const
{ return m_particles.diagnostics(); }
const std::string& ColossusFootEffects::error() const { return m_particles.error(); }
}
