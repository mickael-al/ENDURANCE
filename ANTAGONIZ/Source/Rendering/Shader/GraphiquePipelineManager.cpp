#include "GraphiquePipelineManager.hpp"
#include "GraphiquePipeline.hpp"
#include "ShaderPair.hpp"
#include "Debug.hpp"
#include <algorithm>
#include "GraphicsDataMisc.hpp"
#include <algorithm>

namespace Ge
{
	bool GraphiquePipelineManager::initialize(GraphicsDataMisc *gdm)
	{
		m_gdm = gdm;
		for (int i = 0; i < m_fileNameShaders.size(); i++)
		{
			createPipeline(m_fileNameShaders[i]->Frag, m_fileNameShaders[i]->Vert, m_fileNameShaders[i]->back, m_fileNameShaders[i]->multiSampling, m_fileNameShaders[i]->transparency, m_fileNameShaders[i]->cullMode);
		}
		if (m_fileNameShaders.size() == 0)
		{
			m_gdm->str_default_pipeline = createPipeline("../Asset/Shader/opaque.fs.glsl", "../Asset/Shader/opaque.vs.glsl");
			m_gdm->str_skinned_pipeline = createPipeline("../Asset/Shader/opaque.fs.glsl", "../Asset/Shader/opaque_skinned.vs.glsl");
			m_gdm->str_skinned_pipeline_shadow = createPipeline("../Asset/Shader/shadow.fs.glsl", "../Asset/Shader/opaque_skinned_shadow.vs.glsl");
			m_gdm->str_default_pipeline_forward = createPipeline("../Asset/Shader/forward.fs.glsl", "../Asset/Shader/forward.vs.glsl");
			m_gdm->str_default_pipeline_shadow = createPipeline("../Asset/Shader/shadow.fs.glsl", "../Asset/Shader/shadow.vs.glsl");
			m_gdm->str_default_pipeline_forward_transparency = createPipeline("../Asset/Shader/forward_transparency.fs.glsl", "../Asset/Shader/forward_transparency.vs.glsl", false, true, true, 1);
			m_gdm->str_skinned_pipeline_transparency = createPipeline("../Asset/Shader/forward_transparency.fs.glsl", "../Asset/Shader/forward_transparency_skinned.vs.glsl", false, true, true, 1);
		}
		// Keep the SSAO-free program ready even when the engine starts with SSAO
		// enabled. Switching settings only selects a program, without compilation.
		delete m_deferredWithoutSsao;
		m_deferredWithoutSsao = new GraphiquePipeline(m_gdm,
			m_gdm->str_default_pipeline_forward->getShaderPair(), "#define SSAO_ACTIVE 0\n");
		return m_gdm->str_default_pipeline_forward->isValid() && m_deferredWithoutSsao->isValid();
	}

	void GraphiquePipelineManager::release()
	{
        m_cameraRelativeLightingBuffer = 0;
        delete m_relativeDeferredWithSsao;
        delete m_relativeDeferredWithoutSsao;
        m_relativeDeferredWithSsao = m_relativeDeferredWithoutSsao = nullptr;
		delete m_deferredWithoutSsao;
		m_deferredWithoutSsao = nullptr;
		m_fileNameShaders.clear();
		for (int i = 0; i < m_graphiquePipeline.size(); i++)
		{
			m_fileNameShaders.push_back(m_graphiquePipeline[i]->getShaderPair());
			delete (m_graphiquePipeline[i]);
		}
		m_graphiquePipeline.clear();
	}

	GraphiquePipeline* GraphiquePipelineManager::getDeferredLightingPipeline(bool ssaoEnabled) const
	{
        if (m_cameraRelativeLightingBuffer != 0)
            return ssaoEnabled ? m_relativeDeferredWithSsao : m_relativeDeferredWithoutSsao;
		return ssaoEnabled ? m_gdm->str_default_pipeline_forward : m_deferredWithoutSsao;
	}

    bool GraphiquePipelineManager::prepareCameraRelativeLighting()
    {
        if (m_relativeDeferredWithSsao && m_relativeDeferredWithoutSsao)
            return true;
        // Share the ordinary lighting ShaderPair and retain its G-buffer,
        // SSAO and atmosphere interfaces. Only tagged opt-in pixels differ.
        const auto* base = m_gdm->str_default_pipeline_forward;
        auto* withSsao = new GraphiquePipeline(m_gdm, base->getShaderPair(),
            "#define GE_CAMERA_RELATIVE 1\n#define GE_RELATIVE_BINDING 6\n");
        auto* withoutSsao = new GraphiquePipeline(m_gdm, base->getShaderPair(),
            "#define GE_CAMERA_RELATIVE 1\n#define GE_RELATIVE_BINDING 6\n#define SSAO_ACTIVE 0\n");
        if (!withSsao->isValid() || !withoutSsao->isValid())
        {
            delete withSsao;
            delete withoutSsao;
            return false;
        }
        m_relativeDeferredWithSsao = withSsao;
        m_relativeDeferredWithoutSsao = withoutSsao;
        return true;
    }

    void GraphiquePipelineManager::setCameraRelativeLightingBuffer(unsigned buffer)
    {
        // A caller must prepare before publishing. Failed preparation cannot
        // replace a valid legacy lighting program with an unusable variant.
        m_cameraRelativeLightingBuffer =
            m_relativeDeferredWithSsao && m_relativeDeferredWithoutSsao ? buffer : 0;
    }

	void GraphiquePipelineManager::addCustomRenderer(CustomRenderer * c)
	{
		m_customRenderers.push_back(c);
	}

	void GraphiquePipelineManager::removeCustomRenderer(CustomRenderer * c)
	{
		m_customRenderers.erase(std::remove(m_customRenderers.begin(), m_customRenderers.end(), c), m_customRenderers.end());
	}

	GraphiquePipeline * GraphiquePipelineManager::createPipeline(const std::string &frag, const std::string &vert, bool back, bool multiS, bool transparency, int cullmode,std::string define, const ShaderCacheOptions& cache)
	{
		ShaderPair * sp = new ShaderPair(frag, vert, back, multiS, transparency, cullmode);
		GraphiquePipeline * gp = new GraphiquePipeline(m_gdm, sp, define, cache);
		m_graphiquePipeline.push_back(gp);
	
		return gp;
	}

	std::vector<GraphiquePipeline *> & GraphiquePipelineManager::GetPipelines()
	{
		return m_graphiquePipeline;
	}

	std::vector<CustomRenderer*> & GraphiquePipelineManager::getCustomRenderer()
	{
		return m_customRenderers;
	}

	void GraphiquePipelineManager::destroyPipeline(GraphiquePipeline * pipeline)
	{
		m_graphiquePipeline.erase(std::remove(m_graphiquePipeline.begin(), m_graphiquePipeline.end(), pipeline), m_graphiquePipeline.end());
		delete (pipeline);
	}
}