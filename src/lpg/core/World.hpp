//
// Created by volt on 12/21/2024.
//

#ifndef LPG_ENGINE_WORLD_HPP
#define LPG_ENGINE_WORLD_HPP

#include <concepts>
#include <functional>
#include <stdint.h>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>
#include "api.hpp"
#include "SysCounter.hpp"
#include "entity.hpp"
#include "message.hpp"
#include "Transform.hpp"
#include "../util/SpanList.hpp"

namespace lpg {

    namespace detail {
        struct ReserveEntityResult {
            void* entity;
            EntityDescriptor descriptor;
        };

        struct WorldData;
        struct ObjectArray;
        struct OwningEntityPage;
        struct ManagedEntityPage;
        class EntityPage;
    }

    class World;

    /* What World::registerSystem takes: exec(World&, double deltaTime) or exec(double deltaTime). */
    template<typename T>
    concept System = requires(T& system, World& world, double deltaTime) { system.exec(world, deltaTime); }
        || requires(T& system, double deltaTime) { system.exec(deltaTime); };


    /*
     * Entity and message types are registered process-wide (see Plugin.hpp); a World only holds instances.
     * Despawning while messages are being dispatched takes effect once the outermost dispatch returns.
     * Entities spawned during a broadcast do not receive it.
     *
     * An entity and all its components are constructed before any of them is sent PostSpawnMessage; this and
     * PreKillMessage go to each component before what contains it.
     *
     * Every entity and component has a descriptor: the ID of its page times the page size, plus its offset in
     * the page. Each component of a page of entities has a page of its own, embedded or Managed, in which it is
     * at the offset of its entity.
     * A Ref goes through an ID, which stays the same if the object is moved to another descriptor.
     *
     * Queries by radius use a grid of world positions per type, which is built at the first such query of that
     * type. Changes of transforms are only recorded, and applied to the grids by the next query by radius.
     *
     * Time passes through tick, which advances SystemCounters at MasterSystemFrequency. Of each of those steps,
     * first the FixedUpdateMessage of every due frequency is broadcast, fastest first, then the systems which are
     * due run, in the order of registration. After the last step UpdateMessage is broadcast, then the systems
     * without a frequency run.
     */
    class LPG_API World {
    public:

        /* More time than this is not caught up with by one tick, so that slow steps cannot pile up. */
        static constexpr double MaxCatchUpSeconds = 0.25;

        /* The spatial cell size is best close to the radius of typical queries. */
        explicit World(float spatialCellSize = 16.0f);
        ~World();

        World(const World&) = delete;
        World(const World&&) = delete;
        World& operator=(const World&) = delete;
        World& operator=(const World&&) = delete;

        /* The World takes the system over and returns it where it is kept, until the World is destroyed. It runs
         * once per tick, with the deltaTime of the tick. Throws if the name is taken. A system registered while
         * others are running joins them. The code of a system must stay loaded as long as the World. */
        template<typename TSystem>
            requires System<std::remove_cvref_t<TSystem>>
        std::remove_cvref_t<TSystem>& registerSystem(const std::string& name, TSystem&& system) {
            return emplaceSystem(name, std::nullopt, std::forward<TSystem>(system));
        }

        /* As above, but it runs at this frequency, with its period as deltaTime. */
        template<typename TSystem>
            requires System<std::remove_cvref_t<TSystem>>
        std::remove_cvref_t<TSystem>& registerSystem(const std::string& name, SysFreq frequency, TSystem&& system) {
            return emplaceSystem(name, frequency, std::forward<TSystem>(system));
        }

        /* Advances the World by this much time, see above. Time short of a whole step is kept for the next call.
         * UpdateMessage gets deltaTime as given, even if it is over MaxCatchUpSeconds. Throws if deltaTime is
         * negative or not finite, or if called from a system or a message handler. */
        void tick(double deltaTime);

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

        /*
         * As query, but a range over the objects themselves, without making refs: for using right away. Once any
         * of them has been despawned, the range must not be used any more. Those spawned later are not in it.
         */
        template<typename TEntity, typename... TPredicates>
            requires (not std::same_as<std::remove_cvref_t<TPredicates>, WithinRadius> && ...)
        [[nodiscard]] SpanList<TEntity> queryView(TPredicates&&... predicates) {
            int32_t entTypeId = detail::GetEntityTypeId<TEntity>();
            SpanList<TEntity> result;
            auto addRun = [&](std::byte* first, size_t count, size_t stride) {
                if constexpr(sizeof...(predicates) == 0) {
                    result.append(reinterpret_cast<TEntity*>(first), count, stride);
                } else {
                    for (size_t i = 0; i < count; ++i) {
                        auto* entity = reinterpret_cast<TEntity*>(first + i * stride);
                        if ((predicates(*entity) && ...)) {
                            result.append(entity, 1, stride);
                        }
                    }
                }
            };
            forEachRunImpl(entTypeId, &addRun, [](void* userdata, std::byte* first, size_t count, size_t stride) {
                (*static_cast<decltype(addRun)*>(userdata))(first, count, stride);
            });
            return result;
        }

