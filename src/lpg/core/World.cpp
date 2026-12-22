//
// Created by volt on 12/21/2024.
//

#include "World.hpp"
#include "SysCounter.hpp"
#include "entity.hpp"
#include "message.hpp"
#include "../util/ArrayMap.hpp"

#include <bit>
#include <list>
#include <optional>
#include <set>
#include <unordered_map>
#include <vector>


// TODO better separation of concerns and general cleanup across this entire file

namespace lpg {
    namespace detail {
        static constexpr inline unsigned EntityPageSize = 256;
        static constexpr inline unsigned LogEntityPageSize = 8;
        static_assert(EntityPageSize == (1 << LogEntityPageSize));

        struct EntityPage {
            int32_t entityTypeId;
            int32_t pageId;
            int32_t parentPage;

            std::vector<int32_t> managedComponentPageOffsets;
            int32_t entityStride;

            int32_t numActiveEntities = 0;

            std::array<uint64_t, (EntityPageSize + 63) / 64> occupancy;

            std::vector<std::byte> storage;

            [[nodiscard]] std::optional<int> findFreeOffset() const {
                for (int i = 0; i < occupancy.size(); i++) {
                    if (int bits = std::countr_zero(occupancy[i]); bits < 64) {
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
                int targetSize = (off + 1) * entityStride;

                if (storage.size() < targetSize) {
                    storage.resize(targetSize);
                }

                occupancy[off / 64] |= (1 << (off % 64));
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
                uint64_t mask = (1 << (offset % 64));
                if (occupancy[offset / 64] & mask) {
                    occupancy[offset / 64] &= ~mask;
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
                return occupancy[offset / 64] & (1 << (offset % 64));
            }

            void* entityPtr(int offset) {
                return storage.data() + offset * entityStride;
            }
            void* componentPtr(int offset, int componentOffset) {
                return static_cast<std::byte*>(entityPtr(offset)) + componentOffset;
            }

            //TODO [optimization] return a custom-made range instead of std::vector
            [[nodiscard]] std::vector<std::pair<int, int>> getActiveRanges() const {
                std::vector<std::pair<int, int>> result;
                result.reserve(8);
                int curBegin = 0, curEnd = 0;
                for (int i = 0; i < occupancy.size(); i++) {
                    uint64_t tmp = occupancy[i];
                    int pos = 0;
                    while (tmp != 0) {
                        int t0 = std::countr_zero(tmp);
                        tmp >>= t0 & 63;
                        int t1 = std::countr_one(tmp);
                        tmp >>= t1 & 63;
                        if (t1 == 64) {
                            tmp = 0;
                        }

                        int begin = pos + t0;
                        int end = begin + t1;
                        pos += t0 + t1;

                        begin += 64 * i;
                        end += 64 * i;

                        if (curEnd == begin) {
                            curEnd = end;
                        } else if (curBegin != curEnd) {
                            result.emplace_back(curBegin, curEnd);
                            curBegin = begin;
                            curEnd = end;
                        }
                    }
                }
                if (curBegin != curEnd) {
                    result.emplace_back(curBegin, curEnd);
                }

                return result;
            }
        };

        struct WorldData {
            std::unordered_map<std::string, int> entityTypeMap_;

            struct ComponentInfo {
                int pageId;
                int componentOffset;
            };

            ArrayMap<int64_t, EntityInterface> entTypeIdToInterface_;
            ArrayMap<int64_t, EntityPage> entityPages_;
            ArrayMap<int64_t, std::vector<int>> entTypeIdToPages_;
            ArrayMap<int64_t, std::vector<ComponentInfo>> entCompTypeIdToPages_;
            ArrayMap<int64_t, std::set<int>> entTypeIdToFreePages_;
            ArrayMap<int64_t, EntityDescriptor> idToDescriptor_;
            ArrayMap<int64_t, EntityID> descriptorToId_;
            ArrayMap<int64_t, EntityVersionNumber> idToVersion_;
            ArrayMap<int64_t, std::vector<int>> msgTypeToCompatibleEntTypes_;

            int maxEntityTypeId = 0;
            int maxMsgTypeId = 0;

            std::unordered_map<std::string, int32_t> hmEntNameToId_;
            std::unordered_map<std::string, int32_t> hmMessageTypeNameToId_;

            bool initFinalized = false;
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

    World::World() {
        this->worldData_ = detail::WorldData{};
    }

    World::~World() {
        auto& data = std::any_cast<detail::WorldData&>(worldData_);

        // Destroy all entities stored by each EntityPage.
        // Consider during refactor: in principle, EntityPage should be responsible for this
        for (int pageNum=0; pageNum<data.entityPages_.size(); ++pageNum) {
            if (not data.entityPages_.contains(pageNum)) {
                continue;
            }
            auto& page = data.entityPages_[pageNum];
            auto& interface = data.entTypeIdToInterface_.at(page.entityTypeId);
            for (auto [beg, end]: page.getActiveRanges()) {
                for (int i = beg; i < end; i++) {
                    interface.destroy(page.entityPtr(i));
                }
            }
        }
    }



    static void assertPagesCompatible(const detail::EntityPage& page1, const detail::EntityPage& page2) {
        if (page1.entityTypeId != page2.entityTypeId) {
            throw std::runtime_error("Pages are not compatible");
        }
    }

    void World::relocateEntity(int32_t targetDescriptor, int32_t sourceDescriptor) {
        auto& data = std::any_cast<detail::WorldData &>(worldData_);

        auto [dstPageId, dstOff] = DecomposeEntityDescriptor(targetDescriptor);
        auto [srcPageId, srcOff] = DecomposeEntityDescriptor(sourceDescriptor);

        auto& dstPage = data.entityPages_.at(dstPageId);
        auto& srcPage = data.entityPages_.at(srcPageId);

        assertPagesCompatible(srcPage, dstPage);

        if (dstPage.isEntityPresent(dstOff)) {
            throw std::runtime_error("invalid relocation");
        }

        const auto& interface = data.entTypeIdToInterface_.at(srcPage.entityTypeId);

        void* dst = dstPage.entityPtr(dstOff);
        void* src = srcPage.entityPtr(srcOff);

        interface.move(dst, src);
        interface.destroy(src);
    }

    void World::swapEntities(int32_t targetDescriptor, int32_t sourceDescriptor) {
        auto& data = std::any_cast<detail::WorldData &>(worldData_);

        auto [dstPageId, dstOff] = DecomposeEntityDescriptor(targetDescriptor);
        auto [srcPageId, srcOff] = DecomposeEntityDescriptor(sourceDescriptor);

        auto& dstPage = data.entityPages_.at(dstPageId);
        auto& srcPage = data.entityPages_.at(srcPageId);

        assertPagesCompatible(srcPage, dstPage);

        if (not srcPage.isEntityPresent(srcOff) || not dstPage.isEntityPresent(dstOff)) {
            throw std::runtime_error("cannot swap with empty");
        }

        const auto& interface = data.entTypeIdToInterface_.at(srcPage.entityTypeId);

        void* dst = dstPage.entityPtr(dstOff);
        void* src = srcPage.entityPtr(srcOff);

        interface.swap(dst, src);
    }

    int32_t World::createNewPage(int entityTypeId) {
        auto& data = std::any_cast<detail::WorldData &>(worldData_);

        const auto& interface = data.entTypeIdToInterface_.at(entityTypeId);
        int32_t newPageId = data.entityPages_.size();

        data.entTypeIdToPages_[entityTypeId].push_back(newPageId);
        data.entTypeIdToFreePages_[entityTypeId].insert(newPageId);
        for (const auto& compInfo: interface.embeddedComponents) {
            data.entCompTypeIdToPages_[compInfo.entityTypeId].push_back({
                .pageId = newPageId,
                .componentOffset = compInfo.offset
            });
        }
        // TODO register managed components
        // TODO create pages for managed components

        data.entityPages_[newPageId] = detail::EntityPage {
            .entityTypeId = entityTypeId,
            .pageId = newPageId,
            .parentPage = -1,
            .managedComponentPageOffsets = {},
            .entityStride = interface.entitySize,
            .numActiveEntities = 0,
            .occupancy = {},
            .storage = {},
        };

        return newPageId;
    }

    int32_t World::getFreePageId(int entityTypeId) {
        auto& data = std::any_cast<detail::WorldData &>(worldData_);

        auto& pageSet = data.entTypeIdToFreePages_.at(entityTypeId);
        if (not pageSet.empty()) {
            return *pageSet.begin();
        } else {
            return createNewPage(entityTypeId);
        }
    }

    detail::ReserveEntityResult World::reserveEntity(int entityTypeId) {
        auto& data = std::any_cast<detail::WorldData &>(worldData_);

        auto pageId = getFreePageId(entityTypeId);
        auto& page = data.entityPages_.at(pageId);
        try {
            auto reserveResult = page.reserveEntity().value();
            if (page.isFull()) {
                data.entTypeIdToFreePages_.at(entityTypeId).erase(pageId);
            }
            return detail::ReserveEntityResult{
                .entity = page.entityPtr(reserveResult.offset),
                .descriptor = static_cast<int32_t>(page.pageId * detail::EntityPageSize + reserveResult.offset)
            };
        } catch (const std::bad_optional_access& e) {
            throw std::runtime_error("getFreePage() returned non-free page (this should never happen)");
        }

    }

    bool World::despawnEntity(EntityDescriptor entityDescriptor) {
        auto& data = std::any_cast<detail::WorldData &>(worldData_);

        auto [pageNum, offset] = DecomposeEntityDescriptor(entityDescriptor);

        auto& page = data.entityPages_.at(pageNum);
        auto& entInterface = data.entTypeIdToInterface_.at(pageNum);

        if (page.isEntityPresent(offset)) {
            void* p = page.entityPtr(offset);

            auto preKillMessageTypeId = detail::GetMessageTypeId<PreKillMessage>();
            PreKillMessage preKillMessage {.descriptor = entityDescriptor};
            sendMessageImpl(page.entityTypeId, p, preKillMessageTypeId, &preKillMessage);

            entInterface.destroy(p);
            page.releaseEntity(offset);
            if (page.numActiveEntities == detail::EntityPageSize - 1) {
                data.entTypeIdToFreePages_.at(page.entityTypeId).insert(page.pageId);
            }
            return true;
        }
        return false;
    }


    void World::finalizeInit() {
        auto& data = std::any_cast<detail::WorldData&>(worldData_);

        for (int i=0; i<data.entTypeIdToInterface_.size(); i++) {
            if (not data.entTypeIdToInterface_.contains(i)) {
                continue;
            }
            auto& interface = data.entTypeIdToInterface_.at(i);
            for (int j=0; j<interface.sendMessage.size(); j++) {
                if (not interface.sendMessage.contains(j)) {
                    continue;
                }
                data.msgTypeToCompatibleEntTypes_[j].push_back(i);
            }
        }

        data.initFinalized = true;
    }

    void World::forEachEntityImpl(int entityTypeId, void* userdata, void (*onEntity)(void* userdata, void* entBegin, void* entEnd)) {
        auto& data = std::any_cast<detail::WorldData&>(worldData_);
        int entitySize = data.entTypeIdToInterface_.at(entityTypeId).entitySize;

        for (auto pageId: data.entTypeIdToPages_.at(entityTypeId)) {
            auto& page = data.entityPages_.at(pageId);
            for (auto [beg, end]: page.getActiveRanges()) {
                onEntity(userdata, page.entityPtr(beg), page.entityPtr(end));
            }
        }

        for (const auto& cInfo: data.entCompTypeIdToPages_.at(entityTypeId)) {
            auto& page = data.entityPages_.at(cInfo.pageId);
            for (auto [beg, end]: page.getActiveRanges()) {
                //TODO optimize this (use strided spans)
                for (int i = beg; i != end; ++i) {
                    void* pBeg = page.componentPtr(beg, cInfo.componentOffset);
                    void* pEnd = static_cast<char*>(pBeg) + entitySize;
                    onEntity(userdata, pBeg, pEnd);
                }
            }
        }

    }

    void World::registerMessageTypeImpl(const std::string& name, int messageTypeId) {
        auto& data = std::any_cast<detail::WorldData&>(worldData_);

        if (data.hmMessageTypeNameToId_.contains(name)) {
            throw std::runtime_error("Message type '" + name + "' already registered");
        }
        data.hmMessageTypeNameToId_[name] = messageTypeId;
        data.maxMsgTypeId = std::max(messageTypeId + 1, data.maxMsgTypeId);

        if (data.initFinalized) {
            throw std::runtime_error("Init has been finalized earlier. No new types may be registered at this point.");
        }
    }

    bool World::sendMessageImpl(int entTypeId, void* entity, int msgTypeId, void* msg) {
        auto& data = std::any_cast<detail::WorldData&>(worldData_);
        const auto& interface = data.entTypeIdToInterface_.at(entTypeId);
        if (not interface.sendMessage.contains(msgTypeId)) {
            return false;
        }
        auto sendMsgFn = interface.sendMessage.at(msgTypeId);

        sendMsgFn(msg, entity);

        return true;
    }

    bool World::broadcastMessageImpl(int entTypeId, int msgTypeId, void* msg) {
        auto& data = std::any_cast<detail::WorldData&>(worldData_);

        //TODO optimization - avoid allocation here
        std::vector<int> entTypes;
        entTypes.push_back(entTypeId);
        std::vector<int>& entTypesRef = entTypes;
        if (entTypeId == -1) {
            entTypesRef = data.msgTypeToCompatibleEntTypes_[msgTypeId];
        }
        bool success = false;

        for (int entType: entTypesRef) {
            const auto& interface = data.entTypeIdToInterface_.at(entTypeId);
            if (not interface.sendMessageToManyContiguous.contains(msgTypeId)) {
                continue;
            } else {
                success = true;
            }
            auto sendMsgFn = interface.sendMessageToManyContiguous.at(msgTypeId);

            struct Env {
                void(*sendMsgFn)(void*, void*, size_t);
                void* message;
                int entSize;
            } env = {
                .sendMsgFn = sendMsgFn,
                .message = msg,
                .entSize = interface.entitySize
            };

            forEachEntityImpl(entTypeId, &env, [](void* userdata, void* entityBegin, void* entityEnd) {
                Env& env = *static_cast<Env*>(userdata);
                ptrdiff_t numEntities = (intptr_t(entityEnd) - intptr_t(entityBegin)) / env.entSize;

                env.sendMsgFn(env.message, entityBegin, numEntities);
            });

        }

        return success;
    }

    bool World::postSpawnImpl(void* entity, int32_t entityTypeId) {
        auto postSpawnMsgTId = detail::GetMessageTypeId<PostSpawnMessage>();

        PostSpawnMessage msg {.descriptor = 0}; //TODO get actual descriptor here
        return sendMessageImpl(entityTypeId, entity, postSpawnMsgTId, &msg);
    }

    EntityVersionNumber World::getCurVersionNumOf(EntityID entId) {
        auto& data = std::any_cast<detail::WorldData&>(worldData_);
        return data.idToVersion_.at(entId);
    }

    void World::registerEntityTypeImpl(const EntityInterface& entityInterface, int32_t entTypeId, const std::string& name) {
        auto& data = std::any_cast<detail::WorldData &>(worldData_);

        if (data.initFinalized) {
            throw std::runtime_error("Init has been finalized earlier. No new types may be registered at this point.");
        }

        data.maxEntityTypeId = std::max(entTypeId+1, data.maxEntityTypeId);

        data.entTypeIdToInterface_[entTypeId] = entityInterface;
        data.entityTypeMap_[name] = entTypeId;
    }
} // namespace lpg
