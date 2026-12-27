//
// Created by volt on 12/21/2024.
//

#ifndef LPG_ENGINE_WORLD_HPP
#define LPG_ENGINE_WORLD_HPP

#include <concepts>
#include <stdint.h>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>
#include "api.hpp"
#include "SysCounter.hpp"
#include "entity.hpp"
#include "message.hpp"
#include "Transform.hpp"

namespace lpg {

    namespace detail {
        struct ReserveEntityResult {
            void* entity;
            EntityDescriptor descriptor;
        };

        struct WorldData;
        struct Page;
        struct EntityPage;
        struct ObjectView;
    }


    /*
     * Entity and message types are registered process-wide (see Plugin.hpp); a World only holds instances.
     * Despawning while messages are being dispatched takes effect once the outermost dispatch returns.
     * Entities spawned during a broadcast do not receive it.
     *
     * A Managed component is an object like any other, in the pages of its own type, with a link to its owner.
     * The owner and all its components are constructed before any of them is sent PostSpawnMessage; this and
     * PreKillMessage go to each component before what contains it.
     *
     * Every entity and embedded component has a descriptor: the ID of its page times the page size, plus its
     * offset in the page. Each component embedded in a page of entities has a pseudo-page for this.
     * A Ref goes through an ID, which stays the same if the object is moved to another descriptor.
     *
     * Queries by radius use a grid of world positions per type, which is built at the first such query of that
     * type. Changes of transforms are only recorded, and applied to the grids by the next query by radius.
     */
    class LPG_API World {
    public:

        /* The spatial cell size is best close to the radius of typical queries. */
        explicit World(float spatialCellSize = 16.0f);
        ~World();

        World(const World&) = delete;
        World(const World&&) = delete;
        World& operator=(const World&) = delete;
        World& operator=(const World&&) = delete;

        template<typename TSystem>
        void registerSystem(const std::string& name, TSystem&& system) {
            //TODO
        }

        template<typename TEntity>
        Ref<TEntity> spawnEntity(auto&&... args) {
            int32_t entTypeId = detail::GetEntityTypeId<TEntity>();
            auto result = reserveEntity(entTypeId);
            TEntity* ent = static_cast<TEntity*>(result.entity);
            try {
                std::construct_at(ent, std::forward<decltype(args)>(args)...);
            } catch (...) {
                releaseEntity(result.descriptor);
                throw;
            }

            const AnyRef ref = postSpawnImpl(ent, entTypeId, result.descriptor);

            return {.id = ref.id, .version = ref.version};
        }

        /* False if the ref does not resolve, is to a component, or the entity is already due to be
         * despawned. Until it is destroyed, its refs still resolve. */
        bool despawnEntity(AnyRef ref);

        /* For an entity or component which lives in this World. */
        template<typename TEntity>
        [[nodiscard]] Ref<TEntity> refTo(const TEntity& entity) {
            const AnyRef ref = refToImpl(detail::GetEntityTypeId<TEntity>(), &entity);
            return {.id = ref.id, .version = ref.version};
        }

        /* Null if what the ref refers to has been destroyed. */
        template<typename TEntity>
        [[nodiscard]] auto at(this auto&& self, Ref<TEntity> ref) {
            using Result = std::conditional_t<
                std::is_const_v<std::remove_reference_t<decltype(self)>>, const TEntity*, TEntity*>;
            return static_cast<Result>(self.resolveImpl(detail::GetEntityTypeId<TEntity>(), ref));
        }

        /* Refs to the entities and components of this type which all predicates, taking TEntity&,
         * accept. */
        template<typename TEntity, typename... TPredicates>
            requires (not std::same_as<std::remove_cvref_t<TPredicates>, WithinRadius> && ...)
        std::vector<Ref<TEntity>> query(TPredicates&&... predicates) {
            int32_t entTypeId = detail::GetEntityTypeId<TEntity>();
            std::vector<TEntity*> found;
            forEachEntityImpl(entTypeId, &found, [](void* userdata, void* vpEntBeg, void* vpEntEnd) {
                auto* vFound = static_cast<std::vector<TEntity*>*>(userdata);
                auto* entBeg = static_cast<TEntity*>(vpEntBeg);
                auto* entEnd = static_cast<TEntity*>(vpEntEnd);
                for (TEntity* ent = entBeg; ent != entEnd; ++ent) {
                    vFound->push_back(ent);
                }
            });
            return refsToMatching(found, predicates...);
        }

