#ifndef LPG_ENGINE_OBSERVABLE_HPP
#define LPG_ENGINE_OBSERVABLE_HPP

#include <concepts>
#include <utility>

namespace lpg {

    class World;

    namespace detail {

        class ObservableBase;

        /* What an Observable has to know about where it lives. The World keeps one for each Observable
         * member in each page of entities, so that an instance only needs a pointer. */
        struct ObservationSite {
            void (*changed)(const ObservationSite& site, ObservableBase& observable);
        };

        /* The connection of an Observable to the World it lives in, which only that World sets up.
         * It belongs to the object's address, so copying and moving leave it alone. */
        class ObservableBase {
        protected:
            ObservableBase() = default;
            ObservableBase(const ObservableBase&) {}
            ObservableBase& operator=(const ObservableBase&) { return *this; }
            ~ObservableBase() = default;

            void notify() {
                if (site_) {
                    site_->changed(*site_, *this);
                }
            }

        private:
            friend class ::lpg::World;

            const ObservationSite* site_ = nullptr;
        };

    } // namespace detail


    /*
     * A value which tells the World when it changes. It is only reachable through const references, so every
     * change goes through assignment, +=, -= or modify(). Setting an equal value does nothing.
     *
     * The World watches the Observables which are data members of an entity or component, from just after it
     * is constructed until it is destroyed. On a change, the object which has the member receives a
     * ValueChangedMessage before the assignment returns. Elsewhere this is a plain value.
     */
    template<std::equality_comparable T>
    class Observable: public detail::ObservableBase {
    public:
        using ValueType = T;

        Observable() = default;
        Observable(T value): value_(std::move(value)) {}
        Observable(const Observable& other): value_(other.value_) {}
        Observable(Observable&& other): value_(std::move(other.value_)) {}

        Observable& operator=(T value) {
            if (not (value_ == value)) {
                value_ = std::move(value);
                notify();
            }
            return *this;
        }
        Observable& operator=(const Observable& other) { return *this = T(other.value_); }
        /* leaves the source as it was: moving out of it would be a change it does not report */
        Observable& operator=(Observable&& other) { return *this = T(other.value_); }

        [[nodiscard]] const T& get() const { return value_; }
        operator const T&() const { return value_; }
        const T* operator->() const { return &value_; }

        /* Changes a copy of the value with fn(T&), then assigns it. */
        template<std::invocable<T&> Fn>
        Observable& modify(Fn&& fn) {
            T value = value_;
            std::forward<Fn>(fn)(value);
            return *this = std::move(value);
        }

        Observable& operator+=(const T& delta) {
            return modify([&](T& value) { value += delta; });
        }
        Observable& operator-=(const T& delta) {
            return modify([&](T& value) { value -= delta; });
        }

    private:
        T value_{};
    };

} // lpg

#endif //LPG_ENGINE_OBSERVABLE_HPP
