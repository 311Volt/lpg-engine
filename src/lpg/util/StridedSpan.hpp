//
// Created by volt on 2025-01-14.
//




#ifndef LPG_ENGINE_SRC_LPG_UTIL_STRIDED_SPAN_HPP_
#define LPG_ENGINE_SRC_LPG_UTIL_STRIDED_SPAN_HPP_

#include <cstddef>
#include <iterator>
#include <memory>
#include <type_traits>

namespace lpg {

    template<typename T>
    class StridedSpan;

    class TypeErasedStridedSpan {
    public:
        TypeErasedStridedSpan(std::byte *data, size_t numElements, size_t stride)
            : data_(data),
              numElements_(numElements),
              stride_(stride) {
        }

        auto* nth_element(this auto&& self, size_t n) {
            return self.data_ + n * self.stride_;
        }

        size_t numElements() const {
            return numElements_;
        }

        size_t stride() const {
            return stride_;
        }

        template<typename T>
        auto interpretAs() const;

    private:
        std::byte* data_;
        size_t numElements_, stride_;
    };



    template<typename T>
    class StridedSpan {
    public:

        StridedSpan(std::byte *data, size_t numElements, size_t stride)
            : underlying_(data, numElements, stride)
        {}

        explicit StridedSpan(const TypeErasedStridedSpan& underlying) : underlying_(underlying) {

        }

        auto&& operator[](this auto&& self, size_t index) {
            return *reinterpret_cast<T*>(self.underlying_.nth_element(index));
        }

        struct iterator {
            StridedSpan* sspan_ = nullptr;
            size_t index_ = 0;

            using iterator_category = std::random_access_iterator_tag;
            using difference_type = std::ptrdiff_t;
            using value_type = std::remove_cv_t<T>;
            using pointer = T*;
            using reference = T&;


            reference operator*() const {
                return *reinterpret_cast<pointer>(sspan_->underlying_.nth_element(index_));
            }
            pointer operator->() const {return std::addressof(**this);}
            reference operator[](difference_type n) const {return *(*this + n);}

            iterator& operator++() {++index_; return *this;}
            iterator operator++(int) {iterator previous = *this; ++index_; return previous;}
            iterator& operator--() {--index_; return *this;}
            iterator operator--(int) {iterator previous = *this; --index_; return previous;}

            iterator& operator+=(difference_type n) {index_ += n; return *this;}
            iterator& operator-=(difference_type n) {index_ -= n; return *this;}
            iterator operator+(difference_type n) const {iterator result = *this; return result += n;}
            iterator operator-(difference_type n) const {iterator result = *this; return result -= n;}
            friend iterator operator+(difference_type n, const iterator& it) {return it + n;}
            difference_type operator-(const iterator& other) const {
                return static_cast<difference_type>(index_) - static_cast<difference_type>(other.index_);
            }

            friend auto operator<=>(const iterator &, const iterator &) = default;
        };

        iterator begin() {
            return {.sspan_ = this, .index_ = 0};
        }
        iterator end() {
            return {.sspan_ = this, .index_ = size()};
        }
        size_t size() const {
            return underlying_.numElements();
        }
        size_t stride() const {
            return underlying_.stride();
        }
        /* of the first element */
        std::byte* data() const {
            return const_cast<std::byte*>(underlying_.nth_element(0));
        }

    private:
        TypeErasedStridedSpan underlying_;
    };

    template<typename T>
    auto TypeErasedStridedSpan::interpretAs() const {
        return StridedSpan<T>{*this};
    }



}

#endif //LPG_ENGINE_SRC_LPG_UTIL_STRIDED_SPAN_HPP_
