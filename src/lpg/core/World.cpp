//
// Created by volt on 12/21/2024.
//

#include "World.hpp"
#include "SysCounter.hpp"
#include "entity.hpp"
#include <lpg/core/message.gen.hpp>
#include "../util/ArrayMap.hpp"
#include "../util/SmallVector.hpp"
#include "../util/SpatialGrid.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <deque>
#include <format>
#include <map>
#include <new>
#include <optional>
#include <set>
#include <span>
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

        struct OwningEntityPage;

        /* Objects of one type at a fixed stride, one for each offset of a page. */
        struct ObjectArray {
            std::byte* first; // the one at offset 0
            int32_t stride;
            int32_t entityTypeId;

            [[nodiscard]] std::byte* at(int offset) const {
                return first + static_cast<size_t>(offset) * stride;
            }

            /* Of the object which contains this address. */
            [[nodiscard]] int offsetOf(const void* address) const {
                return static_cast<int>((static_cast<const std::byte*>(address) - first) / stride);
            }
        };

        struct PageSite: ObservationSite {
            World* world;
            OwningEntityPage* page;
            ObjectArray receivers; // the entities or embedded components which have the member
            bool isTransformPart;
            bool handlesChange;
        };

        /*
         * The page of entities which are not components. The storage is allocated up front, so entities never
         * move while they live.
         *
         * It is followed by a page for each component of its entity type, at any depth, whether embedded or
         * Managed. Together they are a group, in which this page has index 0. Offset N of every page of a group
         * belongs to the entity at offset N of this one, so occupancy is only kept here.
         */
        struct OwningEntityPage {
            ObjectArray objects;
            TransformOffsets transform;

            int32_t pageId;
            int32_t numComponentPages;

            /* of the whole group: the entities, then an array for each Managed component */
            std::unique_ptr<std::byte, AlignedDeleter> storage;

            /* Parallel to the observables of the entity type, followed by those of each Managed component. */
            std::vector<PageSite> sites {};

            /* False once the type of a Managed component has been unregistered, which leaves its page out of the
             * group. Such a group is freed along with its last entity. */
            bool acceptsEntities = true;

            int32_t numActiveEntities = 0;

            std::array<uint64_t, (EntityPageSize + 63) / 64> occupancy {};

            /* entities with a transform which changed since the grids were last brought up to date */
            std::array<uint64_t, (EntityPageSize + 63) / 64> moved {};
            bool queuedForReindex = false;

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
                    .entity = objects.at(off),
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

            [[nodiscard]] SmallVector<std::pair<int, int>, 8> getActiveRanges() const {
                SmallVector<std::pair<int, int>, 8> result;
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

        /* The components which are embedded at one place, in entities or in Managed components. */
        struct EmbeddedEntityPage {
            ObjectArray objects;
            TransformOffsets transform;
            OwningEntityPage* owner; // of the group
            int32_t parent; // index in the group of the page of what contains these
            int32_t objectSize;
        };

        /* The Managed components which one member holds. */
        struct ManagedEntityPage {
            ObjectArray objects;
            TransformOffsets transform;
            OwningEntityPage* owner;
            int32_t parent;
            int32_t memberOffset; // of the Managed member, from the start of the object in the parent page
            ManagedBase* (*getMember)(void* member);
            int32_t firstSite; // index in the sites of the owner
        };

        /* What a page ID stands for, nothing if it is not in use. The accessors are for IDs which are in use. */
        class EntityPage: public std::variant<
            std::monostate, std::unique_ptr<OwningEntityPage>, EmbeddedEntityPage, ManagedEntityPage> {
            decltype(auto) visitComponentPage(auto&& fn) const {
                const auto* embedded = std::get_if<EmbeddedEntityPage>(this);
                return embedded ? fn(*embedded) : fn(std::get<ManagedEntityPage>(*this));
            }

            decltype(auto) visitPage(auto&& fn) const {
                auto* page = owning();
                return page ? fn(*page) : visitComponentPage(fn);
            }

        public:
            using variant::variant;

            [[nodiscard]] bool isInUse() const {
                return not std::holds_alternative<std::monostate>(*this);
            }

            /* Whether these are objects which the World creates, rather than parts of others. */
            [[nodiscard]] bool isStored() const {
                return isInUse() && not std::holds_alternative<EmbeddedEntityPage>(*this);
            }

            /* Null for the pages of components. */
            [[nodiscard]] OwningEntityPage* owning() const {
                const auto* page = std::get_if<std::unique_ptr<OwningEntityPage>>(this);
                return page ? page->get() : nullptr;
            }

            [[nodiscard]] const ObjectArray& objects() const {
                return visitPage([](const auto& page) -> const ObjectArray& { return page.objects; });
            }

            [[nodiscard]] const TransformOffsets& transform() const {
                return visitPage([](const auto& page) -> const TransformOffsets& { return page.transform; });
            }

            /* The first page of the group. */
            [[nodiscard]] OwningEntityPage& owner() const {
                auto* page = owning();
                return page ? *page : *visitComponentPage([](const auto& page) { return page.owner; });
            }

            /* Index in the group of the page of what contains these components. */
            [[nodiscard]] int32_t parent() const {
                return visitComponentPage([](const auto& page) { return page.parent; });
            }
        };

        /* All that is needed to resolve a ref, so that World::at does not have to look at any page. */
        struct IdSlot {
            void* object = nullptr; // null while the ID is not in use
            EntityVersionNumber version = 0;
            int32_t entityTypeId = -1;
        };

        struct TypeStorage {
            std::vector<int> pages; // including those of components
            std::set<int> freePages;
        };

        struct RegisteredSystem {
            std::string name;
            std::optional<SysFreq> frequency; // none for once per tick
            std::move_only_function<void(World&, double)> exec;
        };

        struct WorldData {
            std::vector<EntityPage> entityPages_; // indexed by page ID
            std::map<int32_t, TypeStorage> types_;
            /* by the type which has the position, whether standalone or a component; only types which have
             * been queried by radius */
            std::map<int32_t, SpatialGrid<void*>> grids_;
            std::vector<OwningEntityPage*> movedPages;
            std::map<const std::byte*, OwningEntityPage*> groupsByAddress_; // by the start of their storage
            float spatialCellSize;

            /* Only descriptors which a ref has been asked for have an ID. ID 0 is for refs to nothing. */
            std::vector<IdSlot> ids_ = std::vector<IdSlot>(1); // of every ID ever used
            std::vector<EntityDescriptor> idToDescriptor_ = std::vector<EntityDescriptor>(1); // parallel to ids_
            ArrayMap<int64_t, EntityID> descriptorToId_;
            std::vector<EntityID> freeIds;

            int dispatchDepth = 0;
            std::deque<EntityDescriptor> despawnQueue;
            std::unordered_set<EntityDescriptor> pendingDespawns;
            std::optional<int32_t> purgingType;

            std::deque<RegisteredSystem> systems; // a deque, since running systems may register others
            SystemCounters counters;
            double pendingSteps = 0; // of the master frequency
            bool ticking = false;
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

    namespace {
        /* The descriptor of the object at this offset of the page with this index in the group. */
        EntityDescriptor descriptorOf(const detail::OwningEntityPage& group, int index, int offset) {
            return static_cast<EntityDescriptor>((group.pageId + index) * detail::EntityPageSize + offset);
        }

        /* The pages of components of a group, worked out before anything is allocated. */
        struct GroupLayout {
            struct ComponentPage {
                int32_t entityTypeId;
                int32_t parent; // index in the group
                size_t start; // of the object at offset 0, from the start of the storage
                int32_t stride;
                detail::TransformOffsets transform;
                /* one of these is null */
                const ComponentInfo* embedded;
                const ManagedInfo* managed;
                int32_t memberOffset; // see ManagedEntityPage
            };

            std::vector<ComponentPage> components; // the one at i has index i + 1 in the group
            size_t storageSize = 0;
            size_t storageAlign = 1;

            explicit GroupLayout(const EntityInterface& entity) {
                addComponents(entity, 0, addArray(entity));
            }

        private:
            /* Returns where it starts. */
            size_t addArray(const EntityInterface& type) {
                const size_t align = type.entityAlign;
                const size_t start = (storageSize + align - 1) / align * align;
                storageSize = start + static_cast<size_t>(type.entitySize) * detail::EntityPageSize;
                storageAlign = std::max(storageAlign, align);
                return start;
            }

            /* Those of the entities or Managed components in the page with this index, whose array starts here. */
            void addComponents(const EntityInterface& type, int32_t index, size_t start) {
                for (const auto& info: type.embeddedComponents) {
                    components.push_back({
                        .entityTypeId = info.entityTypeId,
                        .parent = index + 1 + info.parent, // -1 stands for the page itself
                        .start = start + info.offset,
                        .stride = type.entitySize,
                        .transform = info.transform,
                        .embedded = &info,
                    });
                }
                for (const auto& info: type.managedComponents) {
                    const auto& component = requireInterface(info.entityTypeId);
                    const size_t componentStart = addArray(component);
                    components.push_back({
                        .entityTypeId = info.entityTypeId,
                        .parent = index + 1 + info.parent,
                        .start = componentStart,
                        .stride = component.entitySize,
                        .transform = component.transform,
                        .managed = &info,
                        .memberOffset = info.offset
                            - (info.parent < 0 ? 0 : type.embeddedComponents[info.parent].offset),
                    });
                    addComponents(component, static_cast<int32_t>(components.size()), componentStart);
                }
            }
        };
    }

    World::World(float spatialCellSize): worldData_(std::make_unique<detail::WorldData>()) {
        worldData_->spatialCellSize = spatialCellSize;
        SpatialGrid<void*>{spatialCellSize}; // throws if the size is unusable
        EntityRegistry::instance().attachWorld(*this);
    }

    World::~World() {
        EntityRegistry::instance().detachWorld(*this);

        for (size_t pageId = 0; pageId < worldData_->entityPages_.size(); ++pageId) {
            if (auto* page = worldData_->entityPages_[pageId].owning()) {
                destroyEntities(*page);
            }
        }
    }

    std::span<detail::EntityPage> World::pagesOf(const detail::OwningEntityPage& group) const {
        return std::span(worldData_->entityPages_).subspan(group.pageId, group.numComponentPages + 1);
    }

    detail::OwningEntityPage* World::findEntity(EntityDescriptor descriptor) const {
        auto [pageId, offset] = DecomposeEntityDescriptor(descriptor);
        if (pageId >= worldData_->entityPages_.size()) {
            return nullptr;
        }
        auto* page = worldData_->entityPages_[pageId].owning();
        return page && page->isEntityPresent(static_cast<int>(offset)) ? page : nullptr;
    }

    detail::ManagedBase& World::memberOf(const detail::ManagedEntityPage& page, int offset) const {
        const auto& parent = pagesOf(*page.owner)[page.parent];
        return *page.getMember(parent.objects().at(offset) + page.memberOffset);
    }

    void World::bindId(EntityID id, EntityDescriptor descriptor) {
        auto& data = *worldData_;
        auto [pageId, offset] = DecomposeEntityDescriptor(descriptor);
        const auto& objects = data.entityPages_[pageId].objects();

        data.ids_[id].object = objects.at(static_cast<int>(offset));
        data.ids_[id].entityTypeId = objects.entityTypeId;
        data.idToDescriptor_[id] = descriptor;
        data.descriptorToId_[descriptor] = id;
    }

    std::optional<EntityID> World::unbindId(EntityDescriptor descriptor) {
        auto& data = *worldData_;
        if (not data.descriptorToId_.contains(descriptor)) {
            return std::nullopt;
        }
        const EntityID id = data.descriptorToId_.at(descriptor);
        data.descriptorToId_.erase(descriptor);
        data.ids_[id].object = nullptr;
        return id;
    }

    AnyRef World::refOf(EntityDescriptor descriptor) {
        auto& data = *worldData_;
        if (not data.descriptorToId_.contains(descriptor)) {
            EntityID id;
            if (data.freeIds.empty()) {
                id = static_cast<EntityID>(data.ids_.size());
                data.ids_.emplace_back();
                data.idToDescriptor_.emplace_back();
            } else {
                id = data.freeIds.back();
                data.freeIds.pop_back();
            }
            bindId(id, descriptor);
        }
        const EntityID id = data.descriptorToId_.at(descriptor);
        return {.id = id, .version = data.ids_[id].version};
    }

    std::optional<EntityDescriptor> World::resolve(AnyRef ref) const {
        const auto& data = *worldData_;
        if (ref.id >= data.ids_.size() || not data.ids_[ref.id].object || data.ids_[ref.id].version != ref.version) {
            return std::nullopt;
        }
        return data.idToDescriptor_[ref.id];
    }

    void World::retireId(EntityDescriptor descriptor) {
        if (auto id = unbindId(descriptor)) {
            ++worldData_->ids_[*id].version;
            worldData_->freeIds.push_back(*id);
        }
    }

    void World::constructComponents(detail::OwningEntityPage& group, int offset) {
        attachObject(group, 0, offset);
        markMoved(group, offset);

        int index = 1;
        try {
            for (; index <= group.numComponentPages; ++index) {
                // looked up each time, since constructors may do anything
                const auto* page = std::get_if<detail::ManagedEntityPage>(&pagesOf(group)[index]);
                if (not page) {
                    continue;
                }
                void* object = page->objects.at(offset);
                detail::ManagedBase& member = memberOf(*page, offset);
                requireInterface(page->objects.entityTypeId).construct(object);
                attachObject(group, index, offset);
                member.object_ = object;
                member.ref_ = refOf(descriptorOf(group, index, offset));
            }
        } catch (...) {
            destroyObjects(group, offset, 0, index);
            releaseEntity(descriptorOf(group, 0, offset));
            throw;
        }
    }

    void World::destroyObjects(detail::OwningEntityPage& group, int offset, int beginIndex, int endIndex) {
        for (int index = beginIndex; index < endIndex; ++index) {
            detachObject(group, index, offset);
        }
        // as with embedded components, Managed ones still exist while their owner is being destroyed
        for (int index = beginIndex; index < endIndex; ++index) {
            const auto& page = pagesOf(group)[index];
            if (page.isStored()) {
                const auto objects = page.objects();
                requireInterface(objects.entityTypeId).destroy(objects.at(offset));
            }
        }
    }

    void World::destroyEntity(detail::OwningEntityPage& group, int offset) {
        destroyObjects(group, offset, 0, group.numComponentPages + 1);
        releaseEntity(descriptorOf(group, 0, offset));
    }

    void World::destroyEntities(detail::OwningEntityPage& group) {
        for (auto [beg, end]: group.getActiveRanges()) {
            for (int i = beg; i < end; i++) {
                destroyEntity(group, i);
            }
        }
    }

    std::optional<EntityDescriptor> World::containerOf(EntityDescriptor descriptor) const {
        auto [pageId, offset] = DecomposeEntityDescriptor(descriptor);
        const auto& page = worldData_->entityPages_[pageId];
        if (page.owning()) {
            return std::nullopt;
        }
        return descriptorOf(page.owner(), page.parent(), static_cast<int>(offset));
    }

    alia::vec3f World::worldPositionOf(EntityDescriptor descriptor) const {
        alia::vec3f point {};
        for (std::optional<EntityDescriptor> next = descriptor; next; next = containerOf(*next)) {
            auto [pageId, offset] = DecomposeEntityDescriptor(*next);
            const auto& page = worldData_->entityPages_[pageId];
            point = page.transform().apply(page.objects().at(static_cast<int>(offset)), point);
        }
        return point;
    }

    alia::transform World::worldTransformOf(std::optional<EntityDescriptor> descriptor) const {
        alia::transform result = alia::transform::identity();
        for (; descriptor; descriptor = containerOf(*descriptor)) {
            auto [pageId, offset] = DecomposeEntityDescriptor(*descriptor);
            const auto& page = worldData_->entityPages_[pageId];
            result.then(page.transform().matrix(page.objects().at(static_cast<int>(offset))));
        }
        return result;
    }

    void World::markMoved(detail::OwningEntityPage& page, int offset) {
        page.moved[offset / 64] |= detail::OwningEntityPage::bitOf(offset);
        if (not page.queuedForReindex) {
            worldData_->movedPages.push_back(&page);
            page.queuedForReindex = true;
        }
    }

    void World::reindex(const detail::OwningEntityPage& group, int offset) {
        const auto pages = pagesOf(group);
        for (int index = 0; index < std::ssize(pages); ++index) {
            const auto& page = pages[index];
            const auto& transform = page.isInUse() ? page.transform() : detail::TransformOffsets{};
            if (transform.position < 0 || transform.unobservedPosition) {
                continue;
            }
            if (auto it = worldData_->grids_.find(page.objects().entityTypeId); it != worldData_->grids_.end()) {
                it->second.set(page.objects().at(offset), worldPositionOf(descriptorOf(group, index, offset)));
            }
        }
    }


    /* Component types which have been unregistered since can make groups of the same entity type differ. */
    static void assertPagesCompatible(std::span<const detail::EntityPage> group1, std::span<const detail::EntityPage> group2) {
        const bool compatible = std::ranges::equal(group1, group2, [&](const auto& page1, const auto& page2) {
            if (page1.index() != page2.index() || not page1.isInUse()) {
                return page1.index() == page2.index();
            }
            const auto& objects1 = page1.objects();
            const auto& objects2 = page2.objects();
            return objects1.entityTypeId == objects2.entityTypeId && objects1.stride == objects2.stride
                && objects1.first - group1[0].objects().first == objects2.first - group2[0].objects().first;
        });
        if (not compatible) {
            throw std::runtime_error("Pages are not compatible");
        }
    }

    detail::OwningEntityPage& World::requireOwningPage(size_t pageId) const {
        auto* page = worldData_->entityPages_.at(pageId).owning();
        if (not page) {
            throw std::runtime_error("Components can only be moved along with their entity");
        }
        return *page;
    }

    void World::relocateEntity(EntityDescriptor targetDescriptor, EntityDescriptor sourceDescriptor) {
        auto& data = *worldData_;

        auto [dstPageId, dstOff] = DecomposeEntityDescriptor(targetDescriptor);
        auto [srcPageId, srcOff] = DecomposeEntityDescriptor(sourceDescriptor);

        auto& dstPage = requireOwningPage(dstPageId);
        auto& srcPage = requireOwningPage(srcPageId);
        const auto dstGroup = pagesOf(dstPage);
        const auto srcGroup = pagesOf(srcPage);

        assertPagesCompatible(srcGroup, dstGroup);

        if (dstPage.isEntityPresent(dstOff) || not srcPage.isEntityPresent(srcOff)) {
            throw std::runtime_error("invalid relocation");
        }

        for (int index = 0; index < std::ssize(srcGroup); ++index) {
            if (not srcGroup[index].isStored()) {
                continue;
            }
            void* dst = dstGroup[index].objects().at(dstOff);
            requireInterface(srcGroup[index].objects().entityTypeId).move(dst, srcGroup[index].objects().at(srcOff));
            // moving leaves Managed members alone
            if (const auto* page = std::get_if<detail::ManagedEntityPage>(&dstGroup[index])) {
                detail::ManagedBase& to = memberOf(*page, dstOff);
                to.object_ = dst;
                to.ref_ = memberOf(std::get<detail::ManagedEntityPage>(srcGroup[index]), srcOff).ref_;
            }
        }
        destroyObjects(srcPage, srcOff, 0, static_cast<int>(srcGroup.size()));

        dstPage.occupancy[dstOff / 64] |= detail::OwningEntityPage::bitOf(dstOff);
        ++dstPage.numActiveEntities;
        if (dstPage.isFull()) {
            data.types_[dstPage.objects.entityTypeId].freePages.erase(dstPage.pageId);
        }
        for (int index = 0; index < std::ssize(srcGroup); ++index) {
            if (auto id = unbindId(descriptorOf(srcPage, index, srcOff))) {
                bindId(*id, descriptorOf(dstPage, index, dstOff));
            }
            attachObject(dstPage, index, dstOff);
        }
        markMoved(dstPage, dstOff);
        releaseEntity(sourceDescriptor);
    }

    void World::swapEntities(EntityDescriptor targetDescriptor, EntityDescriptor sourceDescriptor) {
        auto [dstPageId, dstOff] = DecomposeEntityDescriptor(targetDescriptor);
        auto [srcPageId, srcOff] = DecomposeEntityDescriptor(sourceDescriptor);

        auto& dstPage = requireOwningPage(dstPageId);
        auto& srcPage = requireOwningPage(srcPageId);

        assertPagesCompatible(pagesOf(srcPage), pagesOf(dstPage));

        if (not srcPage.isEntityPresent(srcOff) || not dstPage.isEntityPresent(dstOff)) {
            throw std::runtime_error("cannot swap with empty");
        }

        for (const auto& page: pagesOf(srcPage)) {
            if (not page.isStored()) {
                continue;
            }
            const auto& interface = requireInterface(page.objects().entityTypeId);
            if (not interface.swap) {
                throw std::runtime_error("entity type '" + interface.name + "' is not swappable");
            }
        }

        for (int index = 0; index <= srcPage.numComponentPages; ++index) {
            // pages are looked up again after swapping, since handlers of the changes may create some
            if (pagesOf(srcPage)[index].isStored()) {
                const auto srcObjects = pagesOf(srcPage)[index].objects();
                const auto dstObjects = pagesOf(dstPage)[index].objects();
                requireInterface(srcObjects.entityTypeId).swap(dstObjects.at(dstOff), srcObjects.at(srcOff));
            }
            // swapping leaves Managed members alone, and each still holds the object at its own offset
            if (const auto* srcManaged = std::get_if<detail::ManagedEntityPage>(&pagesOf(srcPage)[index])) {
                const auto& dstManaged = std::get<detail::ManagedEntityPage>(pagesOf(dstPage)[index]);
                std::swap(memberOf(dstManaged, dstOff).ref_, memberOf(*srcManaged, srcOff).ref_);
            }

            const EntityDescriptor srcObject = descriptorOf(srcPage, index, srcOff);
            const EntityDescriptor dstObject = descriptorOf(dstPage, index, dstOff);
            const auto srcId = unbindId(srcObject);
            const auto dstId = unbindId(dstObject);
            if (srcId) {
                bindId(*srcId, dstObject);
            }
            if (dstId) {
                bindId(*dstId, srcObject);
            }
        }
        // equal values are not reported as changes, but the containers may differ
        markMoved(dstPage, dstOff);
        markMoved(srcPage, srcOff);
    }

    int32_t World::createNewPage(int entityTypeId) {
        auto& data = *worldData_;

        const auto& interface = requireInterface(entityTypeId);
        const GroupLayout layout(interface);
        const auto numComponentPages = static_cast<int32_t>(layout.components.size());

        // the group takes the first run of unused IDs which is long enough
        int32_t newPageId = 0;
        for (int32_t id = 0; id < std::ssize(data.entityPages_) && id - newPageId <= numComponentPages;) {
            if (const auto* page = data.entityPages_[id].owning()) {
                // IDs which are not in use inside of a group stay reserved for it
                id += page->numComponentPages + 1;
                newPageId = id;
            } else {
                ++id;
            }
        }
        while (std::ssize(data.entityPages_) <= newPageId + numComponentPages) {
            data.entityPages_.emplace_back();
        }

        auto align = std::align_val_t(layout.storageAlign);
        std::unique_ptr<std::byte, detail::AlignedDeleter> storage {
            static_cast<std::byte*>(::operator new(layout.storageSize, align)),
            detail::AlignedDeleter{align}
        };

        std::byte* const start = storage.get();
        auto& group = *data.entityPages_[newPageId].emplace<std::unique_ptr<detail::OwningEntityPage>>(
            std::make_unique<detail::OwningEntityPage>(detail::OwningEntityPage{
                .objects = {start, interface.entitySize, entityTypeId},
                .transform = interface.transform,
                .pageId = newPageId,
                .numComponentPages = numComponentPages,
                .storage = std::move(storage),
            }));
        data.groupsByAddress_[start] = &group;
        addSites(group, group.objects);

        auto& typeStorage = data.types_[entityTypeId];
        typeStorage.pages.push_back(newPageId);
        typeStorage.freePages.insert(newPageId);
        for (int32_t pageId = newPageId + 1; const auto& component: layout.components) {
            const detail::ObjectArray objects {start + component.start, component.stride, component.entityTypeId};
            if (component.embedded) {
                data.entityPages_[pageId].emplace<detail::EmbeddedEntityPage>(detail::EmbeddedEntityPage{
                    .objects = objects,
                    .transform = component.transform,
                    .owner = &group,
                    .parent = component.parent,
                    .objectSize = component.embedded->size,
                });
            } else {
                data.entityPages_[pageId].emplace<detail::ManagedEntityPage>(detail::ManagedEntityPage{
                    .objects = objects,
                    .transform = component.transform,
                    .owner = &group,
                    .parent = component.parent,
                    .memberOffset = component.memberOffset,
                    .getMember = component.managed->get,
                    .firstSite = static_cast<int32_t>(group.sites.size()),
                });
                addSites(group, objects);
            }
            data.types_[component.entityTypeId].pages.push_back(pageId);
            ++pageId;
        }

        return newPageId;
    }

    void World::addSites(detail::OwningEntityPage& group, const detail::ObjectArray& objects) {
        const int changeId = detail::GetMessageTypeId<ValueChangedMessage>();
        for (const auto& info: requireInterface(objects.entityTypeId).observables) {
            const int32_t receiverType = info.ownerTypeId == -1 ? objects.entityTypeId : info.ownerTypeId;
            const auto* receiver = EntityRegistry::instance().findInterface(receiverType);

            detail::PageSite site;
            site.changed = &World::onObservableChanged;
            site.world = this;
            site.page = &group;
            site.receivers = {objects.first + info.ownerOffset, objects.stride, receiverType};
            site.isTransformPart = info.isTransformPart;
            site.handlesChange = receiver && receiver->sendMessage.contains(changeId);
            group.sites.push_back(site);
        }
    }

    void World::freePages(size_t beginPageId, size_t endPageId) {
        auto& data = *worldData_;
        for (size_t pageId = beginPageId; pageId < endPageId; ++pageId) {
            auto& page = data.entityPages_[pageId];
            if (page.isInUse()) {
                std::erase(data.types_[page.objects().entityTypeId].pages, pageId);
                page.emplace<std::monostate>();
            }
        }
    }

    void World::freeGroup(detail::OwningEntityPage& group) {
        auto& data = *worldData_;
        std::erase(data.movedPages, &group);
        data.groupsByAddress_.erase(group.objects.first);
        data.types_[group.objects.entityTypeId].freePages.erase(group.pageId);
        freePages(group.pageId, group.pageId + group.numComponentPages + 1);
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
        auto& page = *worldData_->entityPages_[pageId].owning();
        auto reserveResult = page.reserveEntity();
        if (not reserveResult) {
            throw std::runtime_error("getFreePage() returned non-free page (this should never happen)");
        }
        if (page.isFull()) {
            worldData_->types_[entityTypeId].freePages.erase(pageId);
        }
        return detail::ReserveEntityResult{
            .entity = reserveResult->entity,
            .descriptor = descriptorOf(page, 0, reserveResult->offset)
        };
    }

    void World::releaseEntity(EntityDescriptor descriptor) {
        auto [pageId, offset] = DecomposeEntityDescriptor(descriptor);
        auto& page = *worldData_->entityPages_[pageId].owning();
        for (int index = 0; index <= page.numComponentPages; ++index) {
            retireId(descriptorOf(page, index, static_cast<int>(offset)));
        }
        page.releaseEntity(static_cast<int>(offset));
        if (page.acceptsEntities) {
            worldData_->types_[page.objects.entityTypeId].freePages.insert(page.pageId);
        } else if (page.isEmpty()) {
            freeGroup(page);
        }
    }

    void World::addSystem(const std::string& name, std::optional<SysFreq> frequency,
        std::move_only_function<void(World&, double)> exec)
    {
        auto& systems = worldData_->systems;
        if (std::ranges::contains(systems, name, &detail::RegisteredSystem::name)) {
            throw std::runtime_error(std::format("A system called '{}' is already registered", name));
        }
        systems.push_back({name, frequency, std::move(exec)});
    }

    void World::tick(double deltaTime) {
        auto& data = *worldData_;
        if (not std::isfinite(deltaTime) || deltaTime < 0) {
            throw std::invalid_argument("deltaTime must be finite and not negative");
        }
        if (data.ticking || isDispatching()) {
            throw std::logic_error("World::tick cannot be called from a system or a message handler");
        }

        data.ticking = true;
        struct Reset {
            bool& flag;
            ~Reset() { flag = false; }
        } reset {data.ticking};

        data.pendingSteps += std::min(deltaTime, MaxCatchUpSeconds) * MasterSystemFrequency;
        // the tolerance keeps rounding errors from putting a step off to the next tick
        while (data.pendingSteps >= 1.0 - 1e-6) {
            data.pendingSteps -= 1.0;
            const SysFreqSet due = data.counters.tick();

            [&]<size_t... I>(std::index_sequence<I...>) {
                ((due.test(I) ? broadcastMessage(FixedUpdateMessage<static_cast<SysFreq>(I)>{}) : void()), ...);
            }(std::make_index_sequence<std::to_underlying(SysFreq::MAX)>{});
            for (size_t i = 0; i < data.systems.size(); ++i) {
                auto& system = data.systems[i];
                if (system.frequency && due.test(std::to_underlying(*system.frequency))) {
                    system.exec(*this, SysFreqToPeriod(*system.frequency));
                }
            }
        }

        broadcastMessage(UpdateMessage{.deltaTime = deltaTime});
        for (size_t i = 0; i < data.systems.size(); ++i) {
            auto& system = data.systems[i];
            if (not system.frequency) {
                system.exec(*this, deltaTime);
            }
        }
    }

    bool World::despawnEntity(AnyRef ref) {
        auto& data = *worldData_;

        const auto descriptor = resolve(ref);
        if (not descriptor) {
            return false;
        }
        if (not findEntity(*descriptor) || not data.pendingDespawns.insert(*descriptor).second) {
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

            auto* page = findEntity(descriptor);
            // entities of a type being purged have already been sent PreKill
            if (not page || page->objects.entityTypeId == data.purgingType) {
                data.pendingDespawns.erase(descriptor);
                continue;
            }

            const auto offset = static_cast<int>(descriptor % detail::EntityPageSize);
            try {
                if (auto send = requireInterface(page->objects.entityTypeId).sendPreKill) {
                    send(*this, page->objects.at(offset));
                }
            } catch (...) {
                data.pendingDespawns.erase(descriptor);
                throw;
            }

            destroyEntity(*page, offset);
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

        data.purgingType = entityTypeId;
        try {
            {
                detail::DispatchScope scope(data);
                const auto pages = typeStorage.pages;
                for (int pageId: pages) {
                    const auto& page = data.entityPages_[pageId];
                    // embedded components are not sent PreKill, their entities live on
                    if (not page.isStored() || not interface.sendPreKill) {
                        continue;
                    }
                    const auto objects = page.objects(); // handlers may add pages
                    for (auto [beg, end]: page.owner().getActiveRanges()) {
                        for (int i = beg; i < end; i++) {
                            interface.sendPreKill(*this, objects.at(i));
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
            const auto& page = data.entityPages_[pageId];
            if (auto* group = page.owning()) {
                destroyEntities(*group);
                // unless it went along with its last entity
                if (data.entityPages_[pageId].owning()) {
                    freeGroup(*group);
                }
            } else if (std::holds_alternative<detail::ManagedEntityPage>(page)) {
                purgeManagedPage(pageId);
            } else if (page.isInUse()) {
                // embedded components last as long as what contains them
                for (auto [beg, end]: page.owner().getActiveRanges()) {
                    for (int i = beg; i < end; i++) {
                        retireId(static_cast<EntityDescriptor>(pageId * detail::EntityPageSize + i));
                    }
                }
            }
        }
        typeStorage.freePages.clear();
    }

    void World::purgeManagedPage(size_t pageId) {
        auto& data = *worldData_;
        const auto page = std::get<detail::ManagedEntityPage>(data.entityPages_[pageId]);
        auto& group = *page.owner;

        // its own components are next to it, up to the first page which belongs to something before it
        const int beginIndex = static_cast<int>(pageId) - group.pageId;
        int endIndex = beginIndex + 1;
        for (const auto pages = pagesOf(group); endIndex < std::ssize(pages); ++endIndex) {
            if (pages[endIndex].isInUse() && pages[endIndex].parent() < beginIndex) {
                break;
            }
        }

        for (auto [beg, end]: group.getActiveRanges()) {
            for (int i = beg; i < end; i++) {
                detail::ManagedBase& member = memberOf(page, i);
                member.object_ = nullptr;
                member.ref_ = {};
                destroyObjects(group, i, beginIndex, endIndex);
                for (int index = beginIndex; index < endIndex; ++index) {
                    retireId(descriptorOf(group, index, i));
                }
            }
        }
        freePages(group.pageId + beginIndex, group.pageId + endIndex);

        // new entities need all of their components
        group.acceptsEntities = false;
        data.types_[group.objects.entityTypeId].freePages.erase(group.pageId);
        if (group.isEmpty()) {
            freeGroup(group);
        }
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
            const auto& page = data.entityPages_[pageId];
            const auto& objects = page.objects();
            const auto* embedded = std::get_if<detail::EmbeddedEntityPage>(&page);
            for (auto [beg, end]: page.owner().getActiveRanges()) {
                if (not embedded) {
                    onEntity(userdata, objects.at(beg), objects.at(end));
                    continue;
                }
                //TODO optimize this (use strided spans)
                for (int i = beg; i != end; ++i) {
                    onEntity(userdata, objects.at(i), objects.at(i) + embedded->objectSize);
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
                    auto& page = data.entityPages_[pageId].owner();
                    for (auto [beg, end]: page.getActiveRanges()) {
                        for (int i = beg; i < end; i++) {
                            markMoved(page, i);
                        }
                    }
                }
            }
        }

        // bring the grids up to date
        for (detail::OwningEntityPage* page: data.movedPages) {
            for (int word = 0; word < std::ssize(page->moved); ++word) {
                for (uint64_t bits = page->moved[word]; bits != 0; bits &= bits - 1) {
                    reindex(*page, word * 64 + std::countr_zero(bits));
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

    void World::forEachRunImpl(int entityTypeId, void* userdata,
        void (*onRun)(void* userdata, std::byte* first, size_t count, size_t stride)) const
    {
        const auto& data = *worldData_;

        auto typeIt = data.types_.find(entityTypeId);
        if (typeIt == data.types_.end()) {
            return;
        }

        for (auto pageId: typeIt->second.pages) {
            const auto& page = data.entityPages_[pageId];
            const auto& objects = page.objects();
            for (auto [beg, end]: page.owner().getActiveRanges()) {
                onRun(userdata, objects.at(beg), static_cast<size_t>(end - beg), objects.stride);
            }
        }
    }

    void World::forEachStridedWithinImpl(int entityTypeId, const WithinRadius& area, void* userdata,
        void (*onEntity)(void* userdata, void* entity, size_t stride))
    {
        struct Env {
            std::map<const void*, size_t> strides; // by the first object of each page
            void* userdata;
            void (*onEntity)(void* userdata, void* entity, size_t stride);
        } env {.userdata = userdata, .onEntity = onEntity};

        if (auto typeIt = worldData_->types_.find(entityTypeId); typeIt != worldData_->types_.end()) {
            for (auto pageId: typeIt->second.pages) {
                const auto& objects = worldData_->entityPages_[pageId].objects();
                env.strides.emplace(objects.first, objects.stride);
            }
        }

        forEachEntityWithinImpl(entityTypeId, area, &env, [](void* vpEnv, void* entity) {
            const Env& env = *static_cast<Env*>(vpEnv);
            const size_t stride = std::prev(env.strides.upper_bound(entity))->second;
            env.onEntity(env.userdata, entity, stride);
        });
    }

    EntityDescriptor World::locate(int32_t entityTypeId, const void* address) const {
        const auto* target = static_cast<const std::byte*>(address);
        const auto& groups = worldData_->groupsByAddress_;
        auto it = groups.upper_bound(target);
        if (it != groups.begin()) {
            const detail::OwningEntityPage& group = *std::prev(it)->second;
            const auto pages = pagesOf(group);
            for (int index = 0; index < std::ssize(pages); ++index) {
                if (not pages[index].isInUse()) {
                    continue;
                }
                const auto& objects = pages[index].objects();
                if (objects.entityTypeId != entityTypeId || target < objects.first) {
                    continue;
                }
                const std::ptrdiff_t distance = target - objects.first;
                const std::ptrdiff_t offset = distance / objects.stride;
                if (distance % objects.stride == 0 && offset < detail::EntityPageSize
                        && group.isEntityPresent(static_cast<int>(offset))) {
                    return descriptorOf(group, index, static_cast<int>(offset));
                }
            }
        }
        throw std::invalid_argument("Not an entity or component of this World");
    }

    alia::transform World::transformOfImpl(int entityTypeId, const void* entity) const {
        return worldTransformOf(locate(entityTypeId, entity));
    }

    std::optional<alia::quatf> World::lookRotationImpl(int entityTypeId, const void* entity, alia::vec3f target) const {
        const EntityDescriptor descriptor = locate(entityTypeId, entity);
        const auto& page = worldData_->entityPages_[descriptor / detail::EntityPageSize];

        // in the space of the parent, which the rotation is relative to
        alia::vec3f direction = worldTransformOf(containerOf(descriptor)).inverted().apply(target);
        if (page.transform().position >= 0) {
            direction -= page.transform().positionOf(static_cast<const std::byte*>(entity));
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

    void World::attachObject(const detail::OwningEntityPage& group, int index, int offset) {
        const auto& page = pagesOf(group)[index];
        if (not page.isStored()) {
            return;
        }
        const auto* managed = std::get_if<detail::ManagedEntityPage>(&page);
        const detail::PageSite* site = group.sites.data() + (managed ? managed->firstSite : 0);
        for (const auto& info: requireInterface(page.objects().entityTypeId).observables) {
            info.get(page.objects().at(offset) + info.offset)->site_ = site++;
        }
    }

    void World::detachObject(detail::OwningEntityPage& group, int index, int offset) {
        const auto& page = pagesOf(group)[index];
        if (not page.isInUse()) {
            return;
        }
        std::byte* object = page.objects().at(offset);
        if (page.isStored()) {
            for (const auto& info: requireInterface(page.objects().entityTypeId).observables) {
                info.get(object + info.offset)->site_ = nullptr;
            }
        }
        // not left to the next query, since the storage may be reused before then
        if (auto it = worldData_->grids_.find(page.objects().entityTypeId); it != worldData_->grids_.end()) {
            it->second.erase(object);
        }
        if (page.owning()) {
            group.moved[offset / 64] &= ~detail::OwningEntityPage::bitOf(offset);
        }
    }

    void World::onObservableChanged(const detail::ObservationSite& base, detail::ObservableBase& observable) {
        const auto& site = static_cast<const detail::PageSite&>(base);
        World& world = *site.world;
        const int offset = site.receivers.offsetOf(&observable);

        if (site.isTransformPart) {
            world.markMoved(*site.page, offset);
        }
        // a component's type may have been unregistered on its own
        if (site.handlesChange && EntityRegistry::instance().findInterface(site.receivers.entityTypeId)) {
            ValueChangedMessage message {.observable = &observable};
            world.sendMessageImpl(site.receivers.entityTypeId, site.receivers.at(offset),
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

        // Collected before any handler runs, so entities spawned by handlers are left out
        SmallVector<Batch, 8> batches;

        auto collect = [&](int32_t typeId) {
            const auto* interface = EntityRegistry::instance().findInterface(typeId);
            if (not interface || not interface->sendMessageToManyContiguous.contains(msgTypeId)) {
                return;
            }

            struct Env {
                SmallVectorImpl<Batch>& batches;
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
        auto [pageId, offset] = DecomposeEntityDescriptor(descriptor);
        constructComponents(*worldData_->entityPages_[pageId].owning(), static_cast<int>(offset));

        // taken before the handlers run, which may despawn the entity
        const AnyRef ref = refOf(descriptor);
        if (auto send = requireInterface(entityTypeId).sendPostSpawn) {
            {
                detail::DispatchScope scope(*worldData_);
                send(*this, entity);
            }
            flushDespawns();
        }
        return ref;
    }

    AnyRef World::refToImpl(int entityTypeId, const void* entity) {
        return refOf(locate(entityTypeId, entity));
    }

    void* World::resolveImpl(int entityTypeId, AnyRef ref) const {
        const auto& ids = worldData_->ids_;
        if (ref.id >= ids.size()) {
            return nullptr;
        }
        const detail::IdSlot& slot = ids[ref.id];
        return slot.version == ref.version && slot.entityTypeId == entityTypeId ? slot.object : nullptr;
    }

} // lpg
