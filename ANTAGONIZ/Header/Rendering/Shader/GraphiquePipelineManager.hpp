#ifndef __ENGINE_GRAPHIQUE_PIPELINE_MANAGER__
#define __ENGINE_GRAPHIQUE_PIPELINE_MANAGER__

#include "Initializer.hpp"
#include "Manager.hpp"
#include "ShaderCompilation.hpp"
#include <map>
#include <vector>
#include <string>

namespace Ge
{
	class GraphiquePipeline;
	class ShaderPair;
}

class CustomRenderer;

namespace Ge
{
	class GraphiquePipelineManager final : InitializerAPI
	{
	protected:
		friend class RenderingEngine;
		bool initialize(GraphicsDataMisc *gdm);
		void release();
	public:
		GraphiquePipeline * createPipeline(const std::string & frag, const std::string & vert, bool back = false, bool multiS = true, bool transparency = false, int cullmode = 1, std::string define = "",
			const ShaderCacheOptions& cache = {});
		void destroyPipeline(GraphiquePipeline * pipeline);
		// Both programs are built during initialize(), never during a frame.
		GraphiquePipeline* getDeferredLightingPipeline(bool ssaoEnabled) const;
        // Opt-in render frames prepare both variants during asset/startup work.
        // Setting the current view's buffer later never compiles a shader.
        bool prepareCameraRelativeLighting();
        void setCameraRelativeLightingBuffer(unsigned buffer);
        unsigned cameraRelativeLightingBuffer() const { return m_cameraRelativeLightingBuffer; }
		std::vector<GraphiquePipeline *> & GetPipelines();
		std::vector<CustomRenderer*> & getCustomRenderer();
		void addCustomRenderer(CustomRenderer * c);
		void removeCustomRenderer(CustomRenderer * c);
	private:
		GraphicsDataMisc * m_gdm;
		// Shares the default pipeline's ShaderPair; owned separately from user
		// pipelines so release() cannot restore it later without its defines.
		GraphiquePipeline* m_deferredWithoutSsao = nullptr;
        GraphiquePipeline* m_relativeDeferredWithSsao = nullptr;
        GraphiquePipeline* m_relativeDeferredWithoutSsao = nullptr;
        unsigned m_cameraRelativeLightingBuffer = 0;
		std::vector<ShaderPair*> m_fileNameShaders;
		std::vector<GraphiquePipeline*> m_graphiquePipeline;//TODO Use ** to release shader without remove first *
		std::vector<CustomRenderer*> m_customRenderers;
	};
}

#endif //!__ENGINE_GRAPHIQUE_PIPELINE_MANAGER__
