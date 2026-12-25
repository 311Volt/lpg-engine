//
// Created by volt on 2025-01-07.
//

// Only include this header in translation units that are meant to contain generated code for an entity type.


#ifndef LPG_ENGINE_SRC_LPG_CORE_ENTITY_CODEGEN_HPP_
#define LPG_ENGINE_SRC_LPG_CORE_ENTITY_CODEGEN_HPP_

#include <reflect>
#include <ranges>
#include <vector>
#include <typeindex>
#include <concepts>
#include "data.hpp"
#include "message.hpp"
#include "entity.hpp"
#include "World.hpp"

#include <alia/core/vec.hpp>
#include <alia/gfx/transform.hpp>

namespace lpg {

    namespace detail {


#define LPG_DATA_MEMBER_OR_DEFAULT(Var, MemberName, Default, ...) \
    [&](){ \
        if constexpr(requires{(Var).MemberName;}) { \
            return (Var).MemberName; \
        } \
        return (Default); \
    }()

        template<typename TEntity>
        inline std::vector<ComponentInfo> GetEntityEmbeddedComponentsInfo(int baseOffset = 0) {
            std::vector<ComponentInfo> result;

            refl::for_each_decl<TEntity>([&](auto I) {
                using FieldType = refl::member_type<I, TEntity>;

                if constexpr(refl::has_member_attr<IsComponent, I, TEntity>() || requires{typename FieldType::IsEntity;}) {
                    int fieldOffset = baseOffset + refl::member_offset<I, TEntity>();
                    result.push_back(ComponentInfo {
                        .entityTypeId = GetEntityTypeId<FieldType>(),
                        .name = std::string(refl::member_name<I, TEntity>()),
                        .position = I,
                        .offset = fieldOffset,
                        .size = sizeof(FieldType)
                    });

                    auto subResult = GetEntityEmbeddedComponentsInfo<FieldType>(fieldOffset);
                    result.insert(result.end(), subResult.begin(), subResult.end());
                }

            });

            return result;

        }


        template<typename TEntity>
        alia::vec3f EntGetPosition(const TEntity& entity) {
            return LPG_DATA_MEMBER_OR_DEFAULT(entity, position, alia::vec3f{});
        }

        template<typename TEntity>
        alia::vec3f EntGetLocalPosition(const TEntity& entity) {
            return LPG_DATA_MEMBER_OR_DEFAULT(entity, localPosition, alia::vec3f{});
        }

        template<typename TEntity>
        alia::vec3f EntGetScale(const TEntity& entity) {
            static constexpr alia::vec3f defaultScale {1,1,1};
            return LPG_DATA_MEMBER_OR_DEFAULT(entity, scale, defaultScale);
        }

        template<typename TEntity>
        alia::vec3f EntGetLocalScale(const TEntity& entity) {
            static constexpr alia::vec3f defaultScale {1,1,1};
            return LPG_DATA_MEMBER_OR_DEFAULT(entity, localScale, defaultScale);
        }

        template<typename TEntity>
        alia::vec3f EntGetRotation(const TEntity& entity) {
            return LPG_DATA_MEMBER_OR_DEFAULT(entity, rotation, alia::vec3f{});
        }

        template<typename TEntity>
        alia::vec3f EntGetLocalRotation(const TEntity& entity) {
            return LPG_DATA_MEMBER_OR_DEFAULT(entity, localRotation, alia::vec3f{});
        }

        /* Appends rotations about x, then y, then z. Angles are in radians. */
        inline void RotateByEuler(alia::transform& transform, alia::vec3f angles) {
            transform.then_rotate_x(angles.x).then_rotate_y(angles.y).then_rotate_z(angles.z);
        }

        template<typename TEntity>
        void EntApplyTransform(const TEntity& entity, alia::transform& transform) {
            if constexpr(reflect::has_member_name<TEntity, "rotation">) {
                RotateByEuler(transform, EntGetRotation(entity));
            }
            if constexpr(reflect::has_member_name<TEntity, "scale">) {
                transform.then_scale(EntGetScale(entity));
            }
            if constexpr(reflect::has_member_name<TEntity, "position">) {
                transform.then_translate(EntGetPosition(entity));
            }
        }

        template<typename TEntity>
        void EntApplyLocalTransform(const TEntity& entity, alia::transform& transform) {
            if constexpr(reflect::has_member_name<TEntity, "localRotation">) {
                RotateByEuler(transform, EntGetLocalRotation(entity));
            }
            if constexpr(reflect::has_member_name<TEntity, "localScale">) {
                transform.then_scale(EntGetLocalScale(entity));
            }
            if constexpr(reflect::has_member_name<TEntity, "localPosition">) {
                transform.then_translate(EntGetLocalPosition(entity));
            }
        }


        /* Passes the world to handlers declared as msg(World&, TMessage), otherwise calls msg(TMessage). */
        template<typename TEntity, typename TMessage>
        void InvokeHandler(World& world, TEntity& entity, const TMessage& message) {
            if constexpr(requires{entity.msg(world, message);}) {
                entity.msg(world, message);
            } else {
                entity.msg(message);
            }
        }

        template<typename TEntity>
        EntityInterface GenerateEntityInterface();

    }



