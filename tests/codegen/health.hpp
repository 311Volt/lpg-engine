#pragma once

#include <lpg/core/entity.hpp>
#include <lpg/core/message.hpp>

namespace game {

    struct LPG_MESSAGE Damage {
        int amount;
    };

    struct LPG_ENTITY Health {
        LPG_ATTRS() = {lpg::MinValue{0}, lpg::MaxValue{100}};
        int points = 100;

        void msg(Damage damage) {
            points -= damage.amount;
        }
    };

}
