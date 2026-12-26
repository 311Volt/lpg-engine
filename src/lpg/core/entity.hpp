//
// Created by volt on 12/22/2024.
//

#ifndef LPG_ENGINE_ENTITY_HPP
#define LPG_ENGINE_ENTITY_HPP

#include <string_view>
#include <memory>
#include <optional>
#include <shared_mutex>
#include <span>
#include <string>
#include <typeinfo>
#include <unordered_map>
#include <vector>
#include <alia/core/vec.hpp> //TODO get rid of this dependency eventually

#include "api.hpp"
#include "data.hpp"
#include "NameTable.hpp"
#include "Transform.hpp"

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

    struct ComponentInfo {
        int entityTypeId;
        std::string name;
        int memberIndex;
        int offset;
        int size;
        int parent; // index of the containing component in the same list, -1 for the entity itself
        detail::TransformOffsets transform; // relative to the component
    };

    struct PropertyInfo {
        std::string name;
        int position;
        int offset;
    };

    /* An Observable data member of an entity, or of one of its embedded components. */
    struct ObservableInfo {
        int ownerTypeId; // of the component which has the member, -1 if the entity itself does
        int ownerOffset;
        int offset; // of the member, from the start of the entity like ownerOffset
        bool isTransformPart;
        detail::ObservableBase* (*get)(void* member);
    };

    struct EntityInterface {

        std::string name;
        int32_t entitySize;
        int32_t entityAlign;

        std::vector<ComponentInfo> embeddedComponents;
        std::vector<ComponentInfo> managedComponents;
        std::vector<PropertyInfo> properties;
        std::vector<ObservableInfo> observables;
        detail::TransformOffsets transform;

        void (*destroy)(void*);
        /* swap and copy are null if the type does not support them; move constructs into raw memory */
        void (*swap)(void*, void*);
        void (*move)(void*, void*);
        void (*copy)(void*, void*);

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
                refl::type_name<TEntity>(), typeid(TEntity).name()
            );
            return id;
        }
    }

    template<Entity TEntity>
    struct EntityQueryResult {
        std::vector<std::span<TEntity>> results;
    };


    /* Refers to an entity or embedded component of a World, see World::at. It resolves until that is destroyed;
     * a default-constructed one never does. */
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

        operator AnyRef() const {
            return {.id = id, .version = version};
        }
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


}


#endif //LPG_ENGINE_ENTITY_HPP
