//
// Created by volt on 12/22/2024.
//

#ifndef LPG_ENGINE_ENTITY_HPP
#define LPG_ENGINE_ENTITY_HPP

#include <string_view>
#include <memory>
#include <optional>
#include <reflect>
#include <shared_mutex>
#include <span>
#include <string>
#include <typeinfo>
#include <unordered_map>
#include <vector>
#include <alia/core/vec.hpp> //TODO get rid of this dependency eventually
#include <alia/gfx/transform.hpp>

#include "api.hpp"
#include "data.hpp"
#include "NameTable.hpp"

#include "../util/StridedSpan.hpp"
#include "../util/ArrayMap.hpp"

namespace lpg {

    class World;

    struct BaseEntity {};

    template<typename T>
    concept Entity = std::is_aggregate_v<T>;

    using EntityID = uint32_t;
    using EntityVersionNumber = uint32_t;
    using EntityDescriptor = uint32_t;

    namespace detail {
        template<typename T>
        struct HandlesMessage {
            using LPGHandlesMessageTag = void;
            using Type = T;
        };
    }


#define LPG_MESSAGE_HANDLER(Type) \
    LPG_NO_UNIQUE_ADDRESS ::lpg::refl::TypeTag<::lpg::detail::HandlesMessage<Type>{}> LPG_CONCAT(lpg___msg_tag_, __LINE__)

    struct ComponentInfo {
        int entityTypeId;
        std::string name;
        int position;
        int offset;
        int size;
    };

    struct PropertyInfo {
        std::string name;
        int position;
        int offset;
    };

    struct EntityInterface {

        std::string name;
        int32_t entitySize;
        int32_t entityAlign;

        std::vector<ComponentInfo> embeddedComponents;
        std::vector<ComponentInfo> managedComponents;
        std::vector<PropertyInfo> properties;

        void (*destroy)(void*);
        /* swap and copy are null if the type does not support them; move constructs into raw memory */
        void (*swap)(void*, void*);
        void (*move)(void*, void*);
        void (*copy)(void*, void*);

        alia::vec3f (*getPosition)(void*);
        alia::vec3f (*getRotation)(void*);
        alia::vec3f (*getScale)(void*);
        alia::vec3f (*getLocalPosition)(void*);
        alia::vec3f (*getLocalRotation)(void*);
        alia::vec3f (*getLocalScale)(void*);
        void (*accumulateTransform)(void*, alia::transform&);
        void (*accumulateLocalTransform)(void*, alia::transform&);

        std::vector<int32_t> (*getChildrenIds)(void*);
        int32_t (*getParentId)(void*);
        int32_t (*getId)(void*);

        void (*toJSON)(void*, std::string&);
        void (*fromJSON)(void*, std::string&);

        int32_t (*propertyNamePerfectHash)(std::string_view);

        ArrayMap<int64_t, void(*)(void* ent, void* prop)> setProperty;
        ArrayMap<int64_t, void*(*)(void* ent)> getProperty;

        ArrayMap<int64_t, void(*)(World& world, const void* msg, void* ent)> sendMessage;
        ArrayMap<int64_t, void(*)(World& world, const void* msg, TypeErasedStridedSpan ent)> sendMessageToMany;
        ArrayMap<int64_t, void(*)(World& world, const void* msg, void* ent, size_t)> sendMessageToManyContiguous;

    };

    /* Process-wide. Entity types are identified by their unqualified name. */
    class LPG_API EntityRegistry {
    public:
        static EntityRegistry& instance();

        EntityRegistry(const EntityRegistry&) = delete;
        EntityRegistry& operator=(const EntityRegistry&) = delete;

        int32_t registerEntityType(std::string_view name, std::string_view typeKey, EntityInterface entityInterface);

        /* Destroys the entities of this type in every World, then frees the name. */
        bool unregisterEntityType(std::string_view name);

        [[nodiscard]] int32_t getEntityTypeId(std::string_view name, std::string_view typeKey) const;
        [[nodiscard]] std::optional<int32_t> findEntityTypeId(std::string_view name) const;

        /* Null if no type with this ID is registered. */
        [[nodiscard]] const EntityInterface* findInterface(int32_t entityTypeId) const;

    private:
        friend class World;
        EntityRegistry() = default;

        void attachWorld(World& world);
        void detachWorld(World& world);

        mutable std::shared_mutex mutex_;
        NameTable names_ {"entity type"};
        std::unordered_map<int32_t, std::unique_ptr<EntityInterface>> interfaces_;
        std::vector<World*> worlds_;
    };

    namespace detail {
        /* Cached per module; every module gets the same answer from the registry. */
        template<typename TEntity>
        int32_t GetEntityTypeId() {
            static const int32_t id = EntityRegistry::instance().getEntityTypeId(
                reflect::type_name<TEntity>(), typeid(TEntity).name()
            );
            return id;
        }
    }

    template<Entity TEntity>
    struct EntityQueryResult {
        std::vector<std::span<TEntity>> results;
    };


    struct AnyRef {
        using IsEntityReference = void;
        EntityID id = 0;
        EntityVersionNumber version = 0;
    };

    template<Entity TEntity>
    struct Ref {
        using IsEntityReference = void;
        using EntityType = TEntity;

        EntityID id = 0;
        EntityVersionNumber version = 0;
    };

    struct AnyChild {
        EntityID id = 0;
    };

    template<Entity TEntity>
    struct Child {
        using IsEntityChild = void;
        using EntityType = TEntity;
        EntityID id = 0;
    };

    template<Entity TEntity>
    struct Managed {
        using IsManagedComponent = void;
        using EntityType = TEntity;
    };


    struct BaseGameObject {
        EntityID id;
        EntityID parentId;

        alia::vec3f position{}, rotation{}, scale{1,1,1};
        alia::vec3f localPosition{}, localRotation{}, localScale{1,1,1};
    };


}


#endif //LPG_ENGINE_ENTITY_HPP
