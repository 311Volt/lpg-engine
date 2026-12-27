#ifndef LPG_ENGINE_META_HPP
#define LPG_ENGINE_META_HPP

/*
 * Annotations read by tools/codegen/lpg_codegen.py, and the types its output is made of.
 *
 *     struct LPG_ENTITY Player {
 *         LPG_ATTRS() = {MinValue{0}, MaxValue{100}};
 *         int health;
 *
 *         LPG_ATTR() = IsComponent{};
 *         Inventory inventory;
 *
 *         void msg(HitMessage hit);        // every method called msg is a message handler
 *     };
 *
 * The generator writes a TypeMeta specialization for each annotated type in <header>.gen.hpp.
 * A header never includes generated code; whoever needs the metadata includes the .gen.hpp.
 */

#include <string_view>
#include <tuple>
#include <stddef.h>
#include <type_traits>

/* Only the generator's parser, which is clang, has to see these. */
#ifdef __clang__
    #define LPG_ANNOTATE(...) [[clang::annotate(__VA_ARGS__)]]
#else
    #define LPG_ANNOTATE(...)
#endif

#define LPG_CONCAT_HELPER(x, y) x##y
#define LPG_CONCAT(x, y) LPG_CONCAT_HELPER(x, y)

#define LPG_ENTITY LPG_ANNOTATE("lpg.entity")
#define LPG_MESSAGE LPG_ANNOTATE("lpg.message")
/* for aggregates which are neither, eg. a group of config values */
#define LPG_REFLECT LPG_ANNOTATE("lpg.reflect")

/*
 * One attribute, or several, of the data member which directly follows.
 *
 * Each declares an ordinary static member, so that compilers and IDEs see the expressions as code: completion
 * works, errors are reported where they are written, and other members of the class can be named. The member
 * is named after the line, which is how generated code refers to it, so two of them cannot share a line.
 */
#define LPG_ATTR() \
    LPG_ANNOTATE("lpg.attr") static constexpr auto LPG_CONCAT(lpg_attr_, __LINE__)
#define LPG_ATTRS() \
    LPG_ANNOTATE("lpg.attrs") static constexpr std::tuple LPG_CONCAT(lpg_attrs_, __LINE__)

namespace lpg {

    template<typename... Ts>
    struct TypeList {};

    template<typename TClass, typename TMember, typename TAttributes>
    struct Field {
        std::string_view name;
        TMember TClass::* pointer;
        TAttributes (*attributes)();
    };

    template<typename TClass, typename TMember, typename TAttributes>
    Field(std::string_view, TMember TClass::*, TAttributes (*)()) -> Field<TClass, TMember, TAttributes>;

    inline constexpr std::tuple<> noAttributes() {
        return {};
    }

    namespace detail {
        struct NameBuffer {
            char data[128] {};
            size_t size = 0;

            constexpr void append(char c) {
                data[size++] = c; // too long a name is a compile error
            }
        };

        /* The name of a specialization, which has to tell it apart in the registries: eg. "Name<2,0>". */
        template<typename... TArgs>
            requires ((std::is_integral_v<TArgs> || std::is_enum_v<TArgs>) && ...)
        consteval NameBuffer templateName(std::string_view base, TArgs... args) {
            NameBuffer result;
            for (char c: base) {
                result.append(c);
            }
            char separator = '<';
            auto appendNumber = [&](long long value) {
                result.append(separator);
                separator = ',';
                if (value < 0) {
                    result.append('-');
                }
                char digits[20] {};
                int count = 0;
                do {
                    const int digit = static_cast<int>(value % 10);
                    digits[count++] = static_cast<char>('0' + (digit < 0 ? -digit : digit));
                    value /= 10;
                } while (value != 0);
                while (count > 0) {
                    result.append(digits[--count]);
                }
            };
            (appendNumber(static_cast<long long>(args)), ...);
            result.append('>');
            return result;
        }
    } // namespace detail

    /* Specialized by generated code. */
    template<typename T>
    struct TypeMeta;

    template<typename T>
    concept Reflected = requires { TypeMeta<T>::name; };

} // lpg

#endif //LPG_ENGINE_META_HPP
