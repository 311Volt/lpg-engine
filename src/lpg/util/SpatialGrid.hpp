#ifndef LPG_ENGINE_SRC_LPG_UTIL_SPATIAL_GRID_HPP_
#define LPG_ENGINE_SRC_LPG_UTIL_SPATIAL_GRID_HPP_

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <unordered_map>
#include <utility>
#include <vector>

#include <alia/core/vec.hpp>

namespace lpg {

    /*
     * Points in space, bucketed into cubic cells which are only allocated while occupied.
     * Insertion, movement and removal take constant time. A radius query visits the cells its bounding box
     * touches, or all occupied cells if there are fewer of those.
     * Coordinates are clamped to +-MaxCell cells, and NaN ones are never found.
     */
    template<typename TKey>
    class SpatialGrid {
    public:

        explicit SpatialGrid(float cellSize): cellSize_(cellSize) {
            if (not (cellSize > 0) || not std::isfinite(cellSize)) {
                throw std::invalid_argument("The cell size of a spatial grid must be positive and finite");
            }
        }

        /* Inserts the key, or moves it if it is already present. */
        void set(const TKey& key, alia::vec3f position) {
            const Cell cell = cellOf(position);
            auto it = slots_.find(key);
            if (it != slots_.end()) {
                if (it->second.cell == cell) {
                    cells_.find(cell)->second[it->second.index].position = position;
                    return;
                }
                removeFromCell(it->second);
            } else {
                it = slots_.emplace(key, Slot{}).first;
            }
            auto& entries = cells_[cell];
            it->second = {cell, entries.size()};
            entries.push_back({key, position});
        }

        bool erase(const TKey& key) {
            auto it = slots_.find(key);
            if (it == slots_.end()) {
                return false;
            }
            removeFromCell(it->second);
            slots_.erase(it);
            return true;
        }

        [[nodiscard]] size_t size() const {
            return slots_.size();
        }

        /* Calls fn(key) for every key at most radius away from center, in no particular order.
         * fn must not modify the grid. */
        template<typename Fn>
        void forEachWithin(alia::vec3f center, float radius, Fn&& fn) const {
            if (not (radius >= 0)) {
                return;
            }
            const double radiusSquared = double(radius) * radius;
            auto visit = [&](const std::vector<Entry>& entries) {
                for (const Entry& entry: entries) {
                    const double dx = double(entry.position.x) - center.x;
                    const double dy = double(entry.position.y) - center.y;
                    const double dz = double(entry.position.z) - center.z;
                    if (dx * dx + dy * dy + dz * dz <= radiusSquared) {
                        fn(entry.key);
                    }
                }
            };

            const Cell low = cellOf({center.x - radius, center.y - radius, center.z - radius});
            const Cell high = cellOf({center.x + radius, center.y + radius, center.z + radius});
            const double cellsInBox = (double(high.x) - low.x + 1)
                * (double(high.y) - low.y + 1)
                * (double(high.z) - low.z + 1);

            if (cellsInBox >= double(cells_.size())) {
                for (const auto& [cell, entries]: cells_) {
                    visit(entries);
                }
                return;
            }
            for (int32_t x = low.x; x <= high.x; ++x) {
                for (int32_t y = low.y; y <= high.y; ++y) {
                    for (int32_t z = low.z; z <= high.z; ++z) {
                        if (auto it = cells_.find({x, y, z}); it != cells_.end()) {
                            visit(it->second);
                        }
                    }
                }
            }
        }

    private:
        static constexpr float MaxCell = 1'000'000'000.0f;

        struct Cell {
            int32_t x, y, z;
            bool operator==(const Cell&) const = default;
        };

        struct CellHash {
            size_t operator()(const Cell& cell) const {
                uint64_t hash = static_cast<uint32_t>(cell.x);
                hash = hash * 0x9E3779B97F4A7C15ull + static_cast<uint32_t>(cell.y);
                hash = hash * 0x9E3779B97F4A7C15ull + static_cast<uint32_t>(cell.z);
                return static_cast<size_t>(hash ^ (hash >> 32));
            }
        };

        struct Entry {
            TKey key;
            alia::vec3f position;
        };

        struct Slot {
            Cell cell;
            size_t index; // in the cell
        };

        [[nodiscard]] int32_t cellCoordinate(float value) const {
            const float cell = std::floor(value / cellSize_);
            if (std::isnan(cell)) {
                return 0;
            }
            return static_cast<int32_t>(std::clamp(cell, -MaxCell, MaxCell));
        }

        [[nodiscard]] Cell cellOf(alia::vec3f position) const {
            return {cellCoordinate(position.x), cellCoordinate(position.y), cellCoordinate(position.z)};
        }

        /* Fills the gap with the last entry of the cell. */
        void removeFromCell(const Slot& slot) {
            auto it = cells_.find(slot.cell);
            auto& entries = it->second;
            if (slot.index + 1 != entries.size()) {
                entries[slot.index] = std::move(entries.back());
                slots_.find(entries[slot.index].key)->second.index = slot.index;
            }
            entries.pop_back();
            if (entries.empty()) {
                cells_.erase(it);
            }
        }

        float cellSize_;
        std::unordered_map<Cell, std::vector<Entry>, CellHash> cells_;
        std::unordered_map<TKey, Slot> slots_;
    };

} // lpg

#endif //LPG_ENGINE_SRC_LPG_UTIL_SPATIAL_GRID_HPP_
