//
// Created by volt on 12/21/2024.
//

#include "World.hpp"
#include "SysCounter.hpp"
#include "entity.hpp"
#include <lpg/core/message.gen.hpp>
#include "../util/ArrayMap.hpp"

#include <array>
#include <bit>
#include <deque>
#include <format>
#include <map>
#include <new>
#include <optional>
#include <set>
#include <stdexcept>
#include <unordered_set>
#include <vector>


// TODO better separation of concerns and general cleanup across this entire file

namespace lpg {
    namespace detail {
        static constexpr inline unsigned EntityPageSize = 256;
        static constexpr inline unsigned LogEntityPageSize = 8;
        static_assert(EntityPageSize == (1 << LogEntityPageSize));

        struct AlignedDeleter {
            std::align_val_t align {};
            void operator()(std::byte* ptr) const {
                ::operator delete(ptr, align);
            }
        };

        /* The storage is allocated up front, so entities never move while they live. */
        struct EntityPage {
            int32_t entityTypeId;
            int32_t pageId;
            int32_t parentPage;

            std::vector<int32_t> managedComponentPageOffsets;
            int32_t entityStride;

            int32_t numActiveEntities = 0;

            std::array<uint64_t, (EntityPageSize + 63) / 64> occupancy;

            std::unique_ptr<std::byte, AlignedDeleter> storage;

            [[nodiscard]] static uint64_t bitOf(int offset) {
                return uint64_t{1} << (offset % 64);
            }

            [[nodiscard]] std::optional<int> findFreeOffset() const {
                for (int i = 0; i < occupancy.size(); i++) {
                    if (int bits = std::countr_one(occupancy[i]); bits < 64) {
                        int result = bits + i * 64;
                        if (result >= EntityPageSize) {
                            return std::nullopt;
                        }
                        return result;
                    }
                }
                return std::nullopt;
            }

            struct PageReserveEntityResult {
                void* entity;
                int32_t offset;
            };

            /*
             * Reserves the leftmost free spot, if one exists, for storing an entity.
             * It is the caller's responsibility to construct the entity object at the returned address.
             */
            [[nodiscard]] std::optional<PageReserveEntityResult> reserveEntity() {
                auto offOpt = findFreeOffset();
                if (not offOpt) {
                    return std::nullopt;
                }

                int off = *offOpt;
                occupancy[off / 64] |= bitOf(off);
                ++numActiveEntities; //the check at the beginning guarantees that we have an empty slot here

                return PageReserveEntityResult{
                    .entity = entityPtr(off),
                    .offset = off
                };
            }

            /*
             * Marks the storage at the specified offset as ready to be reused for another entity.
             * It is the caller's responsibility to destroy the entity object before calling this function.
             */
            void releaseEntity(int offset) {
                if (occupancy[offset / 64] & bitOf(offset)) {
                    occupancy[offset / 64] &= ~bitOf(offset);
                    --numActiveEntities;
                }
            }

            [[nodiscard]] bool isEmpty() const {
                return numActiveEntities == 0;
            }

            [[nodiscard]] bool isFull() const {
                return numActiveEntities == EntityPageSize;
            }

            [[nodiscard]] bool isEntityPresent(int offset) const {
                if (offset < 0 || offset >= EntityPageSize) {
                    return false;
                }
                return occupancy[offset / 64] & bitOf(offset);
            }

            void* entityPtr(int offset) {
                return storage.get() + static_cast<size_t>(offset) * entityStride;
            }
            void* componentPtr(int offset, int componentOffset) {
                return static_cast<std::byte*>(entityPtr(offset)) + componentOffset;
            }

            //TODO [optimization] return a custom-made range instead of std::vector
            [[nodiscard]] std::vector<std::pair<int, int>> getActiveRanges() const {
                std::vector<std::pair<int, int>> result;
                result.reserve(8);
                for (int i = 0; i < EntityPageSize; i++) {
                    if (not isEntityPresent(i)) {
                        continue;
                    }
                    if (not result.empty() && result.back().second == i) {
                        ++result.back().second;
                    } else {
                        result.emplace_back(i, i + 1);
                    }
                }
                return result;
            }
        };

