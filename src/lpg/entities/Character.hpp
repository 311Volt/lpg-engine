//
// Created by volt on 12/23/2024.
//

#ifndef LPG_ENGINE_ENT_CHARACTER_HPP
#define LPG_ENGINE_ENT_CHARACTER_HPP

#include "../core/entity.hpp"

namespace lpg {

    struct DupaMessage {
        float amount;
    };

    struct Character: BaseEntity {
        alia::vec3f position;
        alia::vec3f scale;
        alia::vec3f eyesOffset;

        LPG_MESSAGE_HANDLER(DupaMessage);
        void msg(DupaMessage msg) {
            position.y += msg.amount;
        }
    };

}



#endif //LPG_ENGINE_ENT_CHARACTER_HPP
