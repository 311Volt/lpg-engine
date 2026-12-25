#ifndef LPG_ENGINE_META_HPP
#define LPG_ENGINE_META_HPP

/*
 * Annotations read by tools/codegen/lpg_codegen.py, and the types its output is made of.
 *
 *     struct LPG_ENTITY Player {
 *         LPG_ATTR(MinValue{0}, MaxValue{100}) int health;
 *         void msg(HitMessage hit);        // every method called msg is a message handler
 *     };
 *
 * The generator writes a TypeMeta specialization for each annotated type in <header>.gen.hpp.
 * A header never includes generated code; whoever needs the metadata includes the .gen.hpp.
 */

#include <string_view>
#include <tuple>

/* Only the generator's parser, which is clang, has to see these. */
#ifdef __clang__
    #define LPG_ANNOTATE(...) [[clang::annotate(__VA_ARGS__)]]
#else
    #define LPG_ANNOTATE(...)
#endif

#define LPG_STRINGIZE_HELPER(...) #__VA_ARGS__
#define LPG_STRINGIZE(...) LPG_STRINGIZE_HELPER(__VA_ARGS__)

#define LPG_ENTITY LPG_ANNOTATE("lpg.entity")
#define LPG_MESSAGE LPG_ANNOTATE("lpg.message")
/* for aggregates which are neither, eg. a group of config values */
#define LPG_REFLECT LPG_ANNOTATE("lpg.reflect")

/* Applies to the data member which follows. The expressions are pasted into the generated code, at the
 * namespace scope of the annotated type, so they cannot name its members without qualification. */
#define LPG_ATTR(...) LPG_ANNOTATE("lpg.attr:" LPG_STRINGIZE(__VA_ARGS__))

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

    /* Specialized by generated code. */
    template<typename T>
    struct TypeMeta;

    template<typename T>
    concept Reflected = requires { TypeMeta<T>::name; };

} // lpg

#endif //LPG_ENGINE_META_HPP