        struct ComponentLocation {
            int pageId;
            int componentOffset;
            int componentSize;
        };

        struct TypeStorage {
            std::vector<int> pages;
            std::set<int> freePages;
            /* where entities of this type are embedded inside other entities */
            std::vector<ComponentLocation> components;
        };

        struct WorldData {
            std::vector<std::unique_ptr<EntityPage>> entityPages_; // indexed by page ID, null if unused
            std::map<int32_t, TypeStorage> types_;

            ArrayMap<int64_t, EntityDescriptor> idToDescriptor_;
            ArrayMap<int64_t, EntityID> descriptorToId_;
            ArrayMap<int64_t, EntityVersionNumber> idToVersion_;

            int dispatchDepth = 0;
            std::deque<EntityDescriptor> despawnQueue;
            std::unordered_set<EntityDescriptor> pendingDespawns;
            std::optional<int32_t> purgingType;

            /* Null if there is no live entity at this descriptor. */
            EntityPage* findPage(EntityDescriptor descriptor) {
                size_t pageId = descriptor / EntityPageSize;
                if (pageId >= entityPages_.size() || not entityPages_[pageId]) {
                    return nullptr;
                }
                if (not entityPages_[pageId]->isEntityPresent(descriptor % EntityPageSize)) {
                    return nullptr;
                }
                return entityPages_[pageId].get();
            }
        };

        struct DispatchScope {
            explicit DispatchScope(WorldData& data): data(data) {
                ++data.dispatchDepth;
            }
            ~DispatchScope() {
                --data.dispatchDepth;
            }
            WorldData& data;
        };
    } // namespace detail

    inline auto DecomposeEntityDescriptor(EntityDescriptor ed) {
        struct Result {
            uint32_t page;
            uint32_t offset;
        };
        return Result {
            .page = ed / detail::EntityPageSize,
            .offset = ed % detail::EntityPageSize,
        };
    }

    static const EntityInterface& requireInterface(int32_t entityTypeId) {
        const auto* interface = EntityRegistry::instance().findInterface(entityTypeId);
        if (not interface) {
            throw std::runtime_error(std::format("No entity type with ID {} is registered", entityTypeId));
        }
        return *interface;
    }

    World::World(): worldData_(std::make_unique<detail::WorldData>()) {
        EntityRegistry::instance().attachWorld(*this);
    }

    World::~World() {
        EntityRegistry::instance().detachWorld(*this);

        for (auto& page: worldData_->entityPages_) {
            if (not page) {
                continue;
            }
            const auto& interface = requireInterface(page->entityTypeId);
            for (auto [beg, end]: page->getActiveRanges()) {
                for (int i = beg; i < end; i++) {
                    interface.destroy(page->entityPtr(i));
                }
            }
        }
    }



    static void assertPagesCompatible(const detail::EntityPage& page1, const detail::EntityPage& page2) {
        if (page1.entityTypeId != page2.entityTypeId) {
            throw std::runtime_error("Pages are not compatible");
        }
    }

    void World::relocateEntity(EntityDescriptor targetDescriptor, EntityDescriptor sourceDescriptor) {
        auto& data = *worldData_;

        auto [dstPageId, dstOff] = DecomposeEntityDescriptor(targetDescriptor);
        auto [srcPageId, srcOff] = DecomposeEntityDescriptor(sourceDescriptor);

        auto& dstPage = *data.entityPages_.at(dstPageId);
        auto& srcPage = *data.entityPages_.at(srcPageId);

        assertPagesCompatible(srcPage, dstPage);

        if (dstPage.isEntityPresent(dstOff) || not srcPage.isEntityPresent(srcOff)) {
            throw std::runtime_error("invalid relocation");
        }

        const auto& interface = requireInterface(srcPage.entityTypeId);

        void* dst = dstPage.entityPtr(dstOff);
        void* src = srcPage.entityPtr(srcOff);

        interface.move(dst, src);
        interface.destroy(src);

        dstPage.occupancy[dstOff / 64] |= detail::EntityPage::bitOf(dstOff);
        ++dstPage.numActiveEntities;
        if (dstPage.isFull()) {
            data.types_[dstPage.entityTypeId].freePages.erase(dstPage.pageId);
        }
        releaseEntity(sourceDescriptor);
    }

