#pragma once

#include <random>

#include <alia/core/vec.hpp>
#include <lpg/core/World.hpp>

#include "Terrain.hpp"

namespace demo {

    /* What the player is being told to do, until the next one of these. */
    struct LPG_MESSAGE PlayerInput {
        float forward;  // -1 to 1
        float strafe;   // -1 to 1, positive is to the right
        bool jump;
        bool fire;
    };

    struct LPG_MESSAGE Look {
        float pitch;    // radians, positive is down
        float yaw;      // radians
    };

    /* Walks on the terrain. The position is that of the feet. */
    struct LPG_ENTITY Player: lpg::BaseEntity {
        static constexpr float EyeHeight = 2.0f;
        static constexpr float WalkSpeed = 12.0f;
        static constexpr float JumpSpeed = 12.0f;
        static constexpr double ParticlesPerSecond = 7200.0;
        static constexpr float ParticleSpeed = 40.0f;
        static constexpr float ParticleSpread = 0.12f;

        lpg::Position position;
        lpg::Ref<Terrain> terrain;

        float pitch = 0;
        float yaw = 0;
        float verticalSpeed = 0;
        bool grounded = false;
        PlayerInput input {};

        double pendingParticles = 0;
        std::minstd_rand random;

        void msg(PlayerInput newInput) {
            input = newInput;
        }

        void msg(Look look);
        void msg(lpg::World& world, lpg::FixedUpdateMessage<lpg::SysFreq::Div0001_360Hz> update);

        [[nodiscard]] alia::vec3f lookDirection() const;

        [[nodiscard]] alia::vec3f eyePosition() const {
            return position.get() + alia::vec3f(0, 0, EyeHeight);
        }

        void walk(const Terrain& ground, float deltaTime);
        void emitParticles(lpg::World& world, double deltaTime);
    };

}
