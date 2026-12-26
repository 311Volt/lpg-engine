#pragma once

/* The types of the sample plugin. The host includes them too, to be able to spawn and inspect them. */

#include <alia/core/vec.hpp>
#include <lpg/core/World.hpp>
#include <lpg/entities/Character.hpp>
#include <lpg/entities/PerlinNoiseTerrain.hpp>

namespace sample {

    struct LPG_MESSAGE Fire {
        int shots;
    };

    struct LPG_ENTITY Magazine {
        LPG_ATTRS() = {lpg::MinValue{0}, lpg::MaxValue{30}};
        int rounds = 30;

        void msg(Fire fire) {
            rounds -= fire.shots;
        }
    };

    struct LPG_ENTITY Turret: lpg::BaseEntity {
        lpg::Position position;

        LPG_ATTR() = lpg::IsComponent{};
        Magazine magazine;

        /* an entity type of the engine, embedded in one of the plugin's */
        LPG_ATTR() = lpg::IsComponent{};
        lpg::PerlinNoiseTerrain ground;

        double aliveFor = 0;

        void msg(const lpg::UpdateMessage& update) {  // a core message of the engine
            aliveFor += update.deltaTime;
        }

        void msg(lpg::DupaMessage message) {  // a message declared by one of the engine's entities
            position += {0, message.amount, 0};
        }

        void msg(lpg::World&, Fire fire) {
            magazine.rounds -= fire.shots;
        }
    };

    struct LPG_REFLECT TurretSettings {
        float range = 100;
    };

}