    /* Every message type the entity handles, and every component type it embeds, must already be registered. */
    template<typename TEntity>
    inline EntityInterface CreateEntityInterface() {
        static_assert(not refl::has_raw_array_member<TEntity>(),
            "Entities cannot have raw array members (use std::array) or more than 64 members");
        // skipped for rejected types, so that the message above is not buried in reflection errors
        if constexpr(not refl::has_raw_array_member<TEntity>()) {
            return detail::GenerateEntityInterface<TEntity>();
        } else {
            return {};
        }
    }

    template<typename TEntity>
    inline EntityInterface detail::GenerateEntityInterface() {
        EntityInterface result {};

        result.name = reflect::type_name<TEntity>();

        result.entitySize = sizeof(TEntity);
        result.entityAlign = alignof(TEntity);

        result.embeddedComponents = detail::GetEntityEmbeddedComponentsInfo<TEntity>();

        //TODO managed components

        result.destroy = [](void* entity) {
            TEntity* entityPtr = static_cast<TEntity*>(entity);
            std::destroy_at(entityPtr);
        };

        if constexpr(std::is_swappable_v<TEntity>) {
            result.swap = [](void* entity1, void* entity2) {
                using std::swap;
                swap(*static_cast<TEntity*>(entity1), *static_cast<TEntity*>(entity2));
            };
        }

        if constexpr(std::is_copy_assignable_v<TEntity>) {
            result.copy = [](void* entity1, void* entity2) {
                *static_cast<TEntity*>(entity1) = *static_cast<TEntity*>(entity2);
            };
        }

        result.move = [](void* entity1, void* entity2) {
            std::construct_at(static_cast<TEntity*>(entity1), std::move(*static_cast<TEntity*>(entity2)));
        };

        result.getPosition = [](void* entity) -> alia::vec3f {
            return detail::EntGetPosition(*static_cast<const TEntity*>(entity));
        };
        result.getLocalPosition = [](void* entity) -> alia::vec3f {
            return detail::EntGetLocalPosition(*static_cast<const TEntity*>(entity));
        };

        result.getScale = [](void* entity) -> alia::vec3f {
            return detail::EntGetScale(*static_cast<const TEntity*>(entity));
        };
        result.getLocalScale = [](void* entity) -> alia::vec3f {
            return detail::EntGetLocalScale(*static_cast<const TEntity*>(entity));
        };

        result.getRotation = [](void* entity) -> alia::vec3f {
            return detail::EntGetRotation(*static_cast<const TEntity*>(entity));
        };
        result.getLocalRotation = [](void* entity) -> alia::vec3f {
            return detail::EntGetLocalRotation(*static_cast<const TEntity*>(entity));
        };

        result.getId = [](void* entity) -> int32_t {
            TEntity* entityPtr = static_cast<TEntity*>(entity);
            return LPG_DATA_MEMBER_OR_DEFAULT(*entityPtr, id, -1);
        };

        result.accumulateTransform = [](void* entity, alia::transform& transform) {
            TEntity* entityPtr = static_cast<TEntity*>(entity);
            detail::EntApplyTransform(*entityPtr, transform);
        };

        result.accumulateLocalTransform = [](void* entity, alia::transform& transform) {
            TEntity* entityPtr = static_cast<TEntity*>(entity);
            detail::EntApplyLocalTransform(*entityPtr, transform);
        };


        std::apply([&](auto&&... tpl) {
            ([&]<typename T>(T&&) {
                using ArgT = std::remove_cvref_t<T>;
                if constexpr(requires{typename ArgT::LPGHandlesMessageTag;}) {
                    using MessageType = typename ArgT::Type;
                    const int messageTypeId = detail::GetMessageTypeId<MessageType>();
                    if (result.sendMessage.contains(messageTypeId)) {
                        throw std::runtime_error(
                            "LPG_MESSAGE_HANDLER must appear exactly once for each message type, however, a duplicate was detected for "
                            + std::string(reflect::type_name<MessageType>())
                            + " when generating code for the entity "
                            + std::string(reflect::type_name<TEntity>())
                        );
                    }

                    result.sendMessage[messageTypeId] = [](World& world, const void* vpMsg, void* vpEnt) {
                        detail::InvokeHandler(
                            world, *static_cast<TEntity*>(vpEnt), *static_cast<const MessageType*>(vpMsg));
                    };
                    result.sendMessageToMany[messageTypeId] = [](World& world, const void* vpMsg, TypeErasedStridedSpan tssEntities) {
                        const auto& message = *static_cast<const MessageType*>(vpMsg);
                        auto entities = tssEntities.interpretAs<TEntity>();

                        for (auto& entity : entities) {
                            detail::InvokeHandler(world, entity, message);
                        }
                    };
                    result.sendMessageToManyContiguous[messageTypeId] = [](World& world, const void* vpMsg, void* vpArrEnt, size_t arrSize) {
                        const auto& message = *static_cast<const MessageType*>(vpMsg);
                        TEntity* firstEntity = static_cast<TEntity*>(vpArrEnt);

                        for (auto& entity : std::span {firstEntity, arrSize}) {
                            detail::InvokeHandler(world, entity, message);
                        }
                    };

                }
            }(tpl), ...);
        }, refl::all_type_tags<TEntity>());

        return result;
    }

}

#endif //LPG_ENGINE_SRC_LPG_CORE_ENTITY_CODEGEN_HPP_
