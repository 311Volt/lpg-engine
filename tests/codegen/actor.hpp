#pragma once

/* Sorts before health.hpp on purpose: Soldier must still be registered after the Health it contains. */

#include <alia/core/vec.hpp>
#include <lpg/core/World.hpp>

#include "health.hpp"

namespace game {

    struct LPG_ENTITY Soldier: lpg::BaseEntity {
        alia::vec3f position;

        LPG_ATTR(lpg::IsComponent{})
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
        int width = 640;
        bool vsync = true;
    };

    struct LPG_REFLECT Settings {
        Video video;

        LPG_ATTR(lpg::HelpText{"0 is silent, \"1\" is full volume"})
        float volume = 0.5f;
    };

}