        /* As above, limited to an area like query. */
        template<typename TEntity>
        [[nodiscard]] SpanList<TEntity> queryView(const WithinRadius& area, auto&&... predicates) {
            static_assert(detail::Positioned<TEntity>, "Queries by radius need a member `lpg::Position position`");
            int32_t entTypeId = detail::GetEntityTypeId<TEntity>();
            SpanList<TEntity> result;
            auto add = [&](void* object, size_t stride) {
                auto* entity = static_cast<TEntity*>(object);
                if ((predicates(*entity) && ...)) {
                    result.append(entity, 1, stride);
                }
            };
            forEachStridedWithinImpl(entTypeId, area, &add, [](void* userdata, void* entity, size_t stride) {
                (*static_cast<decltype(add)*>(userdata))(entity, stride);
            });
            return result;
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

        template<typename TSystem>
        auto& emplaceSystem(const std::string& name, std::optional<SysFreq> frequency, TSystem&& system) {
            using Stored = std::remove_cvref_t<TSystem>;
            auto owned = std::make_unique<Stored>(std::forward<TSystem>(system));
            Stored& result = *owned;
            addSystem(name, frequency, [owned = std::move(owned)](World& world, double deltaTime) {
                if constexpr(requires{owned->exec(world, deltaTime);}) {
                    owned->exec(world, deltaTime);
                } else {
                    owned->exec(deltaTime);
                }
            });
            return result;
        }

        void addSystem(const std::string& name, std::optional<SysFreq> frequency,
            std::move_only_function<void(World&, double)> exec);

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

        /* Each run of live objects of this type, within one page. */
        void forEachRunImpl(int entityTypeId, void* userdata,
            void (*onRun)(void* userdata, std::byte* first, size_t count, size_t stride)) const;
        /* As forEachEntityWithinImpl, also telling how far apart the objects of the entity's page are. */
        void forEachStridedWithinImpl(int entityTypeId, const WithinRadius& area, void* userdata,
            void (*onEntity)(void* userdata, void* entity, size_t stride));

        [[nodiscard]] alia::transform transformOfImpl(int entityTypeId, const void* entity) const;
        [[nodiscard]] std::optional<alia::quatf> lookRotationImpl(int entityTypeId, const void* entity, alia::vec3f target) const;

        /* Connect and disconnect the Observables of one object. Those of embedded components are done along with
         * what contains them. Detaching also removes the object from the grids. */
        void attachObject(const detail::OwningEntityPage& group, int index, int offset);
        void detachObject(detail::OwningEntityPage& group, int index, int offset);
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

        /* These move an entity together with all its components. */
        void relocateEntity(EntityDescriptor targetDescriptor, EntityDescriptor sourceDescriptor);
        void swapEntities(EntityDescriptor targetDescriptor, EntityDescriptor sourceDescriptor);
        /* Including those of the components. */
        int32_t createNewPage(int entityTypeId);
        /* For the Observables of a new page of the group. */
        void addSites(detail::OwningEntityPage& group, const detail::ObjectArray& objects);
        /* Of components, or of a whole group. Their objects must have been destroyed. */
        void freePages(size_t beginPageId, size_t endPageId);
        void freeGroup(detail::OwningEntityPage& group);
        int32_t getFreePageId(int entityTypeId);
        detail::ReserveEntityResult reserveEntity(int32_t entityTypeId);

        /* A page of entities and those of their components, by index in the group. Not valid after another page is
         * created. */
        [[nodiscard]] std::span<detail::EntityPage> pagesOf(const detail::OwningEntityPage& group) const;
        /* Throws if the page is that of a component. */
        [[nodiscard]] detail::OwningEntityPage& requireOwningPage(size_t pageId) const;
        /* The page of a live entity. Null if there is none at this descriptor, or if it is a component. */
        [[nodiscard]] detail::OwningEntityPage* findEntity(EntityDescriptor descriptor) const;
        /* The member which holds the component at this offset. */
        [[nodiscard]] detail::ManagedBase& memberOf(const detail::ManagedEntityPage& page, int offset) const;
        /* The type tells a component apart from whatever contains it at the same address. */
        [[nodiscard]] EntityDescriptor locate(int32_t entityTypeId, const void* address) const;

        void bindId(EntityID id, EntityDescriptor descriptor);
        std::optional<EntityID> unbindId(EntityDescriptor descriptor);
        /* The descriptor must be of a live object. Only those which a ref has been asked for have an ID. */
        AnyRef refOf(EntityDescriptor descriptor);
        [[nodiscard]] std::optional<EntityDescriptor> resolve(AnyRef ref) const;
        /* Invalidates the refs to this descriptor. */
        void retireId(EntityDescriptor descriptor);

        /* Creates the Managed components of an entity which has just been constructed, and theirs. */
        void constructComponents(detail::OwningEntityPage& group, int offset);
        /* Destroys the objects at this offset in the pages from beginIndex up to endIndex, which must include all
         * components of each. Neither this nor the ones below send messages. */
        void destroyObjects(detail::OwningEntityPage& group, int offset, int beginIndex, int endIndex);
        void destroyEntity(detail::OwningEntityPage& group, int offset);
        void destroyEntities(detail::OwningEntityPage& group);
        /* Destroys the components and their own ones, and empties the members which held them. */
        void purgeManagedPage(size_t pageId);

        /* Of the entity or component which has this one as a member, embedded or Managed. */
        [[nodiscard]] std::optional<EntityDescriptor> containerOf(EntityDescriptor descriptor) const;
        [[nodiscard]] alia::vec3f worldPositionOf(EntityDescriptor descriptor) const;
        /* Identity for nothing. */
        [[nodiscard]] alia::transform worldTransformOf(std::optional<EntityDescriptor> descriptor) const;

        void markMoved(detail::OwningEntityPage& page, int offset);
        /* Updates the grids for an entity and all its components. */
        void reindex(const detail::OwningEntityPage& group, int offset);

        std::unique_ptr<detail::WorldData> worldData_;
    };

} // lpg

#endif //LPG_ENGINE_WORLD_HPP
