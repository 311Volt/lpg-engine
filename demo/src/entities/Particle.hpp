#pragma once

#include <alia/core/vec.hpp>
#include <lpg/core/World.hpp>

namespace demo {

    inline constexpr float Gravity = 30.0f;

    /* Flies ballistically, through the terrain, until it falls below z=0. */
    struct LPG_ENTITY Particle: lpg::BaseEntity {
        LPG_ATTR() = lpg::Unobserved{};
        alia::vec3f position {};
        alia::vec3f velocity {};

        void msg(lpg::World& world, lpg::FixedUpdateMessage<lpg::SysFreq::Div0001_360Hz> update);
    };

}
