#ifndef __POST_PROCCESS__
#define __POST_PROCCESS__

#include "Initializer.hpp"
#include "ModulePP.hpp"
#include "EnvironmentScreenEffects.hpp"
#include <vector>

// Oil painting preview is parked. Uncomment to restore its editor/render integration.
// #define GE_ENABLE_OIL_PAINTING

namespace Ge
{
	class ShapeBuffer;
	class Bloom;
	class DepthOfField;
	class ColorTint;
	class GraphiquePipeline;
#ifdef GE_ENABLE_OIL_PAINTING
	class OilPainting;
#endif
	class PostProcess final : public InitializerAPI
	{
	public:
		PPSetting* getPPSetting();
        // Render-thread presentation overlay. Zero bypasses every GL call;
        // does not modify scene/environment grading and needs no render target.
        void setScreenFade(float opacity);
        float screenFade() const { return m_screenFade; }
		void setAtmosphereActive(bool active) { m_atmosphereActive = active; }
        // Called by the game on the render thread. Zero state removes this pass.
        void setEnvironmentEffects(const EnvironmentScreenState& state)
        {
            m_environmentState = state;
            if (m_environmentEffects) m_environmentEffects->setState(state);
        }
        void clearEnvironmentEffects() { setEnvironmentEffects({}); }
		void onGui(PPSetting*target);
		std::vector<ModulePP*> & getModules();
		void addExternalModule(ModulePP * modulePP);
		void removeExternalModule(ModulePP* modulePP);
	protected:
		friend class RenderingEngine;
		bool initialize(GraphicsDataMisc* gdm);			
		void compute(unsigned int frameBuffer, unsigned int texture, unsigned int depthTexture, ShapeBuffer * fullScreenTriangle);
		void release();
        void renderScreenFade(ShapeBuffer* fullScreenTriangle, unsigned frameBuffer = 0);
	private:
		friend class Window;
		void resize(int width, int height);
	private:
		bool ensurePostTargets(int width, int height, unsigned requiredCount);
        GraphiquePipeline* m_fadePipeline = nullptr;
        int m_fadeLocation = -1;
        float m_screenFade = 0.0f;
		bool m_atmosphereActive = false;
		GraphicsDataMisc* m_gdm = nullptr;
		std::vector<ModulePP*> m_modules;
		std::vector<ModulePP*> m_externalModules;
		PPSetting* m_setting = nullptr;
		Bloom* m_bloom = nullptr;
		DepthOfField* m_depthOfField = nullptr;
		ColorTint* m_colorTint = nullptr;
        EnvironmentScreenEffects* m_environmentEffects = nullptr;
        EnvironmentScreenState m_environmentState{};
#ifdef GE_ENABLE_OIL_PAINTING
		OilPainting* m_oilPainting = nullptr;
#endif
		unsigned int m_postFrameBuffers[2] = {};
		unsigned int m_postTextures[2] = {};
		int m_postWidth = 0;
		int m_postHeight = 0;
		unsigned m_postTargetCount = 0;
		bool m_postTargetsComplete = false;
	};
}

#endif //!__POST_PROCCESS__