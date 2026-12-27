//
// Created by volt on 12/27/2026.
//


#ifndef LPG_ENGINE_SRC_LPG_UTIL_SMALLVECTOR_HPP_
#define LPG_ENGINE_SRC_LPG_UTIL_SMALLVECTOR_HPP_

#include <algorithm>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <memory>
#include <stdexcept>
#include <type_traits>
#include <utility>

namespace lpg {

    /*
     * The part of SmallVector which does not depend on the inline capacity. Functions which fill or modify a
     * vector take a SmallVectorImpl<T>&, so that callers are free to choose it.
     *
     * Elements are contiguous. They are in the inline storage until they no longer fit, then on the heap, where
     * they stay even if the vector shrinks again. Unlike std::vector, moving a vector whose elements are inline
     * moves each of them, so it does not keep pointers to them valid, and nor does swap().
     *
     * Arguments of push_back, emplace, insert, append of a forward range, resize and assign of a count may refer
     * to elements of the vector itself. Ranges given to insert of an input range and assign of a range may not.
     */
    template<typename T>
    class SmallVectorImpl {
    public:
        using value_type = T;
        using size_type = size_t;
        using difference_type = std::ptrdiff_t;
        using reference = T&;
        using const_reference = const T&;
        using pointer = T*;
        using const_pointer = const T*;
        using iterator = T*;
        using const_iterator = const T*;
        using reverse_iterator = std::reverse_iterator<iterator>;
        using const_reverse_iterator = std::reverse_iterator<const_iterator>;

        SmallVectorImpl(const SmallVectorImpl&) = delete;

        SmallVectorImpl& operator=(const SmallVectorImpl& other) {
            if (this != &other) {
                assign(other.begin(), other.end());
            }
            return *this;
        }

        /* Leaves the other vector empty. A heap buffer is taken over, after which the other one has no capacity
         * left, not even its inline one. */
        SmallVectorImpl& operator=(SmallVectorImpl&& other) {
            if (this == &other) {
                return *this;
            }
            clear();
            if (not other.isSmall()) {
                release();
                data_ = std::exchange(other.data_, other.inline_);
                size_ = std::exchange(other.size_, 0);
                capacity_ = std::exchange(other.capacity_, 0);
                return *this;
            }
            reserve(other.size());
            std::uninitialized_move(other.begin(), other.end(), data_);
            size_ = other.size_;
            other.clear();
            return *this;
        }

        SmallVectorImpl& operator=(std::initializer_list<T> values) {
            assign(values);
            return *this;
        }

        [[nodiscard]] auto data(this auto&& self) { return self.begin(); }
        [[nodiscard]] iterator begin() { return data_; }
        [[nodiscard]] const_iterator begin() const { return data_; }
        [[nodiscard]] iterator end() { return data_ + size_; }
        [[nodiscard]] const_iterator end() const { return data_ + size_; }
        [[nodiscard]] const_iterator cbegin() const { return begin(); }
        [[nodiscard]] const_iterator cend() const { return end(); }
        [[nodiscard]] reverse_iterator rbegin() { return reverse_iterator(end()); }
        [[nodiscard]] const_reverse_iterator rbegin() const { return const_reverse_iterator(end()); }
        [[nodiscard]] reverse_iterator rend() { return reverse_iterator(begin()); }
        [[nodiscard]] const_reverse_iterator rend() const { return const_reverse_iterator(begin()); }

        [[nodiscard]] size_type size() const { return size_; }
        [[nodiscard]] size_type capacity() const { return capacity_; }
        [[nodiscard]] bool empty() const { return size_ == 0; }
        [[nodiscard]] static size_type max_size() { return std::numeric_limits<uint32_t>::max(); }
        /* Whether the elements are in the inline storage. */
        [[nodiscard]] bool isSmall() const { return data_ == inline_; }

        [[nodiscard]] auto& operator[](this auto&& self, size_type index) { return self.begin()[index]; }
        [[nodiscard]] auto& front(this auto&& self) { return self.begin()[0]; }
        [[nodiscard]] auto& back(this auto&& self) { return self.end()[-1]; }

        [[nodiscard]] auto& at(this auto&& self, size_type index) {
            if (index >= self.size()) {
                throw std::out_of_range("SmallVector::at");
            }
            return self.begin()[index];
        }

        void reserve(size_type capacity) {
            if (capacity > capacity_) {
                growAndAppend(capacity, 0, [](T*) {});
            }
        }

        template<typename... TArgs>
        T& emplace_back(TArgs&&... args) {
            auto construct = [&](T* target) { std::construct_at(target, std::forward<TArgs>(args)...); };
            if (size_ < capacity_) {
                construct(data_ + size_);
                ++size_;
            } else {
                growAndAppend(grownCapacity(size() + 1), 1, construct);
            }
            return back();
        }