        /* As above, limited to the entities whose world position is inside the area, in no particular order.
         * Only the cells of the grid near the area are searched. */
        template<typename TEntity>
        std::vector<Ref<TEntity>> query(const WithinRadius& area, auto&&... predicates) {
            static_assert(detail::Positioned<TEntity>, "Queries by radius need a member `lpg::Position position`");
            int32_t entTypeId = detail::GetEntityTypeId<TEntity>();
            std::vector<TEntity*> found;
            forEachEntityWithinImpl(entTypeId, area, &found, [](void* userdata, void* entity) {
                static_cast<std::vector<TEntity*>*>(userdata)->push_back(static_cast<TEntity*>(entity));
            });
            return refsToMatching(found, predicates...);
        }

        template<typename TEntity, typename TMessage>
        void sendMessage(TEntity& entity, const TMessage& msg) {
            int entTypeId = detail::GetEntityTypeId<TEntity>();
            int msgTypeID = detail::GetMessageTypeId<TMessage>();

            sendMessageImpl(entTypeId, &entity, msgTypeID, &msg);
        }

        template<typename TEntity, typename TMessage>
        void broadcastMessageToType(const TMessage& msg) {
            int entTypeId = detail::GetEntityTypeId<TEntity>();
            int msgTypeID = detail::GetMessageTypeId<TMessage>();

            broadcastMessageImpl(entTypeId, msgTypeID, &msg);
        }

        template<typename TMessage>
        void broadcastMessage(const TMessage& msg) {
            int msgTypeID = detail::GetMessageTypeId<TMessage>();

            broadcastMessageImpl(-1, msgTypeID, &msg);
        }

        /* From the local space of an entity or component which lives in this World to world space: its own
         * transform, then those of everything containing it. */
        template<typename TEntity>
        [[nodiscard]] alia::transform transformOf(const TEntity& entity) const {
            return transformOfImpl(detail::GetEntityTypeId<TEntity>(), &entity);
        }

        /* Sets the rotation so that the local x axis points at the target, given in world space, with the z axis
         * of the parent as close to up as possible. Does nothing if the target is at the entity's origin.
         * The parent's transform must be invertible, that is, have no zero scale. */
        template<typename TEntity>
        void lookAt(TEntity& entity, alia::vec3f target) {
            static_assert(detail::Oriented<TEntity>, "lookAt needs a member `lpg::Rotation rotation`");
            if (auto rotation = lookRotationImpl(detail::GetEntityTypeId<TEntity>(), &entity, target)) {
                entity.rotation = *rotation;
            }
        }

    private:
        friend class EntityRegistry;

        template<typename TEntity>
        std::vector<Ref<TEntity>> refsToMatching(std::vector<TEntity*>& found, auto&&... predicates) {
            if constexpr(sizeof...(predicates) > 0) {
                std::erase_if(found, [&](TEntity* ent) { return not (predicates(*ent) && ...); });
            }
            std::vector<Ref<TEntity>> result;
            result.reserve(found.size());
            for (const TEntity* ent: found) {
                result.push_back(refTo(*ent));
            }
            return result;
        }

        void forEachEntityImpl(int entityTypeId, void* userdata, void (*onEntity)(void* userdata, void* entBegin, void* entEnd));

        void forEachEntityWithinImpl(int entityTypeId, const WithinRadius& area, void* userdata, void (*onEntity)(void* userdata, void* entity));

        [[nodiscard]] alia::transform transformOfImpl(int entityTypeId, const void* entity) const;
        [[nodiscard]] std::optional<alia::quatf> lookRotationImpl(int entityTypeId, const void* entity, alia::vec3f target) const;

        /* Connect and disconnect the Observables of an entity and its components. */
        void attachEntity(EntityDescriptor descriptor);
        void detachEntity(EntityDescriptor descriptor);
        static void onObservableChanged(const detail::ObservationSite& site, detail::ObservableBase& observable);