    void World::swapEntities(EntityDescriptor targetDescriptor, EntityDescriptor sourceDescriptor) {
        auto& data = *worldData_;

        auto [dstPageId, dstOff] = DecomposeEntityDescriptor(targetDescriptor);
        auto [srcPageId, srcOff] = DecomposeEntityDescriptor(sourceDescriptor);

        auto& dstPage = *data.entityPages_.at(dstPageId);
        auto& srcPage = *data.entityPages_.at(srcPageId);

        assertPagesCompatible(srcPage, dstPage);

        if (not srcPage.isEntityPresent(srcOff) || not dstPage.isEntityPresent(dstOff)) {
            throw std::runtime_error("cannot swap with empty");
        }

        const auto& interface = requireInterface(srcPage.entityTypeId);
        if (not interface.swap) {
            throw std::runtime_error("entity type '" + interface.name + "' is not swappable");
        }

        void* dst = dstPage.entityPtr(dstOff);
        void* src = srcPage.entityPtr(srcOff);

        interface.swap(dst, src);
    }

    int32_t World::createNewPage(int entityTypeId) {
        auto& data = *worldData_;

        const auto& interface = requireInterface(entityTypeId);

        int32_t newPageId = 0;
        while (newPageId < data.entityPages_.size() && data.entityPages_[newPageId]) {
            ++newPageId;
        }
        if (newPageId == data.entityPages_.size()) {
            data.entityPages_.emplace_back();
        }

        auto align = std::align_val_t(interface.entityAlign);
        auto* storage = static_cast<std::byte*>(
            ::operator new(static_cast<size_t>(interface.entitySize) * detail::EntityPageSize, align));

        data.entityPages_[newPageId] = std::make_unique<detail::EntityPage>(detail::EntityPage {
            .entityTypeId = entityTypeId,
            .pageId = newPageId,
            .parentPage = -1,
            .managedComponentPageOffsets = {},
            .entityStride = interface.entitySize,
            .numActiveEntities = 0,
            .occupancy = {},
            .storage = {storage, detail::AlignedDeleter{align}},
        });

        auto& typeStorage = data.types_[entityTypeId];
        typeStorage.pages.push_back(newPageId);
        typeStorage.freePages.insert(newPageId);
        for (const auto& compInfo: interface.embeddedComponents) {
            data.types_[compInfo.entityTypeId].components.push_back({
                .pageId = newPageId,
                .componentOffset = compInfo.offset,
                .componentSize = compInfo.size
            });
        }
        // TODO register managed components
        // TODO create pages for managed components

        return newPageId;
    }

    int32_t World::getFreePageId(int entityTypeId) {
        auto& pageSet = worldData_->types_[entityTypeId].freePages;
        if (not pageSet.empty()) {
            return *pageSet.begin();
        } else {
            return createNewPage(entityTypeId);
        }
    }

    detail::ReserveEntityResult World::reserveEntity(int entityTypeId) {
        requireInterface(entityTypeId);

        auto pageId = getFreePageId(entityTypeId);
        auto& page = *worldData_->entityPages_.at(pageId);
        auto reserveResult = page.reserveEntity();
        if (not reserveResult) {
            throw std::runtime_error("getFreePage() returned non-free page (this should never happen)");
        }
        if (page.isFull()) {
            worldData_->types_[entityTypeId].freePages.erase(pageId);
        }
        return detail::ReserveEntityResult{
            .entity = reserveResult->entity,
            .descriptor = static_cast<EntityDescriptor>(page.pageId * detail::EntityPageSize + reserveResult->offset)
        };
    }

