#include <entities/Particle.gen.hpp>
#include <entities/Player.gen.hpp>
#include <entities/Terrain.gen.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace demo {

    namespace {

        class PerlinNoiseGenerator
        {
        public:
            PerlinNoiseGenerator(uint32_t seed): seed(seed) {}

            float operator()(alia::vec2f pos, int octaves = 1)
            {
                octaves = std::max(1, octaves);
                float sum = 0, max = 0;
                for(int i=0; i<octaves; i++) {
                    double coeff = 1.0 / (1 << i);
                    max += coeff;
                    sum += baseOctave(pos * (1<<i)) * coeff;
                }
                return sum / max;
            }

            float baseOctave(alia::vec2f pos)
            {
                // https://en.wikipedia.org/wiki/Perlin_noise
                alia::vec2f floorPos(std::floor(pos.x), std::floor(pos.y));
                auto interp = pos - floorPos;

                float n[4];
                for(int i=0; i<4; i++) {
                    alia::vec2f ipos = floorPos + alia::vec2f(!!(i&1), !!(i&2));
                    alia::vec2f gradient = randomGradient(alia::vec2i(ipos));
                    alia::vec2f offset = pos - ipos;
                    n[i] = gradient.x * offset.x + gradient.y * offset.y;
                }

                float ix0 = interpolate(n[0], n[1], interp.x);
                float ix1 = interpolate(n[2], n[3], interp.x);

                return std::clamp(interpolate(ix0, ix1, interp.y), -1.0f, 1.0f) * 0.5 + 0.5;
            }
        private:
            uint32_t seed;

            static float interpolate(float a, float b, float weight)
            {
                weight = std::clamp(weight, 0.0f, 1.0f);
                return (b - a) * (3.0 - weight * 2.0) * weight * weight + a;
            }

            alia::vec2f randomGradient(alia::vec2i pos)
            {
                uint32_t a = pos.x * 89733 + pos.y * 2879327 + 0xB16B00B5;
                a = a<<13 | a>>19;
                a ^= seed;
                a *= 0xD398A93F;
                return alia::vec2f(std::cos(a), std::sin(a));
            }
        };

    } // namespace

    void Terrain::msg(const lpg::PostSpawnMessage&) {
        PerlinNoiseGenerator perlin(seed);
        heights.resize(static_cast<size_t>(size) * size);
        for (int y = 0; y < size; ++y) {
            for (int x = 0; x < size; ++x) {
                heights[y * size + x] = maxHeight * perlin(alia::vec2f(x, y) * 0.01f, 8);
            }
        }
    }

    float Terrain::heightAt(float x, float y) const {
        x = std::clamp(x, 0.0f, float(size - 1));
        y = std::clamp(y, 0.0f, float(size - 1));
        const int cellX = std::min(static_cast<int>(x), size - 2);
        const int cellY = std::min(static_cast<int>(y), size - 2);
        const float fx = x - cellX;
        const float fy = y - cellY;

        const float h10 = vertexHeight(cellX + 1, cellY);
        const float h01 = vertexHeight(cellX, cellY + 1);
        if (fx + fy <= 1.0f) {
            const float h00 = vertexHeight(cellX, cellY);
            return h00 + (h10 - h00) * fx + (h01 - h00) * fy;
        }
        const float h11 = vertexHeight(cellX + 1, cellY + 1);
        return h11 + (h01 - h11) * (1 - fx) + (h10 - h11) * (1 - fy);
    }

    void Particle::msg(lpg::World& world, lpg::FixedUpdateMessage<lpg::SysFreq::Div0001_360Hz> update) {
        const auto deltaTime = static_cast<float>(update.fixedDeltaTime());
        velocity.z -= Gravity * deltaTime;
        position += velocity * deltaTime;
        if (position.z < 0) {
            world.despawnEntity(world.refTo(*this));
        }
    }

    void Player::msg(Look look) {
        // short of straight up and down, where the view has no defined right
        pitch = std::clamp(pitch + look.pitch, -1.5706f, 1.5706f);
        yaw = std::fmod(yaw + look.yaw, 2 * std::numbers::pi_v<float>);
    }

    alia::vec3f Player::lookDirection() const {
        return alia::vec3f(
            std::cos(pitch) * std::cos(yaw),
            std::cos(pitch) * std::sin(yaw),
            std::sin(-pitch)
        ).normalized();
    }

    void Player::msg(lpg::World& world, lpg::FixedUpdateMessage<lpg::SysFreq::Div0001_360Hz> update) {
        const Terrain* ground = world.at(terrain);
        if (not ground) {
            return;
        }
        walk(*ground, static_cast<float>(update.fixedDeltaTime()));
        emitParticles(world, update.fixedDeltaTime());
    }

    void Player::walk(const Terrain& ground, float deltaTime) {
        const alia::vec3f ahead(std::cos(yaw), std::sin(yaw), 0);
        const alia::vec3f right(-std::sin(yaw), std::cos(yaw), 0);
        alia::vec3f direction = ahead * input.forward + right * input.strafe;
        if (direction.length_squared() > 1) {
            direction = direction.normalized();
        }
        const alia::vec3f step = direction * (WalkSpeed * deltaTime);

        if (grounded && input.jump) {
            verticalSpeed = JumpSpeed;
            grounded = false;
        }

        alia::vec3f next = position.get() + step;
        const float edge = float(ground.size - 1);
        next.x = std::clamp(next.x, 0.0f, edge);
        next.y = std::clamp(next.y, 0.0f, edge);

        if (not grounded) {
            verticalSpeed -= Gravity * deltaTime;
        }
        next.z += verticalSpeed * deltaTime;

        const float floor = ground.heightAt(next.x, next.y);
        // a walking player follows the ground downhill, up to this slope, instead of falling in small hops
        constexpr float MaxSnapSlope = 2.0f;
        const float snapDistance = grounded ? step.length() * MaxSnapSlope : 0.0f;
        grounded = next.z <= floor + snapDistance;
        if (grounded) {
            next.z = floor;
            verticalSpeed = 0;
        }
        position = next;
    }

    void Player::emitParticles(lpg::World& world, double deltaTime) {
        if (not input.fire) {
            pendingParticles = 0;
            return;
        }

        std::uniform_real_distribution<float> offset(-ParticleSpread, ParticleSpread);
        pendingParticles += ParticlesPerSecond * deltaTime;
        for (; pendingParticles >= 1.0; pendingParticles -= 1.0) {
            Particle* particle = world.at(world.spawnEntity<Particle>());
            const alia::vec3f jitter {offset(random), offset(random), offset(random)};
            particle->position = position.get();
            particle->velocity = (lookDirection() + jitter) * ParticleSpeed;
        }
    }

}
