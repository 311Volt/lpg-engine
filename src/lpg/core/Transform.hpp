#ifndef LPG_ENGINE_TRANSFORM_HPP
#define LPG_ENGINE_TRANSFORM_HPP

#include <concepts>
#include <cstddef>
#include <cstdint>

#include <alia/core/quat.hpp>
#include <alia/core/vec.hpp>
#include <alia/gfx/transform.hpp>

#include "Observable.hpp"

namespace lpg {

    /*
     * The parts of a transform. An entity or component has any of them, as the data members called
     * `position`, `rotation` and `scale`; a missing one is the identity. They are relative to the parent,
     * which for an embedded component is whatever contains it. Scale applies first, then rotation, then position.
     * The position can also be a plain vector, see the Unobserved attribute.
     *
     * They are classes rather than aliases, to tell them apart from other Observables of the same types.
     */
    class Position: public Observable<alia::vec3f> {
    public:
        using Observable::Observable;
        using Observable::operator=;

        Position() = default;
    };

    class Rotation: public Observable<alia::quatf> {
    public:
        using Observable::Observable;
        using Observable::operator=;

        Rotation() = default;
    };

    class Scale: public Observable<alia::vec3f> {
    public:
        using Observable::Observable;
        using Observable::operator=;

        Scale(): Observable(alia::vec3f{1, 1, 1}) {}
    };

    /* Query filter: world positions at most radius away from center. */
    struct WithinRadius {
        alia::vec3f center;
        float radius;
    };

    [[nodiscard]] inline WithinRadius withinRadius(alia::vec3f center, float radius) {
        return {center, radius};
    }

    namespace detail {
        template<typename T>
        concept Positioned = requires(T object) { requires std::same_as<decltype(object.position), Position>; };

        template<typename T>
        concept Oriented = requires(T object) { requires std::same_as<decltype(object.rotation), Rotation>; };

        /* Where an entity or component type keeps the parts of its transform, -1 for the ones it lacks. */
        struct TransformOffsets {
            int32_t position = -1;
            int32_t rotation = -1;
            int32_t scale = -1;
            bool unobservedPosition = false; // the position is a plain alia::vec3f, not a Position

            /* From the local space of the object at this address to the space of its parent. */
            [[nodiscard]] alia::vec3f apply(const std::byte* object, alia::vec3f point) const {
                if (scale >= 0) {
                    point = point.scaled(part<Scale>(object, scale));
                }
                if (rotation >= 0) {
                    point = part<Rotation>(object, rotation).apply(point);
                }
                if (position >= 0) {
                    point += positionOf(object);
                }
                return point;
            }

            /* The same as apply(), as a matrix. */
            [[nodiscard]] alia::transform matrix(const std::byte* object) const {
                alia::transform result = alia::transform::identity();
                if (scale >= 0) {
                    result.then_scale(part<Scale>(object, scale));
                }
                if (rotation >= 0) {
                    result.then_rotate(part<Rotation>(object, rotation));
                }
                if (position >= 0) {
                    result.then_translate(positionOf(object));
                }
                return result;
            }

            /* Only for objects which have a position. */
            [[nodiscard]] const alia::vec3f& positionOf(const std::byte* object) const {
                return unobservedPosition
                    ? *reinterpret_cast<const alia::vec3f*>(object + position)
                    : part<Position>(object, position);
            }

        private:
            template<typename TPart>
            static const typename TPart::ValueType& part(const std::byte* object, int32_t offset) {
                return reinterpret_cast<const TPart*>(object + offset)->get();
            }
        };
    } // namespace detail

} // lpg

#endif //LPG_ENGINE_TRANSFORM_HPP