    void World::releaseEntity(EntityDescriptor descriptor) {
        auto [pageId, offset] = DecomposeEntityDescriptor(descriptor);
        auto& page = *worldData_->entityPages_.at(pageId);
        page.releaseEntity(offset);
        worldData_->types_[page.entityTypeId].freePages.insert(page.pageId);
    }

    bool World::despawnEntity(EntityDescriptor entityDescriptor) {
        auto& data = *worldData_;

        if (not data.findPage(entityDescriptor) || not data.pendingDespawns.insert(entityDescriptor).second) {
            return false;
        }
        data.despawnQueue.push_back(entityDescriptor);
        flushDespawns();
        return true;
    }

    void World::flushDespawns() {
        auto& data = *worldData_;
        if (data.dispatchDepth > 0) {
            return;
        }

        // PreKill handlers may queue further despawns; this loop picks them up
        detail::DispatchScope scope(data);
        while (not data.despawnQueue.empty()) {
            const EntityDescriptor descriptor = data.despawnQueue.front();
            data.despawnQueue.pop_front();

            auto* page = data.findPage(descriptor);
            // entities of a type being purged have already been sent PreKill
            if (not page || page->entityTypeId == data.purgingType) {
                data.pendingDespawns.erase(descriptor);
                continue;
            }

            void* entity = page->entityPtr(descriptor % detail::EntityPageSize);
            try {
                PreKillMessage preKillMessage {.descriptor = descriptor};
                sendMessageImpl(page->entityTypeId, entity, detail::GetMessageTypeId<PreKillMessage>(), &preKillMessage);
            } catch (...) {
                data.pendingDespawns.erase(descriptor);
                throw;
            }

            requireInterface(page->entityTypeId).destroy(entity);
            releaseEntity(descriptor);
            data.pendingDespawns.erase(descriptor);
        }
    }

    void World::purgeEntityType(int32_t entityTypeId) {
        auto& data = *worldData_;

        auto typeIt = data.types_.find(entityTypeId);
        if (typeIt == data.types_.end() || typeIt->second.pages.empty()) {
            return;
        }
        // std::map nodes are stable, so this survives handlers spawning other types
        auto& typeStorage = typeIt->second;
        const auto& interface = requireInterface(entityTypeId);
        const int preKillId = detail::GetMessageTypeId<PreKillMessage>();

        data.purgingType = entityTypeId;
        try {
            {
                detail::DispatchScope scope(data);
                const auto pages = typeStorage.pages;
                for (int pageId: pages) {
                    auto& page = *data.entityPages_.at(pageId);
                    for (auto [beg, end]: page.getActiveRanges()) {
                        for (int i = beg; i < end; i++) {
                            PreKillMessage preKillMessage {
                                .descriptor = static_cast<EntityDescriptor>(pageId * detail::EntityPageSize + i)
                            };
                            sendMessageImpl(entityTypeId, page.entityPtr(i), preKillId, &preKillMessage);
                        }
                    }
                }
            }
            flushDespawns();
        } catch (...) {
            data.purgingType.reset();
            throw;
        }
        data.purgingType.reset();

        for (int pageId: typeStorage.pages) {
            auto& page = *data.entityPages_.at(pageId);
            for (auto [beg, end]: page.getActiveRanges()) {
                for (int i = beg; i < end; i++) {
                    interface.destroy(page.entityPtr(i));
                }
            }
            for (auto& [_, other]: data.types_) {
                std::erase_if(other.components, [&](const auto& c) { return c.pageId == pageId; });
            }
            data.entityPages_[pageId].reset();
        }
        typeStorage.pages.clear();
        typeStorage.freePages.clear();
    }

