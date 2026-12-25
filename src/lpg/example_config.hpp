#ifndef LPG_ENGINE_EXAMPLE_CONFIG_HPP
#define LPG_ENGINE_EXAMPLE_CONFIG_HPP

#include <string>
#include <alia/core/vec.hpp>

#include "core/meta.hpp"

/* Used by say_hello(). The generator can only describe types which have a name and are declared in a header. */
namespace lpg::example {

    struct LPG_REFLECT VideoMode {
        alia::vec2i resolution = {800, 600};
        int depth = 32;
        float refreshRate = 60.0;
    };

    struct LPG_REFLECT Config {
        VideoMode videomode;
        bool cheats = false;
        std::string nickname = "Player";
    };

}

#endif //LPG_ENGINE_EXAMPLE_CONFIG_HPP
