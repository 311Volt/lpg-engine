//
// Created by volt on 12/22/2024.
//

#ifndef LPG_ENGINE_DATA_HPP
#define LPG_ENGINE_DATA_HPP

#include <reflect>
#include <memory>
#include <string>
#include <variant>
#include <tuple>
#include <type_traits>
#include <utility>


#include <alia/core/vec.hpp>

#include "api.hpp"


#ifdef _MSC_VER
//TODO do i want to even give a fuck about msvc?
#define LPG_NO_UNIQUE_ADDRESS [[msvc::no_unique_address]]
#else
#define LPG_NO_UNIQUE_ADDRESS [[no_unique_address]]
#endif

#define LPG_EXPAND(x) x

#define LPG_CONCAT_HELPER(x, y) x ## y
#define LPG_CONCAT(x, y) LPG_CONCAT_HELPER(x, y)


namespace lpg {
    namespace detail {
        template<typename... Args>
        struct DataUnitHelper {
            using DataUnitType = std::variant<Args...>;
            using PtrToDataUnitType = std::variant<Args*...>;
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

    [[nodiscard]] LPG_API std::string DataUnitToStr(const DataUnit& dataUnit);
    LPG_API std::string DataUnitToStr(PtrToDataUnit dataUnit);
     // DataUnit StrToDataUnit(const std::string_view data);



    inline namespace attr {

        struct IsComponent {};
        struct DoNotSerialize {};

        struct MinValue {double val;};
        struct MaxValue {double val;};
        struct HelpText {std::string text;};
        struct DefaultValue {DataUnit value;};
        struct RValFlags {
            bool isCheat = false;
            bool replicate = false;
            bool archive = true;
        };
    }



    namespace refl {

        namespace base_refl = reflect::v1_2_4;

        /*
         * So basically, since we can reflect on data members of aggregates, we also want to be able to annotate them
         * with some sort of compile-time metadata:
         *
         * struct Test {
         *     LPG_ATTR(MinValue{0}, MaxValue{100})
         *     int a;
         * };
         *
         * LPG Engine does this by actually inserting an additional data member inside of the expansion of LPG_ATTR.
         * It is an empty struct with [[no_unique_address]] and does not take any additional space.
         * The attribute is always applied to the data member that immediately follows the attribute.
         *
         * Since we have more data members than it appears, we need an additional layer on top of qlibs/reflect
         * to map apparent member indices to real member indices, which is what the code below does.
         *
         * This approach also **breaks structured bindings** for obvious reasons.
         * We could potentially provide our own get() function that is constrained to types that have attributes,
         * which would solve the problem -- TODO try it once this incompatibility becomes an issue
         */

        template<auto TPValue>
        struct TypeTag {
            using LPGEngineTypeTag = void;
            static constexpr auto Value = TPValue;
        };

        template<auto... TPValues>
        struct AttributeList {
            using LPGEngineAttributeTag = void;
            static constexpr auto Values = std::tuple{TPValues...};
        };
#define LPG_ATTR(...) LPG_EXPAND(LPG_NO_UNIQUE_ADDRESS) ::lpg::refl::AttributeList<__VA_ARGS__> LPG_CONCAT(lpg____attr_, __COUNTER__) = {};


        namespace detail {

            template<int N, typename T>
            inline constexpr bool is_member_attr_list() {
                return requires{typename base_refl::member_type<N, T>::LPGEngineAttributeTag;};
            }

            template<int N, typename T>
            inline constexpr bool is_member_type_tag() {
                return requires{typename base_refl::member_type<N, T>::LPGEngineTypeTag;};
            }

            template<int N, typename T>
            inline constexpr bool is_member_data() {
                return not (is_member_attr_list<N, T>() || is_member_type_tag<N, T>());
            }

            template<int N, typename T>
            inline constexpr bool is_member_metadata() {
                return not is_member_data<N, T>();
            }

            template<int N, typename T>
            using real_member_type = std::remove_cvref_t<decltype(reflect::get<N, T>(std::declval<T>()))>;

            template<int N, typename T>
            inline constexpr int num_metadata_members_until() {
                if constexpr (N < 0) {
                    return 0;
                } else {
                    return is_member_metadata<N, T>() + num_metadata_members_until<N-1, T>();
                }
            }

            template<typename T>
            inline constexpr auto num_non_attr_members() {
                return reflect::size<T>() - num_metadata_members_until<reflect::size<T>() - 1, T>();
            }

            template<int N, typename T>
            inline constexpr int idx_real_to_reduced() {
                return N - num_metadata_members_until<N, T>();
            }

            template<int N, typename T, int X>
                requires (X >= 0)
            inline constexpr int idx_reduced_to_real_impl() {
                if constexpr (is_member_data<X, T>() && idx_real_to_reduced<X, T>() == N) {
                    return X;
                } else {
                    return idx_reduced_to_real_impl<N, T, X-1>();
                }
            }

            template<int N, typename T>
                requires (N < num_non_attr_members<T>())
            inline constexpr int idx_reduced_to_real() {
                return idx_reduced_to_real_impl<N, T, reflect::size<T>()-1>();
            }

