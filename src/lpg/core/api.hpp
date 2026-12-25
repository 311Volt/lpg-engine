#ifndef LPG_ENGINE_API_HPP
#define LPG_ENGINE_API_HPP

/* lpg_engine is a shared library: the type registries must exist exactly once per process,
 * no matter how many modules (executable, plugins) use them. */
#if defined(_WIN32)
    #define LPG_PLUGIN_EXPORT __declspec(dllexport)
    #if defined(LPG_ENGINE_BUILDING)
        #define LPG_API __declspec(dllexport)
    #else
        #define LPG_API __declspec(dllimport)
    #endif
#else
    #define LPG_PLUGIN_EXPORT __attribute__((visibility("default")))
    #define LPG_API __attribute__((visibility("default")))
#endif

#endif //LPG_ENGINE_API_HPP
