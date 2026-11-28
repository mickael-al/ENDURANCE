#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>
#include <glm/glm.hpp>

namespace Ge
{
    struct ClothPresentationEdge { std::uint32_t a, b; float restLength; };

    namespace ClothPresentationDetail
    {
        // The renderer can be built with fast math. IEEE exponent bits remain
        // reliable where an optimized std::isfinite check may disappear.
        inline bool finite(float value)
        {
            std::uint32_t bits;
            static_assert(sizeof(bits) == sizeof(value), "Cloth requires 32-bit floats");
            std::memcpy(&bits, &value, sizeof(bits));
            return (bits & 0x7f800000u) != 0x7f800000u;
        }
        inline bool finite(const glm::vec3& value)
        { return finite(value.x) && finite(value.y) && finite(value.z); }
    }

    inline float clothPresentationMargin(float worldDiagonal, float contactRadius)
    {
        // Exclusion capsules can separate very short proxy edges around the
        // body. Allow that contact clearance once, including on long tethers;
        // it must not accumulate along each segment of a hanging strip.
        return (std::max)(.015f, (std::min)(.04f, worldDiagonal * .02f)) +
            (std::min)((std::max)(0.0f, contactRadius), worldDiagonal * .10f);
    }

    inline void clothPresentationVelocities(const std::vector<glm::vec3>& positions,
        const std::vector<glm::vec3>& previous, float elapsed, std::vector<glm::vec3>& velocities)
    {
        using ClothPresentationDetail::finite;
        velocities.assign(positions.size(), glm::vec3(0.0f));
        if (previous.size() != positions.size() || !finite(elapsed) || !(elapsed > 1.0e-8f)) return;
        for (std::size_t i = 0; i < positions.size(); ++i)
        {
            // Exclusion contacts deliberately omit their positional correction
            // from the solver's kinetic velocity. Rendering needs the observed
            // world motion of this physical point, not that integration state.
            glm::vec3 velocity = (positions[i] - previous[i]) / elapsed;
            const float squared = glm::dot(velocity, velocity);
            if (!finite(velocity) || !finite(squared)) continue;
            if (squared > 300.0f * 300.0f) velocity *= 300.0f / std::sqrt(squared);
            velocities[i] = velocity;
        }
    }

    // Validate the geometry that will actually be presented, including current
    // skin attachments and bounded prediction. Finite positions alone do not
    // prevent an old physical sample from stretching metres behind a fast actor.
    // Only the small simulation proxy is visited; dense skinning stays on GPU.
    inline bool coherentClothPresentation(const std::vector<glm::vec3>& positions,
        const std::vector<glm::vec3>& velocities, const std::vector<glm::vec3>& skinTargets,
        const std::vector<float>& pins, const std::vector<ClothPresentationEdge>& edges,
        float age, float scale, float margin, std::vector<glm::vec3>& scratch,
        const std::vector<ClothPresentationEdge>& tethers = {})
    {
        const auto count = positions.size();
        using ClothPresentationDetail::finite;
        if (velocities.size() != count || skinTargets.size() != count || pins.size() != count ||
            !finite(age) || !finite(scale) || !(scale > 0.0f) || !finite(margin) || margin < 0.0f) return false;
        scratch.resize(count);
        const float prediction = std::clamp(age, 0.0f, 1.0f / 30.0f);
        for (std::size_t i = 0; i < count; ++i)
        {
            glm::vec3 velocity = velocities[i];
            if (!finite(positions[i]) || !finite(velocity) || !finite(skinTargets[i]) || !finite(pins[i])) return false;
            const float speed2 = glm::dot(velocity, velocity);
            if (!finite(speed2)) return false;
            if (speed2 > 300.0f * 300.0f) velocity *= 300.0f / std::sqrt(speed2);
            const float pin = pins[i] >= .9999f ? 1.0f : std::clamp(pins[i], 0.0f, 1.0f);
            scratch[i] = glm::mix(positions[i] + velocity * prediction, skinTargets[i], pin);
            if (!finite(scratch[i])) return false;
        }
        for (const auto& edge : edges)
        {
            // Tolerate local reconstruction/contact correction, but never a
            // stretched ribbon. Rest lengths are material units, margin metres.
            const float maximum = edge.restLength * scale * 1.8f + margin;
            if (edge.a >= count || edge.b >= count || !finite(edge.restLength) || edge.restLength < 0.0f ||
                !finite(maximum * maximum)) return false;
            const glm::vec3 delta = scratch[edge.b] - scratch[edge.a];
            const float squared = glm::dot(delta, delta);
            if (!finite(squared) || squared > maximum * maximum) return false;
        }
        for (const auto& tether : tethers)
        {
            // A per-edge contact allowance must not accumulate into metres of
            // extension along a highly subdivided rope or narrow dress strip.
            const float maximum = tether.restLength * scale * 1.15f + margin;
            if (tether.a >= count || tether.b >= count || !finite(tether.restLength) || tether.restLength < 0.0f ||
                !finite(maximum * maximum)) return false;
            const glm::vec3 delta = scratch[tether.b] - scratch[tether.a];
            const float squared = glm::dot(delta, delta);
            if (!finite(squared) || squared > maximum * maximum) return false;
        }
        return true;
    }
}
