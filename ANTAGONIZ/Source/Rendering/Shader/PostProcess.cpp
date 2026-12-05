#include "glcore.hpp"
#include "PostProcess.hpp"
#include "ShapeBuffer.hpp"
#include "Bloom.hpp"
#include "Engine.hpp"
#include "PointeurClass.hpp"
#include "Fog.hpp"
#include "VolumetricFog.hpp"
#include "DepthOfField.hpp"
#include "ColorTint.hpp"
#include "GraphicsDataMisc.hpp"
#include "Debug.hpp"
#include "GraphiquePipelineManager.hpp"
#include "GraphiquePipeline.hpp"
#include <cstdint>
#include <cstring>
#include <algorithm>
#include <climits>
#ifdef GE_ENABLE_OIL_PAINTING
#include "OilPainting.hpp"
#endif

namespace Ge
{
	bool PostProcess::initialize(GraphicsDataMisc* gdm)
	{
		m_gdm = gdm;
		m_setting = new PPSetting();
		m_setting->gamma = Engine::getPtrClassAddr()->settingManager->getGammaAddr();
		m_modules.push_back(new Fog());
		m_bloom = new Bloom();
		m_depthOfField = new DepthOfField();
		m_colorTint = new ColorTint();
        m_environmentEffects = new EnvironmentScreenEffects();
		m_modules.push_back(m_bloom);
		m_modules.push_back(m_depthOfField);
#ifdef GE_ENABLE_OIL_PAINTING
		m_oilPainting = new OilPainting();
		m_modules.push_back(m_oilPainting);
#endif
		m_modules.push_back(m_colorTint);
        m_modules.push_back(m_environmentEffects);
		for (int i = 0; i < m_modules.size(); i++)
		{
			if (!m_modules[i]->initialize(gdm))
				return false;
		}
        // Prewarm the small final overlay, avoiding shader work during failure.
        const auto* pc = Engine::getPtrClassAddr();
        if (!pc || !pc->graphiquePipelineManager) return false;
        ShaderCacheOptions cache;
        cache.enabled = true;
        m_fadePipeline = pc->graphiquePipelineManager->createPipeline(
            "../Asset/Shader/screen_fade.fs.glsl", "../Asset/Shader/pp.vs.glsl",
            false, true, true, 1, {}, cache);
        if (!m_fadePipeline || !m_fadePipeline->isValid()) return false;
        m_fadeLocation = glGetUniformLocation(m_fadePipeline->getProgram(), "uOpacity");
		m_environmentEffects->setState(m_environmentState);
		return true;
	}

	std::vector<ModulePP*>& PostProcess::getModules()
	{
		return m_modules;
	}

	void PostProcess::addExternalModule(ModulePP* modulePP)
	{
		m_externalModules.push_back(modulePP);
		modulePP->initialize(m_gdm);
	}

	void PostProcess::removeExternalModule(ModulePP* modulePP)
	{
		const auto& findIt = std::find(m_externalModules.begin(), m_externalModules.end(), modulePP);
		if (findIt != m_externalModules.end())
		{
			m_externalModules.erase(findIt);
			modulePP->release();
		}
	}

	void PostProcess::onGui(PPSetting* t)
	{
		if (ImGui::DragFloat("Gamma", m_setting->gamma))
		{
			if (t != nullptr) { t->gamma = m_setting->gamma; }
		}
		if (ImGui::DragFloat("Exposure##Bloom", &m_setting->exposure, 0.1f))
		{
			if (t != nullptr) { t->exposure = m_setting->exposure; }
		}
		for (int i = 0; i < m_modules.size(); i++)
		{
			if (m_atmosphereActive && dynamic_cast<Fog*>(m_modules[i]))
			{
				ImGui::TextUnformatted("Fog is controlled by the scene atmosphere.");
				continue;
			}
			m_modules[i]->onGui(t, m_setting);
		}
	}