        void push_back(const T& value) { emplace_back(value); }
        void push_back(T&& value) { emplace_back(std::move(value)); }

        void pop_back() {
            --size_;
            std::destroy_at(data_ + size_);
        }

        [[nodiscard]] T pop_back_val() {
            T result = std::move(back());
            pop_back();
            return result;
        }

        template<std::input_iterator TIterator>
        void append(TIterator first, TIterator last) {
            if constexpr (std::forward_iterator<TIterator>) {
                appendConstructed(
                    static_cast<size_type>(std::distance(first, last)),
                    [&](T* target) { std::uninitialized_copy(first, last, target); }
                );
            } else {
                for (; first != last; ++first) {
                    emplace_back(*first);
                }
            }
        }

        void append(size_type count, const T& value) {
            appendConstructed(count, [&](T* target) { std::uninitialized_fill_n(target, count, value); });
        }

        void append(std::initializer_list<T> values) { append(values.begin(), values.end()); }

        template<std::input_iterator TIterator>
        void assign(TIterator first, TIterator last) {
            clear();
            append(first, last);
        }

        void assign(size_type count, const T& value) {
            const T copy = value;
            clear();
            append(count, copy);
        }

        void assign(std::initializer_list<T> values) { assign(values.begin(), values.end()); }

        /* Destroys the elements from this size on. */
        void truncate(size_type size) {
            if (size < size_) {
                std::destroy(begin() + size, end());
                size_ = static_cast<uint32_t>(size);
            }
        }

        void clear() { truncate(0); }

        /* New elements are value-initialized. */
        void resize(size_type size) {
            if (size <= size_) {
                truncate(size);
                return;
            }
            const size_type count = size - size_;
            appendConstructed(count, [&](T* target) { std::uninitialized_value_construct_n(target, count); });
        }

        void resize(size_type size, const T& value) {
            if (size <= size_) {
                truncate(size);
            } else {
                append(size - size_, value);
            }
        }

        template<typename... TArgs>
        iterator emplace(const_iterator position, TArgs&&... args) {
            const auto index = position - cbegin();
            emplace_back(std::forward<TArgs>(args)...);
            std::rotate(begin() + index, end() - 1, end());
            return begin() + index;
        }

        iterator insert(const_iterator position, const T& value) { return emplace(position, value); }
        iterator insert(const_iterator position, T&& value) { return emplace(position, std::move(value)); }

        iterator insert(const_iterator position, size_type count, const T& value) {
            const auto index = position - cbegin();
            const auto oldSize = size();
            append(count, value);
            std::rotate(begin() + index, begin() + oldSize, end());
            return begin() + index;
        }

        template<std::input_iterator TIterator>
        iterator insert(const_iterator position, TIterator first, TIterator last) {
            const auto index = position - cbegin();
            const auto oldSize = size();
            append(first, last);
            std::rotate(begin() + index, begin() + oldSize, end());
            return begin() + index;
        }

        iterator insert(const_iterator position, std::initializer_list<T> values) {
            return insert(position, values.begin(), values.end());
        }

        iterator erase(const_iterator position) { return erase(position, position + 1); }

        iterator erase(const_iterator first, const_iterator last) {
            const iterator target = begin() + (first - cbegin());
            if (first != last) {
                const iterator newEnd = std::move(begin() + (last - cbegin()), end(), target);
                truncate(static_cast<size_type>(newEnd - begin()));
            }
            return target;
        }

        void swap(SmallVectorImpl& other) {
            if (this == &other) {
                return;
            }
            if (not isSmall() && not other.isSmall()) {
                std::swap(data_, other.data_);
                std::swap(size_, other.size_);
                std::swap(capacity_, other.capacity_);
                return;
            }
            reserve(other.size());
            other.reserve(size());
            const size_type common = std::min(size(), other.size());
            std::swap_ranges(begin(), begin() + common, other.begin());
            auto& longer = size() > common ? *this : other;
            auto& shorter = size() > common ? other : *this;
            shorter.append(std::make_move_iterator(longer.begin() + common), std::make_move_iterator(longer.end()));
            longer.truncate(common);
        }

        friend void swap(SmallVectorImpl& a, SmallVectorImpl& b) { a.swap(b); }

        /* As std::erase and std::erase_if, returning the number of elements removed. */
        friend size_type erase(SmallVectorImpl& vector, const auto& value) {
            return erase_if(vector, [&](const T& element) { return element == value; });
        }

        friend size_type erase_if(SmallVectorImpl& vector, auto predicate) {
            const iterator newEnd = std::remove_if(vector.begin(), vector.end(), predicate);
            const auto count = static_cast<size_type>(vector.end() - newEnd);
            vector.truncate(vector.size() - count);
            return count;
        }

        friend bool operator==(const SmallVectorImpl& a, const SmallVectorImpl& b) {
            return std::equal(a.begin(), a.end(), b.begin(), b.end());
        }

