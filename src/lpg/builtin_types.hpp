#ifndef LPG_ENGINE_BUILTIN_TYPES_HPP
#define LPG_ENGINE_BUILTIN_TYPES_HPP

#include "core/Plugin.hpp"

namespace lpg {

    /* Registers the entity and message types in lpg/entities. The messages in core/message.hpp are
     * always registered. */
    LPG_API void registerBuiltinTypes(TypeRegistrar& types);

} // lpg

#endif //LPG_ENGINE_BUILTIN_TYPES_HPP
