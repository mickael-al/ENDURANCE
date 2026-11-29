#pragma once

#include "ProceduralTerrainField.hpp"
#include <glm/glm.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <set>
#include <vector>

namespace ProceduralTerrain
{
    struct CollisionInterest
    {
        glm::vec3 feet{0.0f}, velocity{0.0f};
        float capsuleRadius = 0.30f, capsuleHeight = 1.70f;
        float lookaheadSeconds = 1.0f, maxLookaheadDistance = 96.0f;
        bool hasAnchor = false;
        glm::vec3 anchor{0.0f};
        bool hasAim = false;
        glm::vec3 aimOrigin{0.0f}, aimEnd{0.0f};
        // While initial placement waits for terrain, also refine the narrow
        // column through visible surface chunks at the requested XZ position.
        bool findGround = false;
    };

    struct CollisionCoverage
    {
        bool enabled = false, ready = false;
        std::uint32_t requiredChunks = 0, residentChunks = 0;
    };

    using CollisionCell = std::array<std::int32_t, 3>; // Finest voxel-lattice origin.
    constexpr std::size_t MaximumCharacterCollisionCells = 96;

    inline bool validCollisionPoint(const glm::vec3& p)
    { return finiteFieldValue(p.x) && finiteFieldValue(p.y) && finiteFieldValue(p.z); }

    // Conservatively cover a swept upright capsule and a small support margin.
    // Short segments avoid the full diagonal AABB volume; bounded metadata is
    // independent of travel speed and does not alter visual octree selection.
    inline bool appendCollisionCorridor(std::vector<CollisionCell>& result,
        const glm::vec3& fromFeet, const glm::vec3& toFeet, float radius, float height,
        float spacing, std::uint32_t cells, std::size_t limit = MaximumCharacterCollisionCells)
    {
        if (!validCollisionPoint(fromFeet) || !validCollisionPoint(toFeet) ||
            !finiteFieldValue(radius) || !finiteFieldValue(height) || radius <= 0 || height <= 0 ||
            !finiteFieldValue(spacing) || spacing <= 0 || cells == 0 ||
            cells > static_cast<std::uint32_t>((std::numeric_limits<std::int32_t>::max)() / 4) ||
            limit == 0) return false;
        const double extent = double(spacing) * cells;
        const glm::dvec3 delta = glm::dvec3(toFeet) - glm::dvec3(fromFeet);
        const double distance = glm::length(delta);
        if (!finiteFieldValue(distance) || distance / extent > double(limit)) return false;
        const unsigned segments = (std::max)(1u, static_cast<unsigned>(std::ceil(distance / (extent * .5))));
        std::set<CollisionCell> included(result.begin(), result.end());
        for (unsigned segment = 0; segment < segments; ++segment)
        {
            const glm::dvec3 a = glm::dvec3(fromFeet) + delta * (double(segment) / segments);
            const glm::dvec3 b = glm::dvec3(fromFeet) + delta * (double(segment + 1) / segments);
            const glm::dvec3 lo = glm::min(a, b) - glm::dvec3(radius + .1, .30, radius + .1);
            const glm::dvec3 hi = glm::max(a, b) + glm::dvec3(radius + .1, height + .10, radius + .1);
            std::array<std::int64_t, 3> first{}, last{};
            for (unsigned axis = 0; axis < 3; ++axis)
            {
                const double lower = std::floor(lo[axis] / extent), upper = std::floor(hi[axis] / extent);
                const double integerLimit = double((std::numeric_limits<std::int32_t>::max)() / cells - 2);
                if (!finiteFieldValue(lower) || !finiteFieldValue(upper) || lower < -integerLimit || upper > integerLimit)
                    return false;
                first[axis] = static_cast<std::int64_t>(lower); last[axis] = static_cast<std::int64_t>(upper);
                if (last[axis] - first[axis] > static_cast<std::int64_t>(limit)) return false;
            }
            for (auto y = first[1]; y <= last[1]; ++y)
                for (auto z = first[2]; z <= last[2]; ++z)
                    for (auto x = first[0]; x <= last[0]; ++x)
                    {
                        const CollisionCell key{static_cast<std::int32_t>(x * cells),
                            static_cast<std::int32_t>(y * cells), static_cast<std::int32_t>(z * cells)};
                        if (included.count(key)) continue;
                        if (result.size() >= limit) return false;
                        included.insert(key); result.push_back(key);
                    }
        }
        return true;
    }

    inline std::vector<CollisionCell> characterCollisionDemand(const CollisionInterest& interest,
        float spacing, std::uint32_t cells, std::size_t limit = MaximumCharacterCollisionCells)
    {
        std::vector<CollisionCell> result;
        if (!validCollisionPoint(interest.feet) || !validCollisionPoint(interest.velocity)) return result;
        appendCollisionCorridor(result, interest.feet, interest.feet,
            interest.capsuleRadius + 3.0f, interest.capsuleHeight, spacing, cells, limit);
        glm::vec3 displacement = interest.velocity * (finiteFieldValue(interest.lookaheadSeconds)
            ? std::clamp(interest.lookaheadSeconds, 0.0f, 3.0f) : 1.0f);
        const float cap = finiteFieldValue(interest.maxLookaheadDistance)
            ? std::clamp(interest.maxLookaheadDistance, 0.0f, 192.0f) : 96.0f;
        const double length = glm::length(glm::dvec3(displacement));
        if (finiteFieldValue(length) && length > cap && length > 0.0)
            displacement *= static_cast<float>(double(cap) / length);
        if (validCollisionPoint(displacement)) appendCollisionCorridor(result, interest.feet,
            interest.feet + displacement, interest.capsuleRadius + 3.0f, interest.capsuleHeight,
            spacing, cells, limit);
        if (interest.hasAnchor && validCollisionPoint(interest.anchor))
            appendCollisionCorridor(result, interest.anchor, interest.anchor,
                (std::max)(interest.capsuleRadius, .5f), interest.capsuleHeight, spacing, cells, limit);
        // Prepare unknown grapple surfaces while aiming from rest. A narrow
        // camera-ray corridor is bounded independently of the visual radius;
        // current support, motion and an attached anchor keep priority.
        if (interest.hasAim && validCollisionPoint(interest.aimOrigin) && validCollisionPoint(interest.aimEnd))
        {
            glm::dvec3 aim = glm::dvec3(interest.aimEnd) - glm::dvec3(interest.aimOrigin);
            const double length = glm::length(aim);
            if (finiteFieldValue(length))
            {
                if (length > 192.0) aim *= 192.0 / length;
                appendCollisionCorridor(result, interest.aimOrigin,
                    interest.aimOrigin + glm::vec3(aim), .5f, .5f, spacing, cells, limit);
            }
        }
        return result;
    }
}