    bool World::isDispatching() const {
        return worldData_->dispatchDepth > 0;
    }

    void World::forEachEntityImpl(int entityTypeId, void* userdata, void (*onEntity)(void* userdata, void* entBegin, void* entEnd)) {
        auto& data = *worldData_;

        auto typeIt = data.types_.find(entityTypeId);
        if (typeIt == data.types_.end()) {
            return;
        }

        for (auto pageId: typeIt->second.pages) {
            auto& page = *data.entityPages_.at(pageId);
            for (auto [beg, end]: page.getActiveRanges()) {
                onEntity(userdata, page.entityPtr(beg), page.entityPtr(end));
            }
        }

        for (const auto& cInfo: typeIt->second.components) {
            auto& page = *data.entityPages_.at(cInfo.pageId);
            for (auto [beg, end]: page.getActiveRanges()) {
                //TODO optimize this (use strided spans)
                for (int i = beg; i != end; ++i) {
                    void* pBeg = page.componentPtr(i, cInfo.componentOffset);
                    void* pEnd = static_cast<std::byte*>(pBeg) + cInfo.componentSize;
                    onEntity(userdata, pBeg, pEnd);
                }
            }
        }

    }

    bool World::sendMessageImpl(int entTypeId, void* entity, int msgTypeId, const void* msg) {
        const auto& interface = requireInterface(entTypeId);
        if (not interface.sendMessage.contains(msgTypeId)) {
            return false;
        }
        auto sendMsgFn = interface.sendMessage.at(msgTypeId);

        {
            detail::DispatchScope scope(*worldData_);
            sendMsgFn(*this, msg, entity);
        }
        flushDespawns();

        return true;
    }

    bool World::broadcastMessageImpl(int entTypeId, int msgTypeId, const void* msg) {
        auto& data = *worldData_;

        struct Batch {
            void (*sendMsgFn)(World&, const void*, void*, size_t);
            void* begin;
            size_t count;
        };

        //TODO optimization - avoid allocation here
        // Collected before any handler runs, so entities spawned by handlers are left out
        std::vector<Batch> batches;

        auto collect = [&](int32_t typeId) {
            const auto* interface = EntityRegistry::instance().findInterface(typeId);
            if (not interface || not interface->sendMessageToManyContiguous.contains(msgTypeId)) {
                return;
            }

            struct Env {
                std::vector<Batch>& batches;
                void (*sendMsgFn)(World&, const void*, void*, size_t);
                int entSize;
            } env = {
                .batches = batches,
                .sendMsgFn = interface->sendMessageToManyContiguous.at(msgTypeId),
                .entSize = interface->entitySize
            };

            forEachEntityImpl(typeId, &env, [](void* userdata, void* entityBegin, void* entityEnd) {
                Env& env = *static_cast<Env*>(userdata);
                ptrdiff_t numEntities = (intptr_t(entityEnd) - intptr_t(entityBegin)) / env.entSize;

                env.batches.push_back({env.sendMsgFn, entityBegin, static_cast<size_t>(numEntities)});
            });
        };

        if (entTypeId == -1) {
            for (const auto& [typeId, _]: data.types_) {
                collect(typeId);
            }
        } else {
            collect(entTypeId);
        }

        {
            detail::DispatchScope scope(data);
            for (const auto& batch: batches) {
                batch.sendMsgFn(*this, msg, batch.begin, batch.count);
            }
        }
        flushDespawns();

        return not batches.empty();
    }

    void World::postSpawnImpl(void* entity, int32_t entityTypeId, EntityDescriptor descriptor) {
        PostSpawnMessage msg {.descriptor = descriptor};
        sendMessageImpl(entityTypeId, entity, detail::GetMessageTypeId<PostSpawnMessage>(), &msg);
    }

    EntityVersionNumber World::getCurVersionNumOf(EntityID entId) {
        return worldData_->idToVersion_.at(entId);
    }

} // lpg
