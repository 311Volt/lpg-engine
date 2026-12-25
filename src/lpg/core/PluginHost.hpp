#ifndef LPG_ENGINE_PLUGINHOST_HPP
#define LPG_ENGINE_PLUGINHOST_HPP

#include <filesystem>
#include <memory>
#include <vector>

#include "api.hpp"

namespace lpg {

    /* Loads plugins from shared libraries. See Plugin.hpp for the plugin side. */
    class LPG_API PluginHost {
    public:
        PluginHost();
        /* Unloads everything, latest first. */
        ~PluginHost();

        PluginHost(const PluginHost&) = delete;
        PluginHost& operator=(const PluginHost&) = delete;

        /* Throws if the library cannot be loaded or its load() fails; nothing stays registered then. */
        void load(const std::filesystem::path& path);

        /* False if not loaded. Must not be called during message dispatch. */
        bool unload(const std::filesystem::path& path);

        void unloadAll();

    private:
        struct LoadedPlugin;
        std::vector<std::unique_ptr<LoadedPlugin>> plugins_;
    };

} // lpg

#endif //LPG_ENGINE_PLUGINHOST_HPP
