#ifndef LPG_ENGINE_SRC_LPG_UTIL_SPAN_LIST_HPP_
#define LPG_ENGINE_SRC_LPG_UTIL_SPAN_LIST_HPP_

#include <cstddef>
#include <iterator>
#include <ranges>
#include <span>
#include <type_traits>
#include <variant>
#include <vector>

#include "StridedSpan.hpp"

namespace lpg {

    /*
     * A bidirectional range over objects which lie in runs of equal stride: a span where they are next to each
     * other, a StridedSpan where each is inside something larger. It owns the list of runs, not the objects.
     */
    template<typename T>
    class SpanList {
    public:
        using Segment = std::variant<std::span<T>, StridedSpan<T>>;

        class iterator {
        public:
            using iterator_concept = std::bidirectional_iterator_tag;
            using iterator_category = std::bidirectional_iterator_tag;
            using difference_type = std::ptrdiff_t;
            using value_type = std::remove_cv_t<T>;
            using pointer = T*;
            using reference = T&;

            iterator() = default;

            reference operator*() const { return *reinterpret_cast<pointer>(current_); }
            pointer operator->() const { return reinterpret_cast<pointer>(current_); }

            iterator& operator++() {
                current_ += stride_;
                if (current_ == end_) {
                    enter(segment_ + 1);
                }
                return *this;
            }
            iterator operator++(int) { iterator previous = *this; ++*this; return previous; }

            iterator& operator--() {
                if (current_ == begin_) {
                    enter(segment_ - 1);
                    current_ = end_;
                }
                current_ -= stride_;
                return *this;
            }
            iterator operator--(int) { iterator previous = *this; --*this; return previous; }

            friend bool operator==(const iterator& a, const iterator& b) { return a.current_ == b.current_; }

        private:
            friend class SpanList;

            iterator(const SpanList& list, size_t segment): list_(&list) {
                enter(segment);
            }

            /* At the first object of this segment, or at the end if there is no such segment. The bounds are
             * kept here, so that stepping does not have to look at the variant. */
            void enter(size_t segment) {
                segment_ = segment;
                if (segment >= list_->segments_.size()) {
                    begin_ = end_ = current_ = nullptr;
                    return;
                }
                const Run run = runOf(list_->segments_[segment]);
                stride_ = run.stride;
                begin_ = current_ = run.first;
                end_ = run.first + run.count * run.stride;
            }

            const SpanList* list_ = nullptr;
            size_t segment_ = 0;
            std::byte* current_ = nullptr;
            std::byte* begin_ = nullptr;
            std::byte* end_ = nullptr;
            size_t stride_ = 0;
        };

        [[nodiscard]] iterator begin() const { return {*this, 0}; }
        [[nodiscard]] iterator end() const { return {*this, segments_.size()}; }

        [[nodiscard]] size_t size() const { return size_; }
        [[nodiscard]] bool empty() const { return size_ == 0; }
        [[nodiscard]] std::span<const Segment> segments() const { return segments_; }

        /* Adds count objects, stride bytes apart. Extends the last segment if they continue it. */
        void append(T* first, size_t count, size_t stride) {
            if (count == 0) {
                return;
            }
            auto* bytes = reinterpret_cast<std::byte*>(first);
            size_ += count;
            if (not segments_.empty()) {
                const Run last = runOf(segments_.back());
                if (last.stride == stride && last.first + last.count * last.stride == bytes) {
                    segments_.back() = makeSegment(last.first, last.count + count, stride);
                    return;
                }
            }
            segments_.push_back(makeSegment(bytes, count, stride));
        }

    private:
        struct Run {
            std::byte* first;
            size_t count;
            size_t stride;
        };

        static Run runOf(const Segment& segment) {
            if (const auto* contiguous = std::get_if<std::span<T>>(&segment)) {
                return {reinterpret_cast<std::byte*>(contiguous->data()), contiguous->size(), sizeof(T)};
            }
            const auto& strided = *std::get_if<StridedSpan<T>>(&segment);
            return {strided.data(), strided.size(), strided.stride()};
        }

        static Segment makeSegment(std::byte* first, size_t count, size_t stride) {
            if (stride == sizeof(T)) {
                return std::span<T>(reinterpret_cast<T*>(first), count);
            }
            return StridedSpan<T>(first, count, stride);
        }

        std::vector<Segment> segments_;
        size_t size_ = 0;
    };

} // lpg

#endif //LPG_ENGINE_SRC_LPG_UTIL_SPAN_LIST_HPP_
