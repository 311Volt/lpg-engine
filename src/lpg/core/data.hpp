//
// Created by volt on 12/22/2024.
//

#ifndef LPG_ENGINE_DATA_HPP
#define LPG_ENGINE_DATA_HPP

#include <memory>
#include <string>
#include <string_view>
#include <variant>
#include <tuple>
#include <type_traits>
#include <utility>


#include <alia/core/vec.hpp>

#include "api.hpp"
#include "meta.hpp"


namespace lpg {
    namespace detail {
        template<typename... Args>
        struct DataUnitHelper {
            using DataUnitType = std::variant<Args...>;
            using PtrToDataUnitType = std::variant<Args*...>;
            /* for constants: a std::string of any length cannot be a static constexpr member */
            template<typename T>
            using Viewed = std::conditional_t<std::is_same_v<T, std::string>, std::string_view, T>;
            using ConstantType = std::variant<Viewed<Args>...>;
        };

        using DataUnitTypes = DataUnitHelper<
            bool,
            int8_t,
            int16_t,
            int32_t,
            int64_t,
            float,
            double,
            alia::vec2i,
            alia::vec3i,
            alia::vec4i,
            alia::vec2f,
            alia::vec3f,
            alia::vec4f,
            std::string
        >;
    }

    using DataUnit = typename detail::DataUnitTypes::DataUnitType;
    using PtrToDataUnit = typename detail::DataUnitTypes::PtrToDataUnitType;
    using ConstantDataUnit = typename detail::DataUnitTypes::ConstantType;

    [[nodiscard]] LPG_API std::string DataUnitToStr(const DataUnit& dataUnit);
    LPG_API std::string DataUnitToStr(PtrToDataUnit dataUnit);
     // DataUnit StrToDataUnit(const std::string_view data);



    inline namespace attr {

        struct IsComponent {};
        struct DoNotSerialize {};

        /*
         * For a data member called `position`, which is then a plain alia::vec3f instead of an lpg::Position.
         * It is still part of the transform, but changing it costs nothing and tells no one: there is no
         * ValueChangedMessage, and no queries by radius for the type. Nothing contained in the object may have
         * an lpg::Position, whose indexed world position would go stale when this one changes.
         */
        struct Unobserved {};

        struct MinValue {double val;};
        struct MaxValue {double val;};
        struct HelpText {std::string_view text;};
        struct DefaultValue {ConstantDataUnit value;};
        struct RValFlags {
            bool isCheat = false;
            bool replicate = false;
            bool archive = true;
        };
    }



    /* Queries over the metadata which lpg_codegen.py generates for annotated types (see meta.hpp). */
    namespace refl {

        namespace detail {
            template<typename T>
            inline constexpr const auto& fields = TypeMeta<std::remove_cvref_t<T>>::fields;

            template<typename TElement, typename TTuple>
            inline constexpr bool tuple_contains = false;

            template<typename TElement, typename... Ts>
            inline constexpr bool tuple_contains<TElement, std::tuple<Ts...>> = (std::is_same_v<TElement, Ts> || ...);
        } //namespace detail

        template<typename T>
        inline constexpr std::size_t num_data_members() {
            return std::tuple_size_v<std::remove_cvref_t<decltype(detail::fields<T>)>>;
        }

        template<typename T>
        inline constexpr std::string_view type_name() {
            return TypeMeta<std::remove_cvref_t<T>>::name;
        }

        template<int N, typename T>
        inline constexpr std::string_view member_name() {
            return std::get<N>(detail::fields<T>).name;
        }

        template<int N, typename T>
        inline constexpr decltype(auto) get(T&& value) noexcept {
            return (value.*std::get<N>(detail::fields<T>).pointer);
        }

        /* offsetof does not take member pointers, so this is measured on an object which is never constructed */
        template<int N, typename T>
        inline int member_offset() {
            union Storage {
                Storage() {}
                ~Storage() {}
                T object;
            } storage;
            return static_cast<int>(
                reinterpret_cast<const char*>(std::addressof(get<N>(storage.object)))
                - reinterpret_cast<const char*>(std::addressof(storage.object))
            );
        }

        template<int N, typename T>
        using member_type = std::remove_cvref_t<decltype(get<N>(std::declval<T&>()))>;

        template<int N, typename T>
        inline constexpr auto member_attr_list() {
            return std::get<N>(detail::fields<T>).attributes();
        }

        template<int N, typename T>
        inline constexpr bool has_attributes() {
            return std::tuple_size_v<decltype(member_attr_list<N, T>())> > 0;
        }

        template<typename A, int N, typename T>
        inline constexpr auto member_attr() {
            return std::get<A>(member_attr_list<N, T>());
        }

        template<typename A, int N, typename T>
        inline constexpr bool has_member_attr() {
            return detail::tuple_contains<A, decltype(member_attr_list<N, T>())>;
        }

        template<typename T, typename Fn>
        inline constexpr void for_each_decl(Fn&& fn) {
            [&]<std::size_t... I>(std::index_sequence<I...>) {
                (fn(std::integral_constant<int, static_cast<int>(I)>{}), ...);
            }(std::make_index_sequence<num_data_members<T>()>{});
        }

    } //namespace refl

} // lpg

#endif //LPG_ENGINE_DATA_HPP
