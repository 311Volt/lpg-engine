#pragma once

#include <cstdint>
#include <vector>

#include <lpg/core/message.hpp>

namespace demo {

    /* A square heightfield of Perlin noise, with one vertex per unit, starting at the origin. */
    struct LPG_ENTITY Terrain: lpg::BaseEntity {
        /* vertices per side; 128 is within reach of 16-bit indices, which all hardware supports */
        int size = 128;
        float maxHeight = 96.0f;
        uint32_t seed = 0x12345678;
        std::vector<float> heights;

        void msg(const lpg::PostSpawnMessage&);

        [[nodiscard]] float vertexHeight(int x, int y) const {
            return heights[y * size + x];
        }

        /* Of the surface, which in each cell is two triangles split from (x+1, y) to (x, y+1). Positions
         * outside the terrain get the height of its edge. */
        [[nodiscard]] float heightAt(float x, float y) const;
    };

}