	void PostProcess::compute(unsigned int frameBuffer, unsigned int texture, unsigned int depthTexture, ShapeBuffer* sb)
	{
		if (m_gdm->str_width == 0 || m_gdm->str_height == 0 ||
			m_gdm->str_width > static_cast<unsigned int>(INT_MAX) ||
			m_gdm->str_height > static_cast<unsigned int>(INT_MAX))
			return;
		bool useDof = m_setting->depth_of_field && m_gdm->current_camera;
		bool useTint = m_setting->color_tint;
		bool useEnvironment = m_environmentEffects && m_environmentEffects->requested();
        bool useOil = false;
        bool usePost = useDof || useTint || useEnvironment;
#ifdef GE_ENABLE_OIL_PAINTING
		useOil = OilPainting::requested(m_setting);
		usePost = usePost || useOil;
#endif
		if (usePost && !ensurePostTargets(
			static_cast<int>(m_gdm->str_width), static_cast<int>(m_gdm->str_height),
            (unsigned(useDof) + unsigned(useOil) + unsigned(useTint) + unsigned(useEnvironment) > 1u) ? 2u : 1u))
		{
			// A failed optional target must still leave the original presentation usable.
			useDof = useTint = useEnvironment = usePost = false;
#ifdef GE_ENABLE_OIL_PAINTING
			useOil = false;
#endif
		}
		m_bloom->setOutputFrameBuffer(usePost ? m_postFrameBuffers[0] : 0);
		glBindFramebuffer(GL_FRAMEBUFFER, 0);//fix ghost triangle bug !!!
		for (unsigned int i = 0; i < m_externalModules.size(); ++i)
		{
			if (m_atmosphereActive && (dynamic_cast<Fog*>(m_externalModules[i]) || dynamic_cast<VolumetricFog*>(m_externalModules[i]))) continue;
			m_externalModules[i]->compute(frameBuffer, texture, depthTexture, sb, m_setting);
		}
		for (unsigned int i = 0; i < m_modules.size(); ++i)
		{
			if (m_modules[i] == m_depthOfField || m_modules[i] == m_colorTint || m_modules[i] == m_environmentEffects)
				continue;
#ifdef GE_ENABLE_OIL_PAINTING
			if (m_modules[i] == m_oilPainting)
				continue;
#endif
			if (m_atmosphereActive && (dynamic_cast<Fog*>(m_modules[i]) || dynamic_cast<VolumetricFog*>(m_modules[i]))) continue;
			m_modules[i]->compute(frameBuffer, texture, depthTexture, sb, m_setting);
		}
        // Display-referred chain: tonemapping -> DoF -> optional oil -> grading
        // -> game screen effects. Reuse the same two targets without feedback.
        unsigned source = 0;
        if (useDof)
        {
            m_depthOfField->compute((useOil || useTint || useEnvironment) ? m_postFrameBuffers[1] : 0,
                m_postTextures[source], depthTexture, sb, m_setting);
            source = 1;
        }
#ifdef GE_ENABLE_OIL_PAINTING
        if (useOil)
        {
            const unsigned destination = 1 - source;
            m_oilPainting->compute((useTint || useEnvironment) ? m_postFrameBuffers[destination] : 0,
                m_postTextures[source], depthTexture, sb, m_setting);
            source = destination;
        }
#endif
        if (useTint)
        {
            const unsigned destination = 1 - source;
            m_colorTint->compute(useEnvironment ? m_postFrameBuffers[destination] : 0,
                m_postTextures[source], depthTexture, sb, m_setting);
            source = destination;
        }
        if (useEnvironment)
            m_environmentEffects->compute(0, m_postTextures[source], depthTexture, sb, m_setting);
		m_bloom->setOutputFrameBuffer(0);
		glBindFramebuffer(GL_FRAMEBUFFER, 0);
		glActiveTexture(GL_TEXTURE0);
	}

