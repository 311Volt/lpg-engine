//
// Created by volt on 12/21/2024.
//

#include "World.hpp"
#include "SysCounter.hpp"
#include "entity.hpp"
#include <lpg/core/message.gen.hpp>
#include "../util/ArrayMap.hpp"
#include "../util/SpatialGrid.hpp"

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
#include <variant>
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

        struct EntityPage;

        struct PageSite: ObservationSite {
            World* world;
            EntityPage* page;
            int32_t ownerTypeId;
            int32_t ownerOffset; // from the start of the entity
            bool isTransformPart;
            bool handlesChange;
        };

        /* The objects of one type at a fixed stride. */
        struct Page {
            int32_t entityTypeId;
            std::byte* objects; // the one at offset 0
            int32_t stride;

            void* entityPtr(int offset) const {
                return objects + static_cast<size_t>(offset) * stride;
            }
        };

        /*
         * The page of entities which are not embedded in others. The storage is allocated up front, so entities
         * never move while they live.
         *
         * It is followed by a PseudoPage for each component embedded in its entity type, at any depth: the
         * component at index i of EntityInterface::embeddedComponents has page ID pageId + 1 + i.
         */
        struct EntityPage: Page {
            int32_t pageId;
            int32_t numPseudoPages;
            std::unique_ptr<std::byte, AlignedDeleter> storage;

            std::vector<int32_t> managedComponentPageOffsets {};

            int32_t numActiveEntities = 0;

            std::array<uint64_t, (EntityPageSize + 63) / 64> occupancy {};

            std::vector<PageSite> sites {}; // parallel to the observables of the entity type

            /* entities with a transform which changed since the grids were last brought up to date */
            std::array<uint64_t, (EntityPageSize + 63) / 64> moved {};
            bool queuedForReindex = false;

            EntityPage(int32_t entityTypeId, int32_t pageId, int32_t numPseudoPages,
                    std::unique_ptr<std::byte, AlignedDeleter> memory, int32_t stride):
                Page{entityTypeId, memory.get(), stride}, pageId(pageId), numPseudoPages(numPseudoPages),
                storage(std::move(memory)) {}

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

        /* The page of one embedded component of the entities of an EntityPage, so that the components have
         * descriptors of their own. Offset N is the component of the entity at offset N. */
        struct PseudoPage: Page {
            EntityPage* parent; // of the outermost entity, however deeply the component is nested
            int32_t componentIndex; // counted from 1, so that the page ID is that of the parent plus this
            int32_t objectSize;
        };

        /* An EntityPage is allocated separately, since it is pointed to and must not move when the slots do. */
        using PageSlot = std::variant<std::monostate, std::unique_ptr<EntityPage>, PseudoPage>;

        struct TypeStorage {
            std::vector<int> pages; // including pseudo-pages
            std::set<int> freePages;
        };

        struct WorldData {
            std::vector<PageSlot> entityPages_; // indexed by page ID
            std::map<int32_t, TypeStorage> types_;
            /* by the type which has the position, whether standalone or a component; only types which have
             * been queried by radius */
            std::map<int32_t, SpatialGrid<void*>> grids_;
            std::vector<EntityPage*> movedPages;
            std::map<const std::byte*, EntityPage*> pagesByAddress_;
            float spatialCellSize;

            void markMoved(EntityPage& page, int offset) {
                page.moved[offset / 64] |= EntityPage::bitOf(offset);
                if (not page.queuedForReindex) {
                    movedPages.push_back(&page);
                    page.queuedForReindex = true;
                }
            }

            /* Only descriptors which a ref has been asked for have an ID. */
            ArrayMap<int64_t, EntityDescriptor> idToDescriptor_;
            ArrayMap<int64_t, EntityID> descriptorToId_;
            ArrayMap<int64_t, EntityVersionNumber> idToVersion_; // of every ID ever used
            std::vector<EntityID> freeIds;
            EntityID nextId = 1; // 0 is for refs to nothing

            void bindId(EntityID id, EntityDescriptor descriptor) {
                idToDescriptor_[id] = descriptor;
                descriptorToId_[descriptor] = id;
            }

            std::optional<EntityID> unbindId(EntityDescriptor descriptor) {
                if (not descriptorToId_.contains(descriptor)) {
                    return std::nullopt;
                }
                const EntityID id = descriptorToId_.at(descriptor);
                descriptorToId_.erase(descriptor);
                idToDescriptor_.erase(id);
                return id;
            }

            /* The descriptor must be of a live object. */
            AnyRef refOf(EntityDescriptor descriptor) {
                if (not descriptorToId_.contains(descriptor)) {
                    EntityID id;
                    if (freeIds.empty()) {
                        id = nextId++;
                    } else {
                        id = freeIds.back();
                        freeIds.pop_back();
                    }
                    bindId(id, descriptor);
                }
                const EntityID id = descriptorToId_.at(descriptor);
                return {.id = id, .version = idToVersion_[id]};
            }

            [[nodiscard]] std::optional<EntityDescriptor> resolve(AnyRef ref) const {
                if (not idToDescriptor_.contains(ref.id) || idToVersion_.at(ref.id) != ref.version) {
                    return std::nullopt;
                }
                return idToDescriptor_.at(ref.id);
            }

            /* Invalidates the refs to this descriptor. */
            void retireId(EntityDescriptor descriptor) {
                if (auto id = unbindId(descriptor)) {
                    ++idToVersion_[*id];
                    freeIds.push_back(*id);
                }
            }

            int dispatchDepth = 0;
            std::deque<EntityDescriptor> despawnQueue;
            std::unordered_set<EntityDescriptor> pendingDespawns;
            std::optional<int32_t> purgingType;

            /* Throws if this is not the ID of an EntityPage. */
            EntityPage& entityPageAt(size_t pageId) {
                return *std::get<std::unique_ptr<EntityPage>>(entityPages_.at(pageId));
            }

            /* Null if this is not the ID of an EntityPage. */
            EntityPage* entityPageIf(size_t pageId) {
                auto* slot = std::get_if<std::unique_ptr<EntityPage>>(&entityPages_.at(pageId));
                return slot ? slot->get() : nullptr;
            }

            /* The EntityPage holding the objects of the page with this ID, which is in use. */
            EntityPage& entityPageOf(size_t pageId) {
                if (auto* pseudoPage = std::get_if<PseudoPage>(&entityPages_[pageId])) {
                    return *pseudoPage->parent;
                }
                return entityPageAt(pageId);
            }

            /* Null if there is no live entity or component at this descriptor. */
            Page* findPage(EntityDescriptor descriptor) {
                const size_t pageId = descriptor / EntityPageSize;
                if (pageId >= entityPages_.size()) {
                    return nullptr;
                }
                Page* page = entityPageIf(pageId);
                if (not page) {
                    page = std::get_if<PseudoPage>(&entityPages_[pageId]);
                }
                if (not page || not entityPageOf(pageId).isEntityPresent(descriptor % EntityPageSize)) {
                    return nullptr;
                }
                return page;
            }

            /* As above, but null for components as well. */
            EntityPage* findEntityPage(EntityDescriptor descriptor) {
                return findPage(descriptor) ? entityPageIf(descriptor / EntityPageSize) : nullptr;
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

    namespace {
        /* An entity and its components are numbered: -1 for the entity, else the index of the component. */
        constexpr int RootObject = -1;
        constexpr int NoObject = -2;

        /* The descriptor of an object of the entity at this offset of a page. */
        EntityDescriptor descriptorOf(const detail::EntityPage& page, int offset, int object) {
            const int pageId = page.pageId + 1 + object; // RootObject is -1
            return static_cast<EntityDescriptor>(pageId * detail::EntityPageSize + offset);
        }

        /* For the entity at this offset of a page and each of its components. */
        void forEachDescriptor(const detail::EntityPage& page, int offset, auto&& fn) {
            for (int object = RootObject; object < page.numPseudoPages; ++object) {
                fn(object, descriptorOf(page, offset, object));
            }
        }

        void retireIds(detail::WorldData& data, const detail::EntityPage& page, int offset) {
            forEachDescriptor(page, offset, [&](int, EntityDescriptor descriptor) {
                data.retireId(descriptor);
            });
        }

        int parentOf(const EntityInterface& interface, int object) {
            return object == RootObject ? NoObject : interface.embeddedComponents[object].parent;
        }

        int offsetOf(const EntityInterface& interface, int object) {
            return object == RootObject ? 0 : interface.embeddedComponents[object].offset;
        }

        const detail::TransformOffsets& transformOffsetsOf(const EntityInterface& interface, int object) {
            return object == RootObject ? interface.transform : interface.embeddedComponents[object].transform;
        }

        alia::vec3f worldPositionOf(const EntityInterface& interface, const std::byte* entity, int object) {
            alia::vec3f point {};
            for (; object != NoObject; object = parentOf(interface, object)) {
                point = transformOffsetsOf(interface, object).apply(entity + offsetOf(interface, object), point);
            }
            return point;
        }

        alia::transform worldTransformOf(const EntityInterface& interface, const std::byte* entity, int object) {
            alia::transform result = alia::transform::identity();
            for (; object != NoObject; object = parentOf(interface, object)) {
                result.then(transformOffsetsOf(interface, object).matrix(entity + offsetOf(interface, object)));
            }
            return result;
        }
    }

    static const EntityInterface& requireInterface(int32_t entityTypeId) {
        const auto* interface = EntityRegistry::instance().findInterface(entityTypeId);
        if (not interface) {
            throw std::runtime_error(std::format("No entity type with ID {} is registered", entityTypeId));
        }
        return *interface;
    }

    World::World(float spatialCellSize): worldData_(std::make_unique<detail::WorldData>()) {
        worldData_->spatialCellSize = spatialCellSize;
        SpatialGrid<void*>{spatialCellSize}; // throws if the size is unusable
        EntityRegistry::instance().attachWorld(*this);
    }

    World::~World() {
        EntityRegistry::instance().detachWorld(*this);

        for (auto& slot: worldData_->entityPages_) {
            auto* entityPage = std::get_if<std::unique_ptr<detail::EntityPage>>(&slot);
            if (not entityPage) {
                continue;
            }
            auto* page = entityPage->get();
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

        auto& dstPage = data.entityPageAt(dstPageId);
        auto& srcPage = data.entityPageAt(srcPageId);

        assertPagesCompatible(srcPage, dstPage);

        if (dstPage.isEntityPresent(dstOff) || not srcPage.isEntityPresent(srcOff)) {
            throw std::runtime_error("invalid relocation");
        }

        const auto& interface = requireInterface(srcPage.entityTypeId);

        void* dst = dstPage.entityPtr(dstOff);
        void* src = srcPage.entityPtr(srcOff);

        interface.move(dst, src);
        detachEntity(sourceDescriptor);
        interface.destroy(src);
        attachEntity(targetDescriptor);

        dstPage.occupancy[dstOff / 64] |= detail::EntityPage::bitOf(dstOff);
        ++dstPage.numActiveEntities;
        if (dstPage.isFull()) {
            data.types_[dstPage.entityTypeId].freePages.erase(dstPage.pageId);
        }
        forEachDescriptor(srcPage, srcOff, [&](int object, EntityDescriptor descriptor) {
            if (auto id = data.unbindId(descriptor)) {
                data.bindId(*id, descriptorOf(dstPage, dstOff, object));
            }
        });
        releaseEntity(sourceDescriptor);
    }

    void World::swapEntities(EntityDescriptor targetDescriptor, EntityDescriptor sourceDescriptor) {
        auto& data = *worldData_;

        auto [dstPageId, dstOff] = DecomposeEntityDescriptor(targetDescriptor);
        auto [srcPageId, srcOff] = DecomposeEntityDescriptor(sourceDescriptor);

        auto& dstPage = data.entityPageAt(dstPageId);
        auto& srcPage = data.entityPageAt(srcPageId);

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

        forEachDescriptor(srcPage, srcOff, [&](int object, EntityDescriptor srcObject) {
            const EntityDescriptor dstObject = descriptorOf(dstPage, dstOff, object);
            const auto srcId = data.unbindId(srcObject);
            const auto dstId = data.unbindId(dstObject);
            if (srcId) {
                data.bindId(*srcId, dstObject);
            }
            if (dstId) {
                data.bindId(*dstId, srcObject);
            }
        });
    }

    int32_t World::createNewPage(int entityTypeId) {
        auto& data = *worldData_;

        const auto& interface = requireInterface(entityTypeId);

        // the page and its pseudo-pages take the first run of unused IDs which is long enough
        const auto numPseudoPages = static_cast<int32_t>(interface.embeddedComponents.size());
        int32_t newPageId = 0;
        for (int32_t id = 0; id < std::ssize(data.entityPages_) && id - newPageId <= numPseudoPages; ++id) {
            if (not std::holds_alternative<std::monostate>(data.entityPages_[id])) {
                newPageId = id + 1;
            }
        }
        while (std::ssize(data.entityPages_) <= newPageId + numPseudoPages) {
            data.entityPages_.emplace_back();
        }

        auto align = std::align_val_t(interface.entityAlign);
        std::unique_ptr<std::byte, detail::AlignedDeleter> storage {
            static_cast<std::byte*>(
                ::operator new(static_cast<size_t>(interface.entitySize) * detail::EntityPageSize, align)),
            detail::AlignedDeleter{align}
        };

        auto& page = *data.entityPages_[newPageId].emplace<std::unique_ptr<detail::EntityPage>>(
            std::make_unique<detail::EntityPage>(
                entityTypeId, newPageId, numPseudoPages, std::move(storage), interface.entitySize));
        data.pagesByAddress_[page.objects] = &page;

        const int changeId = detail::GetMessageTypeId<ValueChangedMessage>();
        page.sites.reserve(interface.observables.size());
        for (const auto& info: interface.observables) {
            detail::PageSite site;
            site.changed = &World::onObservableChanged;
            site.world = this;
            site.page = &page;
            site.ownerTypeId = info.ownerTypeId == -1 ? entityTypeId : info.ownerTypeId;
            site.ownerOffset = info.ownerOffset;
            site.isTransformPart = info.isTransformPart;
            const auto* owner = EntityRegistry::instance().findInterface(site.ownerTypeId);
            site.handlesChange = owner && owner->sendMessage.contains(changeId);
            page.sites.push_back(site);
        }

        auto& typeStorage = data.types_[entityTypeId];
        typeStorage.pages.push_back(newPageId);
        typeStorage.freePages.insert(newPageId);
        for (int32_t index = 1; index <= numPseudoPages; ++index) {
            const auto& compInfo = interface.embeddedComponents[index - 1];
            data.entityPages_[newPageId + index].emplace<detail::PseudoPage>(detail::PseudoPage {
                {compInfo.entityTypeId, page.objects + compInfo.offset, page.stride},
                &page,
                index,
                compInfo.size
            });
            data.types_[compInfo.entityTypeId].pages.push_back(newPageId + index);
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
        auto& page = worldData_->entityPageAt(pageId);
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
        auto& page = worldData_->entityPageAt(pageId);
        retireIds(*worldData_, page, offset);
        page.releaseEntity(offset);
        worldData_->types_[page.entityTypeId].freePages.insert(page.pageId);
    }

    bool World::despawnEntity(AnyRef ref) {
        auto& data = *worldData_;

        const auto descriptor = data.resolve(ref);
        if (not descriptor) {
            return false;
        }
        if (not data.findEntityPage(*descriptor) || not data.pendingDespawns.insert(*descriptor).second) {
            return false;
        }
        data.despawnQueue.push_back(*descriptor);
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

            auto* page = data.findEntityPage(descriptor);
            // entities of a type being purged have already been sent PreKill
            if (not page || page->entityTypeId == data.purgingType) {
                data.pendingDespawns.erase(descriptor);
                continue;
            }

            void* entity = page->entityPtr(descriptor % detail::EntityPageSize);
            try {
                PreKillMessage preKillMessage {.ref = data.refOf(descriptor)};
                sendMessageImpl(page->entityTypeId, entity, detail::GetMessageTypeId<PreKillMessage>(), &preKillMessage);
            } catch (...) {
                data.pendingDespawns.erase(descriptor);
                throw;
            }

            detachEntity(descriptor);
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
                    auto* page = data.entityPageIf(pageId);
                    // components are not sent PreKill, their entities live on
                    if (not page) {
                        continue;
                    }
                    for (auto [beg, end]: page->getActiveRanges()) {
                        for (int i = beg; i < end; i++) {
                            PreKillMessage preKillMessage {
                                .ref = data.refOf(static_cast<EntityDescriptor>(pageId * detail::EntityPageSize + i))
                            };
                            sendMessageImpl(entityTypeId, page->entityPtr(i), preKillId, &preKillMessage);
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

        const auto pages = typeStorage.pages;
        for (int pageId: pages) {
            auto* entityPage = data.entityPageIf(pageId);
            if (not entityPage) {
                // the pseudo-page lasts as long as its parent
                for (auto [beg, end]: data.entityPageOf(pageId).getActiveRanges()) {
                    for (int i = beg; i < end; i++) {
                        data.retireId(static_cast<EntityDescriptor>(pageId * detail::EntityPageSize + i));
                    }
                }
                continue;
            }
            auto& page = *entityPage;
            for (auto [beg, end]: page.getActiveRanges()) {
                for (int i = beg; i < end; i++) {
                    retireIds(data, page, i);
                    detachEntity(static_cast<EntityDescriptor>(pageId * detail::EntityPageSize + i));
                    interface.destroy(page.entityPtr(i));
                }
            }
            std::erase(data.movedPages, &page);
            data.pagesByAddress_.erase(page.objects);
            for (int id = pageId + page.numPseudoPages; id > pageId; --id) {
                std::erase(data.types_[std::get<detail::PseudoPage>(data.entityPages_[id]).entityTypeId].pages, id);
                data.entityPages_[id].emplace<std::monostate>();
            }
            data.entityPages_[pageId].emplace<std::monostate>();
            std::erase(typeStorage.pages, pageId);
        }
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
            if (auto* page = data.entityPageIf(pageId)) {
                for (auto [beg, end]: page->getActiveRanges()) {
                    onEntity(userdata, page->entityPtr(beg), page->entityPtr(end));
                }
                continue;
            }
            const auto& pseudoPage = std::get<detail::PseudoPage>(data.entityPages_[pageId]);
            for (auto [beg, end]: pseudoPage.parent->getActiveRanges()) {
                //TODO optimize this (use strided spans)
                for (int i = beg; i != end; ++i) {
                    void* object = pseudoPage.entityPtr(i);
                    onEntity(userdata, object, static_cast<std::byte*>(object) + pseudoPage.objectSize);
                }
            }
        }
    }

    void World::forEachEntityWithinImpl(int entityTypeId, const WithinRadius& area, void* userdata, void (*onEntity)(void* userdata, void* entity)) {
        auto& data = *worldData_;

        auto [gridIt, isNew] = data.grids_.try_emplace(entityTypeId, data.spatialCellSize);
        if (isNew) {
            // everything which contains this type is to be put into the new grid
            if (auto typeIt = data.types_.find(entityTypeId); typeIt != data.types_.end()) {
                for (int pageId: typeIt->second.pages) {
                    auto& page = data.entityPageOf(pageId);
                    for (auto [beg, end]: page.getActiveRanges()) {
                        for (int i = beg; i < end; i++) {
                            data.markMoved(page, i);
                        }
                    }
                }
            }
        }

        // bring the grids up to date
        std::vector<std::pair<int, SpatialGrid<void*>*>> indexed;
        for (detail::EntityPage* page: data.movedPages) {
            const auto& interface = requireInterface(page->entityTypeId);

            indexed.clear();
            for (int object = RootObject; object < std::ssize(interface.embeddedComponents); ++object) {
                if (transformOffsetsOf(interface, object).position < 0) {
                    continue;
                }
                const int typeId = object == RootObject ? page->entityTypeId : interface.embeddedComponents[object].entityTypeId;
                if (auto it = data.grids_.find(typeId); it != data.grids_.end()) {
                    indexed.emplace_back(object, &it->second);
                }
            }

            for (int word = 0; word < std::ssize(page->moved); ++word) {
                for (uint64_t bits = page->moved[word]; bits != 0; bits &= bits - 1) {
                    auto* entity = static_cast<std::byte*>(page->entityPtr(word * 64 + std::countr_zero(bits)));
                    for (auto [object, grid]: indexed) {
                        grid->set(entity + offsetOf(interface, object), worldPositionOf(interface, entity, object));
                    }
                }
            }
            page->moved = {};
            page->queuedForReindex = false;
        }
        data.movedPages.clear();

        gridIt->second.forEachWithin(area.center, area.radius, [&](void* entity) {
            onEntity(userdata, entity);
        });
    }

    namespace detail {
        struct LocatedObject {
            const EntityInterface* interface;
            const std::byte* entity;
            int object;
            const EntityPage* page;
            int offset;
        };

        /* The type tells a component apart from whatever contains it at the same address. */
        static LocatedObject locate(const WorldData& data, int32_t entityTypeId, const void* address) {
            const auto* target = static_cast<const std::byte*>(address);
            auto it = data.pagesByAddress_.upper_bound(target);
            if (it != data.pagesByAddress_.begin()) {
                EntityPage& page = *std::prev(it)->second;
                const std::ptrdiff_t distance = target - page.objects;
                const std::ptrdiff_t offset = distance / page.stride;
                if (offset < EntityPageSize && page.isEntityPresent(static_cast<int>(offset))) {
                    const auto& interface = requireInterface(page.entityTypeId);
                    const auto* entity = static_cast<const std::byte*>(page.entityPtr(static_cast<int>(offset)));
                    for (int object = RootObject; object < std::ssize(interface.embeddedComponents); ++object) {
                        const int typeId = object == RootObject ? page.entityTypeId : interface.embeddedComponents[object].entityTypeId;
                        if (typeId == entityTypeId && entity + offsetOf(interface, object) == target) {
                            return {&interface, entity, object, &page, static_cast<int>(offset)};
                        }
                    }
                }
            }
            throw std::invalid_argument("Not an entity or component of this World");
        }
    } // namespace detail

    alia::transform World::transformOfImpl(int entityTypeId, const void* entity) const {
        const auto found = detail::locate(*worldData_, entityTypeId, entity);
        return worldTransformOf(*found.interface, found.entity, found.object);
    }

    std::optional<alia::quatf> World::lookRotationImpl(int entityTypeId, const void* entity, alia::vec3f target) const {
        const auto found = detail::locate(*worldData_, entityTypeId, entity);

        // in the space of the parent, which the rotation is relative to
        const int parent = parentOf(*found.interface, found.object);
        alia::vec3f direction = worldTransformOf(*found.interface, found.entity, parent).inverted().apply(target);
        if (const int position = transformOffsetsOf(*found.interface, found.object).position; position >= 0) {
            direction -= reinterpret_cast<const Position*>(static_cast<const std::byte*>(entity) + position)->get();
        }
        if (direction == alia::vec3f{}) {
            return std::nullopt;
        }

        const alia::vec3f forward = direction.normalized();
        alia::vec3f left = alia::vec3f{0, 0, 1}.cross(forward);
        if (left.length_squared() < 1e-12f) { // straight up or down
            left = {0, 1, 0};
        }
        left = left.normalized();
        return alia::quatf::from_axes(forward, left, forward.cross(left));
    }

    void World::attachEntity(EntityDescriptor descriptor) {
        auto [pageId, offset] = DecomposeEntityDescriptor(descriptor);
        auto& page = worldData_->entityPageAt(pageId);
        auto* entity = static_cast<std::byte*>(page.entityPtr(offset));
        const auto& observables = requireInterface(page.entityTypeId).observables;

        for (size_t i = 0; i < observables.size(); ++i) {
            observables[i].get(entity + observables[i].offset)->site_ = &page.sites[i];
        }
        worldData_->markMoved(page, offset);
    }

    void World::detachEntity(EntityDescriptor descriptor) {
        auto& data = *worldData_;
        auto [pageId, offset] = DecomposeEntityDescriptor(descriptor);
        auto& page = data.entityPageAt(pageId);
        auto* entity = static_cast<std::byte*>(page.entityPtr(offset));
        const auto& interface = requireInterface(page.entityTypeId);

        for (const auto& info: interface.observables) {
            info.get(entity + info.offset)->site_ = nullptr;
        }
        // not left to the next query, since the storage may be reused before then
        for (int object = RootObject; object < std::ssize(interface.embeddedComponents); ++object) {
            const int typeId = object == RootObject ? page.entityTypeId : interface.embeddedComponents[object].entityTypeId;
            if (auto it = data.grids_.find(typeId); it != data.grids_.end()) {
                it->second.erase(entity + offsetOf(interface, object));
            }
        }
        page.moved[offset / 64] &= ~detail::EntityPage::bitOf(offset);
    }

    void World::onObservableChanged(const detail::ObservationSite& base, detail::ObservableBase& observable) {
        const auto& site = static_cast<const detail::PageSite&>(base);
        World& world = *site.world;
        auto& page = *site.page;
        const auto offset = static_cast<int>(
            (reinterpret_cast<std::byte*>(&observable) - page.objects) / page.stride);

        if (site.isTransformPart) {
            world.worldData_->markMoved(page, offset);
        }
        // a component's type may have been unregistered on its own
        if (site.handlesChange && EntityRegistry::instance().findInterface(site.ownerTypeId)) {
            ValueChangedMessage message {.observable = &observable};
            world.sendMessageImpl(site.ownerTypeId, static_cast<std::byte*>(page.entityPtr(offset)) + site.ownerOffset,
                detail::GetMessageTypeId<ValueChangedMessage>(), &message);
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

    AnyRef World::postSpawnImpl(void* entity, int32_t entityTypeId, EntityDescriptor descriptor) {
        attachEntity(descriptor);
        // taken before the handler runs, which may despawn the entity
        const AnyRef ref = worldData_->refOf(descriptor);
        PostSpawnMessage msg {.ref = ref};
        sendMessageImpl(entityTypeId, entity, detail::GetMessageTypeId<PostSpawnMessage>(), &msg);
        return ref;
    }

    AnyRef World::refToImpl(int entityTypeId, const void* entity) {
        const auto found = detail::locate(*worldData_, entityTypeId, entity);
        return worldData_->refOf(descriptorOf(*found.page, found.offset, found.object));
    }

    void* World::resolveImpl(int entityTypeId, AnyRef ref) const {
        auto& data = *worldData_;
        const auto descriptor = data.resolve(ref);
        if (not descriptor) {
            return nullptr;
        }
        auto* page = data.findPage(*descriptor);
        if (not page || page->entityTypeId != entityTypeId) {
            return nullptr;
        }
        return page->entityPtr(static_cast<int>(*descriptor % detail::EntityPageSize));
    }

} // lpg
