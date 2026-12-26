#pragma once

/* Sorts before health.hpp on purpose: Soldier must still be registered after the Health it contains. */

#include <alia/core/vec.hpp>
#include <lpg/core/World.hpp>

#include "health.hpp"

namespace game {

    struct LPG_ENTITY Soldier: lpg::BaseEntity {
        lpg::Position position;

        LPG_ATTR() = lpg::IsComponent{};
        Health health;

        float ammo[4] {};
        int spawnCount = 0;

        void msg(const lpg::PostSpawnMessage&) {
            ++spawnCount;
        }

        void msg(lpg::World&, Damage damage) {
            health.points -= damage.amount;
        }
    };

    struct LPG_REFLECT Video {
        LPG_ATTR() = lpg::DefaultValue{"a default too long for the small string buffer"};
        std::string title;

        int width = 640;
        bool vsync = true;
    };

    struct LPG_REFLECT Settings {
        Video video;

        static constexpr double MaxVolume = 1.0;

        /* attributes can be stacked, and can name members of the class */
        LPG_ATTR() = lpg::HelpText{"0 is silent, \"1\" is full volume"};
        LPG_ATTRS() = {
            lpg::MinValue{0}, 
            lpg::MaxValue{MaxVolume}
        };
        float volume = 0.5f;
    };

}
