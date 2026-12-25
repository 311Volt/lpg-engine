//
// Created by volt on 12/22/2024.
//

#include "entity.hpp"
#include "World.hpp"

#include <algorithm>
#include <stdexcept>

namespace lpg {

    EntityRegistry& EntityRegistry::instance() {
        static EntityRegistry registry;
        return registry;
    }

    int32_t EntityRegistry::registerEntityType(
        std::string_view name, std::string_view typeKey, EntityInterface entityInterface)
    {
        std::unique_lock lock(mutex_);
        int32_t id = names_.claim(name, typeKey);
        interfaces_[id] = std::make_unique<EntityInterface>(std::move(entityInterface));
        return id;
    }

    bool EntityRegistry::unregisterEntityType(std::string_view name) {
        std::optional<int32_t> id;
        std::vector<World*> worlds;
        {
            std::shared_lock lock(mutex_);
            id = names_.find(name);
            worlds = worlds_;
        }
        if (not id) {
            return false;
        }
        for (World* world: worlds) {
            if (world->isDispatching()) {
                throw std::runtime_error("Entity types cannot be unregistered during message dispatch");
            }
        }
        // not locked: PreKill handlers may use the registry
        for (World* world: worlds) {
            world->purgeEntityType(*id);
        }

        std::unique_lock lock(mutex_);
        interfaces_.erase(*id);
        names_.release(name);
        return true;
    }

    int32_t EntityRegistry::getEntityTypeId(std::string_view name, std::string_view typeKey) const {
        std::shared_lock lock(mutex_);
        return names_.idOf(name, typeKey);
    }

    std::optional<int32_t> EntityRegistry::findEntityTypeId(std::string_view name) const {
        std::shared_lock lock(mutex_);
        return names_.find(name);
    }

    const EntityInterface* EntityRegistry::findInterface(int32_t entityTypeId) const {
        std::shared_lock lock(mutex_);
        auto it = interfaces_.find(entityTypeId);
        return it == interfaces_.end() ? nullptr : it->second.get();
    }

    void EntityRegistry::attachWorld(World& world) {
        std::unique_lock lock(mutex_);
        worlds_.push_back(&world);
    }

    void EntityRegistry::detachWorld(World& world) {
        std::unique_lock lock(mutex_);
        std::erase(worlds_, &world);
    }

}