        bool sendMessageImpl(int entTypeId, void* entity, int msgTypeId, const void* msg);
        bool broadcastMessageImpl(int entTypeId, int msgTypeId, const void* msg);
        AnyRef postSpawnImpl(void* entity, int32_t entityTypeId, EntityDescriptor descriptor);

        [[nodiscard]] AnyRef refToImpl(int entityTypeId, const void* entity);
        /* Null if the ref does not resolve to an object of this type. */
        [[nodiscard]] void* resolveImpl(int entityTypeId, AnyRef ref) const;

        [[nodiscard]] bool isDispatching() const;
        void flushDespawns();
        void purgeEntityType(int32_t entityTypeId);
        void releaseEntity(EntityDescriptor descriptor);

        void relocateEntity(EntityDescriptor targetDescriptor, EntityDescriptor sourceDescriptor);
        void swapEntities(EntityDescriptor targetDescriptor, EntityDescriptor sourceDescriptor);
        int32_t createNewPage(int entityTypeId);
        int32_t getFreePageId(int entityTypeId);
        detail::ReserveEntityResult reserveEntity(int32_t entityTypeId);

        /* The ID of a page is what these take. entityPageAt throws if it is not that of an EntityPage,
         * entityPageIf returns null then, and entityPageOf finds the EntityPage holding the objects of any page
         * which is in use. */
        [[nodiscard]] detail::EntityPage& entityPageAt(size_t pageId) const;
        [[nodiscard]] detail::EntityPage* entityPageIf(size_t pageId) const;
        [[nodiscard]] detail::EntityPage& entityPageOf(size_t pageId) const;
        /* Null if there is no live entity or component at this descriptor. */
        [[nodiscard]] detail::Page* findPage(EntityDescriptor descriptor) const;
        /* As above, but null for embedded components as well. */
        [[nodiscard]] detail::EntityPage* findEntityPage(EntityDescriptor descriptor) const;
        /* The descriptor must be of a live object. */
        [[nodiscard]] detail::ObjectView viewOf(EntityDescriptor descriptor) const;
        /* The type tells a component apart from whatever contains it at the same address. */
        [[nodiscard]] detail::ObjectView locate(int32_t entityTypeId, const void* address) const;

        void bindId(EntityID id, EntityDescriptor descriptor);
        std::optional<EntityID> unbindId(EntityDescriptor descriptor);
        /* The descriptor must be of a live object. Only those which a ref has been asked for have an ID. */
        AnyRef refOf(EntityDescriptor descriptor);
        [[nodiscard]] std::optional<EntityDescriptor> resolve(AnyRef ref) const;
        /* Invalidates the refs to this descriptor. */
        void retireId(EntityDescriptor descriptor);
        /* Those of an entity and its embedded components. */
        void retireIds(const detail::EntityPage& page, int offset);

        /* Creates the Managed components of an entity, and theirs. */
        void spawnManaged(EntityDescriptor descriptor);
        /* The Managed component which a member of the entity at this descriptor holds, if any. */
        [[nodiscard]] std::optional<EntityDescriptor> managedBy(EntityDescriptor descriptor, const ManagedInfo& member) const;
        /* Destroys an entity and its Managed components, without sending messages. */
        void destroyHierarchy(EntityDescriptor descriptor);
        /* Empties the member which holds this entity, if it is a Managed component. */
        void removeFromOwner(EntityDescriptor descriptor);
        /* Restores the links with the owner and the Managed components of an entity which was moved here. */
        void relinkManaged(EntityDescriptor descriptor);

        /* Of what contains this object: the entity or component it is embedded in, or its owner. */
        [[nodiscard]] std::optional<EntityDescriptor> containerOf(EntityDescriptor descriptor) const;
        [[nodiscard]] alia::vec3f worldPositionOf(EntityDescriptor descriptor) const;
        /* Identity for nothing. */
        [[nodiscard]] alia::transform worldTransformOf(std::optional<EntityDescriptor> descriptor) const;

        void markMoved(detail::EntityPage& page, int offset);
        /* Updates the grids for an entity, its components and theirs. */
        void reindex(EntityDescriptor descriptor);

        std::unique_ptr<detail::WorldData> worldData_;
    };

} // lpg

#endif //LPG_ENGINE_WORLD_HPP
