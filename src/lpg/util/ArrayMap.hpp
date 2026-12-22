//
// Created by volt on 2025-02-04.
//


#ifndef LPG_ENGINE_SRC_LPG_UTIL_ARRAYMAP_HPP_
#define LPG_ENGINE_SRC_LPG_UTIL_ARRAYMAP_HPP_

#include <optional>
#include <concepts>
#include <vector>

namespace lpg {

    /**
     * @class ArrayMap
     * @brief A dynamic array-based map that uses integral keys for fast access.
     * 
     * ArrayMap is a template class that stores values indexed by integral keys.
     * It internally manages a dynamically resized vector of optionals, allowing
     * sparse storage of values while maintaining O(1) access time.
     * 
     * @tparam TKey An integral type used as the key (must satisfy std::integral concept)
     * @tparam TValue The type of values stored in the map
     */
    template<std::integral TKey, typename TValue>
    class ArrayMap {
    public:

        using key_type = TKey;
        using mapped_type = TValue;

        /**
         * @brief Default constructor.
         * 
         * Constructs an empty ArrayMap with no allocated storage.
         */
        ArrayMap() = default;

        /**
         * @brief Accesses or creates an element at the specified key.
         * 
         * If the key does not exist, the storage is automatically resized and
         * a default-constructed value is inserted at that key.
         * 
         * @param key The key to access
         * @return A reference to the value at the specified key
         */
        decltype(auto) operator[](TKey key) {

            resizeFor(key);
            if (not storage_[key].has_value()) {
                storage_[key].emplace();
            }
            return *storage_[key];
        }

        /**
         * @brief Bounded access to an element.
         * 
         * Attempts to access the element at the specified key with bounds checking.
         * The underlying vector must have the key in bounds.
         * 
         * @param key The key to access
         * @return A reference to the value at the specified key
         * @throws std::out_of_range if the key is out of bounds
         * 
         * @note This method requires bounds checking at the vector level but
         *       does not check if the optional actually contains a value.
         *       Calling this on a non-existing key will throw.
         */
        decltype(auto) at(this auto&& self, key_type key) {
            return self.storage_.at(key).value();
        }

        /**
         * @brief Unbounded direct access to an element.
         * 
         * Accesses the element at the specified key without any bounds checking.
         * The caller must ensure the key is valid and within the allocated storage.
         * 
         * @param key The key to access (must be < size())
         * @return A reference to the value at the specified key
         * 
         * @warning This method does not perform bounds checking. Undefined behavior
         *          occurs if the key is out of bounds.
         */
        decltype(auto) at_unchecked(this auto&& self, key_type key) {
            return *self.storage_[key];
        }

        /**
         * @brief Removes the element at the specified key.
         * 
         * Erases the value stored at the given key, resetting the optional.
         * If the key is the last element in the map, the storage is automatically
         * shrunk to fit to remove trailing empty slots.
         * 
         * @param key The key to erase
         * @return True if an element existed and was erased, false if the key did not exist
         */
        bool erase(key_type key) {
            if (contains(key)) {
                at_unchecked(key).reset();
                if (key == size()-1) {
                    shrink_to_fit();
                }
                return true;
            }
            return false;
        }

        /**
         * @brief Checks if an element exists at the specified key.
         * 
         * Tests whether a value has been stored at the given key.
         * Returns false for out-of-bounds keys or if the optional at that key is empty.
         * 
         * @param key The key to check
         * @return True if a value exists at the key, false otherwise
         */
        bool contains(key_type key) const {
            if (key < 0 || key >= size()) {
                return false;
            }
            return storage_[key].has_value();
        }

        /**
         * @brief Returns the current size of the underlying storage.
         * 
         * The returned size is the highest valid index plus one. This may include
         * entries that do not contain values (empty optionals).
         * 
         * @return The size of the storage vector
         */
        key_type size() const {
            return static_cast<key_type>(storage_.size());
        }

        /**
         * @brief Returns a pointer to the underlying storage.
         * 
         * Provides direct access to the internal vector of optionals.
         * 
         * @return A pointer to the storage vector data
         */
        decltype(auto) data(this auto&& self) {
            return self.storage_.data();
        }

        /**
         * @brief Shrinks the storage to fit the highest populated index.
         * 
         * Removes all trailing empty slots by resizing the storage to
         * (lastPresentIndex + 1). If the map is empty, storage is resized to 1.
         * 
         * @note This operation is O(n) as it must scan backward to find the
         *       last populated index.
         */
        void shrink_to_fit() {
            storage_.resize(lastPresentIndex() + 1);
        }


        //TODO maybe add an iterator in the future
        //TODO at least provide a keys() range to replace the "if not contains, continue" pattern

    private:

        void resizeFor(key_type key) {
            if (storage_.size() <= key) {
                storage_.resize(key + 1);
            }
        }

        size_t lastPresentIndex() const {
            for (ssize_t i = size() - 1; i >= 0; i--) {
                if (contains(i)) {
                    return i;
                }
            }
            return 0;
        }

        std::vector<std::optional<TValue>> storage_;

    };


}

#endif //LPG_ENGINE_SRC_LPG_UTIL_ARRAYMAP_HPP_
