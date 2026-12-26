//
// Created by volt on 2025-01-07.
//

// Only include this header in translation units that are meant to contain generated code for an entity type.


#ifndef LPG_ENGINE_SRC_LPG_CORE_ENTITY_CODEGEN_HPP_
#define LPG_ENGINE_SRC_LPG_CORE_ENTITY_CODEGEN_HPP_

#include <ranges>
#include <vector>
#include <typeindex>
#include <concepts>
#include "data.hpp"
#include "message.hpp"
#include "entity.hpp"
#include "World.hpp"

namespace lpg {

    namespace detail {


#define LPG_DATA_MEMBER_OR_DEFAULT(Var, MemberName, Default, ...) \
    [&](){ \
        if constexpr(requires{(Var).MemberName;}) { \
            return (Var).MemberName; \
        } \
        return (Default); \
    }()

        /* Also enforces that the parts of a transform are where the offsets say they are. */
        template<typename TObject>
        TransformOffsets GetTransformOffsets() {
            TransformOffsets result;
            refl::for_each_decl<TObject>([&](auto I) {
                using FieldType = refl::member_type<I, TObject>;
                constexpr std::string_view name = refl::member_name<I, TObject>();
                static_assert(std::is_same_v<FieldType, Position> == (name == "position"),
                    "The data member called `position` must be an lpg::Position, and no other member may be one");
                static_assert(std::is_same_v<FieldType, Rotation> == (name == "rotation"),
                    "The data member called `rotation` must be an lpg::Rotation, and no other member may be one");
                static_assert(std::is_same_v<FieldType, Scale> == (name == "scale"),
                    "The data member called `scale` must be an lpg::Scale, and no other member may be one");

                if constexpr(std::is_same_v<FieldType, Position>) {
                    result.position = refl::member_offset<I, TObject>();
                } else if constexpr(std::is_same_v<FieldType, Rotation>) {
                    result.rotation = refl::member_offset<I, TObject>();
                } else if constexpr(std::is_same_v<FieldType, Scale>) {
                    result.scale = refl::member_offset<I, TObject>();
                }
            });
            return result;
        }

        template<typename TObject, int N>
        inline constexpr bool IsEmbeddedComponent = refl::has_member_attr<IsComponent, N, TObject>()
            || requires{typename refl::member_type<N, TObject>::IsEntity;};

        /* Appends the components of TObject, each followed by its own. */
        template<typename TObject>
        void AddEmbeddedComponents(std::vector<ComponentInfo>& result, int baseOffset = 0, int parent = -1) {
            refl::for_each_decl<TObject>([&](auto I) {
                using FieldType = refl::member_type<I, TObject>;

                if constexpr(IsEmbeddedComponent<TObject, I>) {
                    static_assert(Reflected<FieldType>, "Components must be LPG_ENTITY types with their .gen.hpp included");
                    const int fieldOffset = baseOffset + refl::member_offset<I, TObject>();
                    const int index = static_cast<int>(result.size());
                    result.push_back(ComponentInfo {
                        .entityTypeId = GetEntityTypeId<FieldType>(),
                        .name = std::string(refl::member_name<I, TObject>()),
                        .memberIndex = I,
                        .offset = fieldOffset,
                        .size = sizeof(FieldType),
                        .parent = parent,
                        .transform = GetTransformOffsets<FieldType>()
                    });
                    AddEmbeddedComponents<FieldType>(result, fieldOffset, index);
                }
            });
        }

        /* The Observables of TObject and of its components. */
        template<typename TObject>
        void AddObservables(std::vector<ObservableInfo>& result, int ownerTypeId = -1, int baseOffset = 0) {
            refl::for_each_decl<TObject>([&](auto I) {
                using FieldType = refl::member_type<I, TObject>;

                if constexpr(std::derived_from<FieldType, ObservableBase>) {
                    result.push_back(ObservableInfo {
                        .ownerTypeId = ownerTypeId,
                        .ownerOffset = baseOffset,
                        .offset = baseOffset + refl::member_offset<I, TObject>(),
                        .isTransformPart = std::is_same_v<FieldType, Position>
                            || std::is_same_v<FieldType, Rotation> || std::is_same_v<FieldType, Scale>,
                        .get = [](void* member) -> ObservableBase* { return static_cast<FieldType*>(member); }
                    });
                } else if constexpr(IsEmbeddedComponent<TObject, I>) {
                    AddObservables<FieldType>(result, GetEntityTypeId<FieldType>(), baseOffset + refl::member_offset<I, TObject>());
                }
            });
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

        template<typename TEntity, typename TMessage>
        void AddMessageHandler(EntityInterface& result) {
            const int messageTypeId = GetMessageTypeId<TMessage>();

            result.sendMessage[messageTypeId] = [](World& world, const void* vpMsg, void* vpEnt) {
                InvokeHandler(world, *static_cast<TEntity*>(vpEnt), *static_cast<const TMessage*>(vpMsg));
            };
            result.sendMessageToMany[messageTypeId] = [](World& world, const void* vpMsg, TypeErasedStridedSpan tssEntities) {
                const auto& message = *static_cast<const TMessage*>(vpMsg);
                auto entities = tssEntities.interpretAs<TEntity>();

                for (auto& entity : entities) {
                    InvokeHandler(world, entity, message);
                }
            };
            result.sendMessageToManyContiguous[messageTypeId] = [](World& world, const void* vpMsg, void* vpArrEnt, size_t arrSize) {
                const auto& message = *static_cast<const TMessage*>(vpMsg);
                TEntity* firstEntity = static_cast<TEntity*>(vpArrEnt);

                for (auto& entity : std::span {firstEntity, arrSize}) {
                    InvokeHandler(world, entity, message);
                }
            };
        }

        template<typename TEntity, typename... TMessages>
        void AddMessageHandlers(EntityInterface& result, TypeList<TMessages...>) {
            (AddMessageHandler<TEntity, TMessages>(result), ...);
        }

        template<typename TEntity>
        EntityInterface GenerateEntityInterface();

    }



    /* Every message type the entity handles, and every component type it embeds, must already be registered. */
    template<typename TEntity>
    inline EntityInterface CreateEntityInterface() {
        static_assert(Reflected<TEntity>,
            "No metadata for this type: annotate it with LPG_ENTITY and include its .gen.hpp");
        // skipped for rejected types, so that the message above is not buried in other errors
        if constexpr(Reflected<TEntity>) {
            return detail::GenerateEntityInterface<TEntity>();
        } else {
            return {};
        }
    }

    template<typename TEntity>
    inline EntityInterface detail::GenerateEntityInterface() {
        EntityInterface result {};

        result.name = refl::type_name<TEntity>();

        result.entitySize = sizeof(TEntity);
        result.entityAlign = alignof(TEntity);

        detail::AddEmbeddedComponents<TEntity>(result.embeddedComponents);

        //TODO managed components

        detail::AddObservables<TEntity>(result.observables);
        result.transform = detail::GetTransformOffsets<TEntity>();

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

        result.getId = [](void* entity) -> int32_t {
            TEntity* entityPtr = static_cast<TEntity*>(entity);
            return LPG_DATA_MEMBER_OR_DEFAULT(*entityPtr, id, -1);
        };

        detail::AddMessageHandlers<TEntity>(result, typename TypeMeta<TEntity>::Handles{});

        return result;
    }

}

#endif //LPG_ENGINE_SRC_LPG_CORE_ENTITY_CODEGEN_HPP_