        friend auto operator<=>(const SmallVectorImpl& a, const SmallVectorImpl& b)
            requires std::three_way_comparable<T>
        {
            return std::lexicographical_compare_three_way(a.begin(), a.end(), b.begin(), b.end());
        }

    protected:
        SmallVectorImpl(T* inlineStorage, size_type inlineCapacity):
            data_(inlineStorage),
            inline_(inlineStorage),
            capacity_(static_cast<uint32_t>(inlineCapacity)) {}

        /* The elements are destroyed by ~SmallVector, while the inline storage is still alive. */
        ~SmallVectorImpl() { release(); }

    private:
        [[nodiscard]] size_type grownCapacity(size_type required) const {
            return std::min(std::max(required, size_type{capacity_} * 2 + 1), std::max(required, max_size()));
        }

        /* The constructor function fills count elements from the address it is given, and leaves none behind if
         * it throws. */
        void appendConstructed(size_type count, auto&& construct) {
            if (count <= size_type{capacity_} - size_) {
                construct(data_ + size_);
                size_ += static_cast<uint32_t>(count);
            } else {
                growAndAppend(grownCapacity(size() + count), count, construct);
            }
        }

        /* Constructs the new elements before the old ones are moved, so that they may be made from those. */
        void growAndAppend(size_type capacity, size_type count, auto&& construct) {
            if (capacity > max_size()) {
                throw std::length_error("SmallVector is too large");
            }
            std::allocator<T> allocator;
            T* const storage = allocator.allocate(capacity);
            try {
                construct(storage + size_);
                try {
                    if constexpr (std::is_nothrow_move_constructible_v<T> || not std::is_copy_constructible_v<T>) {
                        std::uninitialized_move(begin(), end(), storage);
                    } else {
                        std::uninitialized_copy(begin(), end(), storage);
                    }
                } catch (...) {
                    std::destroy_n(storage + size_, count);
                    throw;
                }
            } catch (...) {
                allocator.deallocate(storage, capacity);
                throw;
            }
            std::destroy(begin(), end());
            release();
            data_ = storage;
            capacity_ = static_cast<uint32_t>(capacity);
            size_ += static_cast<uint32_t>(count);
        }

        /* Frees the heap buffer, if there is one. */
        void release() {
            if (not isSmall()) {
                std::allocator<T>{}.deallocate(data_, capacity_);
            }
        }

        T* data_;
        T* inline_;
        uint32_t size_ = 0;
        uint32_t capacity_;
    };

    namespace detail {
        template<typename T, size_t N>
        struct SmallVectorStorage {
            alignas(T) std::byte bytes[N * sizeof(T)];
        };

        template<typename T>
        struct alignas(T) SmallVectorStorage<T, 0> {};

        /* As many as keep the whole vector within 64 bytes, but at least one. */
        template<typename T>
        inline constexpr size_t DefaultInlineCapacity =
            std::max<size_t>(1, (64 - sizeof(SmallVectorImpl<std::byte>)) / sizeof(T));
    }

    /* A std::vector which holds up to N elements without allocating, as llvm::SmallVector. */
    template<typename T, size_t N = detail::DefaultInlineCapacity<T>>
    class SmallVector: public SmallVectorImpl<T> {
        using Base = SmallVectorImpl<T>;

    public:
        /* Only the address of the storage is taken before it is constructed. */
        SmallVector(): Base(reinterpret_cast<T*>(&storage_), N) {}

        ~SmallVector() { this->clear(); }

        /* These delegate, so that the elements are destroyed if one of them throws. */
        explicit SmallVector(size_t count): SmallVector() { this->resize(count); }
        SmallVector(size_t count, const T& value): SmallVector() { this->append(count, value); }

        template<std::input_iterator TIterator>
        SmallVector(TIterator first, TIterator last): SmallVector() {
            this->append(first, last);
        }

        SmallVector(std::initializer_list<T> values): SmallVector() { this->append(values); }

        SmallVector(const SmallVector& other): SmallVector() { this->append(other.begin(), other.end()); }

        SmallVector(SmallVector&& other) noexcept(std::is_nothrow_move_constructible_v<T>): SmallVector() {
            Base::operator=(std::move(other));
        }

        SmallVector(Base&& other): SmallVector() { Base::operator=(std::move(other)); }

        SmallVector& operator=(const SmallVector& other) {
            Base::operator=(other);
            return *this;
        }

        SmallVector& operator=(SmallVector&& other) noexcept(std::is_nothrow_move_constructible_v<T>) {
            Base::operator=(std::move(other));
            return *this;
        }

        using Base::operator=;

    private:
        detail::SmallVectorStorage<T, N> storage_;
    };

} // lpg

#endif //LPG_ENGINE_SRC_LPG_UTIL_SMALLVECTOR_HPP_
