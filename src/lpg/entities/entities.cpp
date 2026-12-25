#include "../builtin_types.hpp"

#include <lpg_generated/lpg_engine.types.hpp>

namespace lpg {

    void registerBuiltinTypes(TypeRegistrar& types) {
        generated::register_lpg_engine(types);
    }

} // lpg