	bool PostProcess::ensurePostTargets(int width, int height, unsigned requiredCount)
	{
		if (width <= 0 || height <= 0)
			return false;
        requiredCount = (std::clamp)(requiredCount, 1u, 2u);
        const bool sameSize = width == m_postWidth && height == m_postHeight;
        if (sameSize && requiredCount <= m_postTargetCount)
            return m_postTargetsComplete;
        // A single post pass needs only the bloom output target. Allocate the
        // second texture only when two or more passes need ping-pong, then retain
        // it across toggles. Upgrading never reallocates the first target.
        const unsigned targetCount = (std::max)(requiredCount, m_postTargetCount);
        const unsigned first = sameSize && m_postTargetsComplete ? m_postTargetCount : 0u;
		if (m_postTextures[0] == 0)
		{
			glGenTextures(2, m_postTextures);
			glGenFramebuffers(2, m_postFrameBuffers);
		}
		bool complete = true;
		glActiveTexture(GL_TEXTURE0);
		for (unsigned int i = first; i < targetCount; ++i)
		{
			glBindTexture(GL_TEXTURE_2D, m_postTextures[i]);
			glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, width, height, 0, GL_RGBA, GL_FLOAT, nullptr);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
			glBindFramebuffer(GL_FRAMEBUFFER, m_postFrameBuffers[i]);
			glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, m_postTextures[i], 0);
			glDrawBuffer(GL_COLOR_ATTACHMENT0);
			complete = (glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE) && complete;
		}
		glBindFramebuffer(GL_FRAMEBUFFER, 0);
		m_postWidth = width;
		m_postHeight = height;
		m_postTargetsComplete = complete;
        m_postTargetCount = targetCount;
		if (!complete)
			Debug::Error("Post processing color framebuffer is incomplete.");
		return complete;
	}

	void PostProcess::resize(int width, int height)
	{
		if (m_postTextures[0] != 0 && width > 0 && height > 0)
			ensurePostTargets(width, height, m_postTargetCount);
		for (unsigned int i = 0; i < m_externalModules.size(); ++i)
		{
			m_externalModules[i]->resize(width, height);
		}
		for (unsigned int i = 0; i < m_modules.size(); ++i)
		{
			m_modules[i]->resize(width, height);
		}
	}

    void PostProcess::setScreenFade(float opacity)
    {
        // Bit inspection remains valid under the release build's fast-math.
        std::uint32_t bits;
        static_assert(sizeof(bits) == sizeof(opacity), "Expected 32-bit float");
        std::memcpy(&bits, &opacity, sizeof(bits));
        m_screenFade = (bits & 0x7f800000u) == 0x7f800000u
            ? 0.0f : (std::clamp)(opacity, 0.0f, 1.0f);
    }

    void PostProcess::renderScreenFade(ShapeBuffer* sb, unsigned frameBuffer)
    {
        if (!(m_screenFade > 0.0f) || !m_fadePipeline || !m_gdm || !sb ||
            !m_gdm->str_width || !m_gdm->str_height ||
            m_gdm->str_width > static_cast<unsigned>(INT_MAX) ||
            m_gdm->str_height > static_cast<unsigned>(INT_MAX)) return;

        // This is the last presentation draw, after tone mapping and HUD. It
        // never samples the rendered scene or allocates an intermediate target.
        // Restore caller state because platform HUD windows may have used it.
        GLint framebuffer, program, vao, viewport[4], sourceRgb, destinationRgb;
        GLint sourceAlpha, destinationAlpha, equationRgb, equationAlpha, polygon[2];
        GLboolean colorMask[4];
        const GLboolean depth = glIsEnabled(GL_DEPTH_TEST), cull = glIsEnabled(GL_CULL_FACE);
        const GLboolean blend = glIsEnabled(GL_BLEND), scissor = glIsEnabled(GL_SCISSOR_TEST);
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &framebuffer);
        glGetIntegerv(GL_CURRENT_PROGRAM, &program);
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &vao);
        glGetIntegerv(GL_VIEWPORT, viewport);
        glGetIntegerv(GL_BLEND_SRC_RGB, &sourceRgb);
        glGetIntegerv(GL_BLEND_DST_RGB, &destinationRgb);
        glGetIntegerv(GL_BLEND_SRC_ALPHA, &sourceAlpha);
        glGetIntegerv(GL_BLEND_DST_ALPHA, &destinationAlpha);
        glGetIntegerv(GL_BLEND_EQUATION_RGB, &equationRgb);
        glGetIntegerv(GL_BLEND_EQUATION_ALPHA, &equationAlpha);
        glGetIntegerv(GL_POLYGON_MODE, polygon);
        glGetBooleanv(GL_COLOR_WRITEMASK, colorMask);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, frameBuffer);
        glViewport(0, 0, static_cast<int>(m_gdm->str_width), static_cast<int>(m_gdm->str_height));
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_CULL_FACE);
        glDisable(GL_SCISSOR_TEST);
        glEnable(GL_BLEND);
        glBlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);
        glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
        glUseProgram(m_fadePipeline->getProgram());
        glUniform1f(m_fadeLocation, m_screenFade);
        glBindVertexArray(sb->getVAO());
        glDrawElements(GL_TRIANGLES, sb->getIndiceSize(), GL_UNSIGNED_INT, nullptr);
        glBindVertexArray(static_cast<unsigned>(vao));
        glUseProgram(static_cast<unsigned>(program));
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<unsigned>(framebuffer));
        glViewport(viewport[0], viewport[1], viewport[2], viewport[3]);
        glColorMask(colorMask[0], colorMask[1], colorMask[2], colorMask[3]);
        glPolygonMode(GL_FRONT_AND_BACK, static_cast<unsigned>(polygon[0]));
        glBlendEquationSeparate(static_cast<unsigned>(equationRgb), static_cast<unsigned>(equationAlpha));
        glBlendFuncSeparate(static_cast<unsigned>(sourceRgb), static_cast<unsigned>(destinationRgb),
            static_cast<unsigned>(sourceAlpha), static_cast<unsigned>(destinationAlpha));
        if (depth) glEnable(GL_DEPTH_TEST);
        if (cull) glEnable(GL_CULL_FACE);
        if (scissor) glEnable(GL_SCISSOR_TEST);
        if (!blend) glDisable(GL_BLEND);
    }

	void PostProcess::release()
	{
		for (int i = 0; i < m_modules.size(); i++)
		{
			m_modules[i]->release();
			delete m_modules[i];
		}		
        if (m_fadePipeline)
        {
            const auto* pc = Engine::getPtrClassAddr();
            if (pc && pc->graphiquePipelineManager)
                pc->graphiquePipelineManager->destroyPipeline(m_fadePipeline);
        }
        m_fadePipeline = nullptr;
        m_fadeLocation = -1;
        m_screenFade = 0.0f;
		m_modules.clear();
		m_bloom = nullptr;
		m_depthOfField = nullptr;
		m_colorTint = nullptr;
        m_environmentEffects = nullptr;
        m_environmentState = {};
#ifdef GE_ENABLE_OIL_PAINTING
		m_oilPainting = nullptr;
#endif
		glDeleteTextures(2, m_postTextures);
		glDeleteFramebuffers(2, m_postFrameBuffers);
		for (auto& texture : m_postTextures) texture = 0;
		for (auto& buffer : m_postFrameBuffers) buffer = 0;
		m_postWidth = m_postHeight = 0;
        m_postTargetCount = 0;
		m_postTargetsComplete = false;
		delete m_setting;
		m_setting = nullptr;
	}

	PPSetting* PostProcess::getPPSetting()
	{
		return m_setting;
	}
}