#ifndef __ENGINE_LIGHT_MANAGER__
#define __ENGINE_LIGHT_MANAGER__

#include "Initializer.hpp"
#include "Manager.hpp"
#include "ShadowCasterBounds.hpp"
#include "ShadowMapCache.hpp"
#include <vector>
#include <string>
#include <cstddef>
#include <glm/glm.hpp>

class CustomRenderer;

namespace Ge
{
	class Lights;
	class PointLight;
	class SpotLight;
	class DirectionalLight;
	class Atmosphere;
	class Camera;
}

namespace Ge
{
	class LightManager final : public InitializerAPI, public Manager
    {
	protected:
		friend class RenderingEngine;
		friend class Atmosphere;
		bool initialize(GraphicsDataMisc * gdm);
		void release();
		unsigned int getSsboShadow() const;
		unsigned int getSsboPlaneHidden() const;
		unsigned int getTextureShadowArray() const;
		const std::vector<unsigned int>& getFrameShadowBuffer() const;
		void updateStorage();
		// Called after custom renderers publish their geometry for this frame.
		void prepareShadowCasterBounds(const std::vector<CustomRenderer*>& renderers);
        void prepareShadowMaps(const std::vector<CustomRenderer*>& renderers, bool untrackedCasters,
            std::uint64_t immutableModelRevision = 0);
        bool shadowMapNeedsRender(unsigned layer) const { return m_shadowMaps.needsRender(layer); }
        void skipShadowMap(unsigned layer) { m_shadowMaps.skip(layer); }
        void shadowMapRendered(unsigned layer) { m_shadowMaps.rendered(layer); }
        void finishShadowMaps() { m_shadowMaps.finish(); }
	protected:
		friend class Lights;
		void updateStorageShadow();
		void updateStoragePlaneHidden();
		// Published with the legacy matrix, before any renderer consumes this frame.
		void updatePreciseShadowMatrix(unsigned layer, const glm::dmat4& worldToShadow);
	protected:
		friend class Camera;
		void updateShadowCascadeMatrix();
    public:
		SpotLight * createSpotLight(glm::vec3 position, glm::vec3 color, glm::vec3 euler, float angle, std::string name = "SpotLight");
		DirectionalLight *createDirectionalLight(glm::vec3 euler, glm::vec3 color, std::string name = "DirectionalLight");
		PointLight *createPointLight(glm::vec3 position, glm::vec3 color, std::string name = "PointLight");
		void destroyLight(Lights *light);
		const std::vector<glm::mat4> getShadowMatrix();
		void getShadowMatrix(std::vector<glm::mat4> * mats);
		// Same packed index as the shadow SSBO and framebuffer layer; CPU data only.
		bool getShadowMatrix(unsigned int shadowIndex, glm::mat4& matrix) const;
		std::size_t shadowMatrixCount() const { return m_preciseShadowMatrices.size(); }
		// Same packed layer as the shadow SSBO. Origin cancellation stays in double;
		// only the resulting local-to-shadow matrix is converted to float.
		bool getRelativeShadowMatrix(unsigned layer, const glm::dvec3& origin, glm::mat4& out) const;
		// Zero means a new frame/storage has not finished its shadow passes yet.
        std::uint64_t getShadowContentRevision() const { return m_shadowMaps.contentRevision(); }
        unsigned getShadowRedrawnLayers() const { return m_shadowMaps.redrawnLayers(); }
        unsigned getShadowReusedLayers() const { return m_shadowMaps.reusedLayers(); }
        const std::vector<Lights*>& getLights() const { return m_lights; }
		const std::vector<ShadowCasterBounds>& getShadowCasterBounds() const { return m_shadowCasterBounds.bounds(); }
    private:
		GraphicsDataMisc * m_gdm;
		std::vector<Lights *> m_lights;
		ShadowCasterBoundsCache m_shadowCasterBounds;
        ShadowMapCache m_shadowMaps;
        const Camera* m_shadowClipCamera = nullptr;
        float m_shadowClipNear = 0.0f, m_shadowClipFar = 0.0f;
        std::vector<glm::mat4> m_shadowMapMatrices;
        struct PreciseShadowMatrix
        {
            glm::dmat4 worldToShadow{1.0};
            bool valid = false;
        };
        std::vector<PreciseShadowMatrix> m_preciseShadowMatrices;
        std::vector<std::vector<ShadowContentSource>> m_shadowMapLayerSources;
		std::vector<unsigned int> m_frameBufferDepthShadow;
		unsigned int m_ssboShadow;
		unsigned int m_ssboPlaneHidden;
		unsigned int m_textureShadowArray;
    };
}

#endif //!__ENGINE_LIGHT_MANAGER__
