//
// Created by volt on 12/27/2024.
//




#ifndef LPG_ENGINE_SRC_LPG_ENTITIES_DIRECTIONALLIGHT_HPP_
#define LPG_ENGINE_SRC_LPG_ENTITIES_DIRECTIONALLIGHT_HPP_

#include <alia/core/vec.hpp>

namespace lpg {
    struct DirectionalLightEntity: BaseEntity {
        alia::vec3f direction;
        alia::vec3f color;
        double intensity;
    };
}


#endif //LPG_ENGINE_SRC_LPG_ENTITIES_DIRECTIONALLIGHT_HPP_
