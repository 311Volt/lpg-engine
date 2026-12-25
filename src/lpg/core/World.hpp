//
// Created by volt on 12/21/2024.
//

#ifndef LPG_ENGINE_WORLD_HPP
#define LPG_ENGINE_WORLD_HPP

#include <stdint.h>
#include <memory>
#include <string>
#include <string_view>
#include <reflect>
#include <vector>
#include "api.hpp"
#include "SysCounter.hpp"
#include "entity.hpp"
#include "message.hpp"

namespace lpg {

    namespace detail {
        struct ReserveEntityResult {
            void* entity;
            EntityDescriptor descriptor;
        };

        struct WorldData;
    }


    /*
     * Entity and message types are registered process-wide (see Plugin.hpp); a World only holds instances.
     * Despawning while messages are being dispatched takes effect once the outermost dispatch returns.
     * Entities spawned during a broadcast do not receive it.
     */
    class LPG_API World {
    public:

        World();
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
        EntityDescriptor spawnEntity(auto&&... args) {
            int32_t entTypeId = detail::GetEntityTypeId<TEntity>();
            auto result = reserveEntity(entTypeId);
            TEntity* ent = static_cast<TEntity*>(result.entity);
            try {
                std::construct_at(ent, std::forward<decltype(args)>(args)...);
            } catch (...) {
                releaseEntity(result.descriptor);
                throw;
            }


            //TODO create pages for managed components
            //TODO recursively spawn managed components
            //(later)

            postSpawnImpl(ent, entTypeId, result.descriptor);

            return result.descriptor;
        }

        bool despawnEntity(EntityDescriptor entityDescriptor);

        /* TODO [optimization]:
         * replace result type with EntityQueryResult */
        template<typename TEntity>
        std::vector<TEntity*> query(auto&&... predicates) {
            int32_t entTypeId = detail::GetEntityTypeId<TEntity>();
            std::vector<TEntity*> result;
            forEachEntityImpl(entTypeId, &result, [](void* userdata, void* vpEntBeg, void* vpEntEnd) {
                auto* vResult = static_cast<std::vector<TEntity*>*>(userdata);
                auto* entBeg = static_cast<TEntity*>(vpEntBeg);
                auto* entEnd = static_cast<TEntity*>(vpEntEnd);
                for (TEntity* ent = entBeg; ent != entEnd; ++ent) {
                    vResult->push_back(ent);
                }
            });
            if constexpr(sizeof...(predicates) > 0) {
                std::erase_if(result, [&](TEntity* ent) { return not (predicates(*ent) && ...); });
            }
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

        template<typename TEntity>
        auto&& at(this auto&& self, Ref<TEntity> entity) {

        }


    private:
        friend class EntityRegistry;

        void forEachEntityImpl(int entityTypeId, void* userdata, void (*onEntity)(void* userdata, void* entBegin, void* entEnd));

        bool sendMessageImpl(int entTypeId, void* entity, int msgTypeId, const void* msg);
        bool broadcastMessageImpl(int entTypeId, int msgTypeId, const void* msg);
        void postSpawnImpl(void* entity, int32_t entityTypeId, EntityDescriptor descriptor);

        [[nodiscard]] bool isDispatching() const;
        void flushDespawns();
        void purgeEntityType(int32_t entityTypeId);
        void releaseEntity(EntityDescriptor descriptor);

        EntityVersionNumber getCurVersionNumOf(EntityID entId);
        void relocateEntity(EntityDescriptor targetDescriptor, EntityDescriptor sourceDescriptor);
        void swapEntities(EntityDescriptor targetDescriptor, EntityDescriptor sourceDescriptor);
        int32_t createNewPage(int entityTypeId);
        int32_t getFreePageId(int entityTypeId);
        detail::ReserveEntityResult reserveEntity(int32_t entityTypeId);


        std::unique_ptr<detail::WorldData> worldData_;
    };

} // lpg

#endif //LPG_ENGINE_WORLD_HPP