            template<typename T, int X>
            inline constexpr decltype(auto) all_type_tags_impl(auto&& tpl) {
                if constexpr (X >= reflect::size<T>()) {
                    return std::tuple{std::forward<decltype(tpl)>(tpl)};
                }
                else if constexpr(detail::is_member_type_tag<X, T>()) {
                    return std::tuple_cat(tpl, std::tuple{reflect::member_type<X, T>::Value}, all_type_tags_impl<T, X+1>(std::tuple{}));
                } else {
                    return std::tuple_cat(tpl, all_type_tags_impl<T, X+1>(std::tuple{}));
                }
            }

            /* reflect cannot take apart aggregates with more members than this */
            inline constexpr std::size_t MaxReflectedMembers = 64;

            struct AnyValue {
                template<typename T>
                operator T() const noexcept;
            };

            template<typename T, std::size_t... I>
            inline constexpr bool accepts_values(std::index_sequence<I...>) {
                return requires { T{(void(I), AnyValue{})...}; };
            }

            template<typename T, std::size_t... Before, std::size_t... After>
            inline constexpr bool accepts_braced_value(std::index_sequence<Before...>, std::index_sequence<After...>) {
                return requires { T{(void(Before), AnyValue{})..., {AnyValue{}}, (void(After), AnyValue{})...}; };
            }

            /*
             * N values fill T, and putting braces around the I-th one changes nothing for an ordinary member.
             * A raw array takes the braces as its whole initializer, leaving too many values after them.
             */
            template<typename T, std::size_t I, std::size_t N>
            inline constexpr bool raw_array_starts_at() {
                return accepts_braced_value<T>(std::make_index_sequence<I>{}, std::make_index_sequence<0>{})
                    && not accepts_braced_value<T>(std::make_index_sequence<I>{}, std::make_index_sequence<N - I - 1>{});
            }

        } //namespace detail

        /*
         * Raw array members break member reflection, which counts every element as a separate member.
         * Also true for aggregates too large to reflect, which includes those holding large arrays.
         * Cannot see into non-aggregates, and misses arrays of length 1 (which reflect correctly).
         */
        template<typename T>
        inline constexpr bool has_raw_array_member() {
            if constexpr(not std::is_aggregate_v<T>) {
                return false;
            } else if constexpr(detail::accepts_values<T>(
                    std::make_index_sequence<detail::MaxReflectedMembers + 1>{})) {
                return true;
            } else {
                return []<std::size_t... I>(std::index_sequence<I...>) {
                    return (detail::raw_array_starts_at<T, I, sizeof...(I)>() || ...);
                }(std::make_index_sequence<reflect::size<T>()>{});
            }
        }

        template<typename T>
        inline constexpr auto num_data_members() {
            return detail::num_non_attr_members<T>();
        }

        template<typename T>
        inline constexpr auto type_name() {
            return base_refl::type_name<T>();
        }

        template<typename T>
        inline constexpr auto enum_name() {
            return base_refl::enum_name<T>();
        }

        template<typename T>
        inline constexpr auto enum_name(T&&) {
            return enum_name<T>();
        }

        template<int N, typename T>
        inline constexpr auto member_name() {
            return base_refl::member_name<detail::idx_reduced_to_real<N, T>(), T>();
        }

        template<int N, typename T>
        inline constexpr auto member_name(T&&) {
            return member_name<N, T>();
        }


        template<int N, typename T>
        inline constexpr decltype(auto) get(T&& value) noexcept {
            return base_refl::get<detail::idx_reduced_to_real<N, std::remove_cvref_t<T>>()>(value);
        }

        /* Taken from the member's address: reflect::offset_of gets it wrong for types with empty members. */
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
        using member_type = std::remove_cvref_t<decltype(get<N>(std::declval<T>()))>;

        template<int N, typename T>
        inline constexpr bool has_attributes() {
            static constexpr int real_idx = detail::idx_reduced_to_real<N, T>();
            if constexpr (real_idx == 0) {
                return false;
            } else {
                return detail::is_member_attr_list<real_idx - 1, T>();
            }
        }

        template<int N, typename T>
            requires (has_attributes<N, T>())
        inline constexpr auto member_attr_list() {
            static constexpr int real_idx = detail::idx_reduced_to_real<N, T>();
            return detail::real_member_type<real_idx-1, T>::Values;
        }

        template<typename A, int N, typename T>
        inline constexpr auto member_attr() {
            return std::get<A>(member_attr_list<N, T>());
        }

        template<typename A, int N, typename T>
        inline constexpr bool has_member_attr() {
            return requires {std::get<A>(member_attr_list<N, T>());};
        }


        template<typename T, typename Fn>
        inline constexpr void for_each_decl(Fn&& fn) {
            reflect::for_each<T>([&](auto I) {
                if constexpr (detail::is_member_data<I, T>()) {
                    std::integral_constant<int, detail::idx_real_to_reduced<I, T>()> I1;
                    fn(I1);
                }
            });
        }

        template<typename T>
        inline constexpr auto all_type_tags() {
            return detail::all_type_tags_impl<T, 0>(std::tuple{});
        }



    } //namespace refl

} // lpg

#endif //LPG_ENGINE_DATA_HPP
