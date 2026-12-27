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

    namespace detail {
        class ManagedBase;
    }

    /* A Managed data member of an entity, or of one of its embedded components. */
    struct ManagedInfo {
        int entityTypeId;
        std::string name;
        int memberIndex;
        int offset; // of the member, from the start of the entity
        int parent; // index of the embedded component which has the member, -1 for the entity itself
        detail::ManagedBase* (*get)(void* member);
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
        std::vector<ManagedInfo> managedComponents;
        std::vector<PropertyInfo> properties;
        std::vector<ObservableInfo> observables;
        detail::TransformOffsets transform;

        /* value-initializes into raw memory; null if the type cannot be default-constructed */
        void (*construct)(void*);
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

        /* Send to every object of an entity and its components, embedded or managed, which handles the message,
         * each after its own components. Null if none does. */
        void (*sendPostSpawn)(World& world, void* ent);
        void (*sendPreKill)(World& world, void* ent);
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

    namespace detail {
        /* What the World sets in a Managed. It belongs to the member's address, so copying and moving leave it
         * alone. */
        class ManagedBase {
        protected:
            ManagedBase() = default;
            ManagedBase(const ManagedBase&) {}
            ManagedBase& operator=(const ManagedBase&) { return *this; }
            ~ManagedBase() = default;

            void* object_ = nullptr;
            AnyRef ref_ {};

        private:
            friend class ::lpg::World;
        };
    }

    /*
     * A component which is stored in an array of its own type beside the page of its owner, not inside what
     * contains it. It differs from an embedded component only in that layout: the World creates and destroys it
     * along with its owner.
     *
     * It is null outside a World. Copying, moving or assigning the owner does not affect the component.
     */
    template<Entity TEntity>
    class Managed: public detail::ManagedBase {
    public:
        using EntityType = TEntity;

        Managed() = default;

        [[nodiscard]] TEntity* get() { return static_cast<TEntity*>(object_); }
        [[nodiscard]] const TEntity* get() const { return static_cast<const TEntity*>(object_); }

        TEntity* operator->() { return get(); }
        const TEntity* operator->() const { return get(); }
        TEntity& operator*() { return *get(); }
        const TEntity& operator*() const { return *get(); }

        explicit operator bool() const { return object_ != nullptr; }

        [[nodiscard]] Ref<TEntity> ref() const { return {.id = ref_.id, .version = ref_.version}; }
    };


}


#endif //LPG_ENGINE_ENTITY_HPP
