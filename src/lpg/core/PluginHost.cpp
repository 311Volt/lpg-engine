#include "PluginHost.hpp"
#include "Plugin.hpp"

#include <algorithm>
#include <format>
#include <stdexcept>
#include <string>

#if defined(_WIN32)
    #define WIN32_LEAN_AND_MEAN
    #define NOMINMAX
    #include <windows.h>
#else
    #include <dlfcn.h>
#endif

namespace lpg {

    namespace {

        class SharedLibrary {
        public:
            explicit SharedLibrary(const std::filesystem::path& path) {
#if defined(_WIN32)
                handle_ = LoadLibraryW(path.c_str());
                if (not handle_) {
                    throw std::runtime_error(std::format(
                        "Cannot load library '{}' (error {})", path.string(), GetLastError()));
                }
#else
                handle_ = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
                if (not handle_) {
                    throw std::runtime_error(std::format("Cannot load library '{}': {}", path.string(), dlerror()));
                }
#endif
            }

            ~SharedLibrary() {
#if defined(_WIN32)
                FreeLibrary(handle_);
#else
                dlclose(handle_);
#endif
            }

            SharedLibrary(const SharedLibrary&) = delete;
            SharedLibrary& operator=(const SharedLibrary&) = delete;

            template<typename TFn>
            TFn* symbol(const char* name) const {
#if defined(_WIN32)
                auto* result = reinterpret_cast<TFn*>(reinterpret_cast<void*>(GetProcAddress(handle_, name)));
#else
                auto* result = reinterpret_cast<TFn*>(dlsym(handle_, name));
#endif
                if (not result) {
                    throw std::runtime_error(std::format("Library has no symbol '{}'; is LPG_PLUGIN missing?", name));
                }
                return result;
            }

        private:
#if defined(_WIN32)
            HMODULE handle_;
#else
            void* handle_;
#endif
        };

    }

    // members are destroyed bottom-up: the library is closed only after the code in it is unused
    struct PluginHost::LoadedPlugin {
        std::filesystem::path path;
        std::unique_ptr<SharedLibrary> library;
        std::unique_ptr<Plugin, void(*)(Plugin*)> plugin {nullptr, nullptr};
        TypeRegistrar types;

        void shutDown() {
            types.unregisterAll();
            plugin->unload();
        }
    };

    static std::filesystem::path normalize(const std::filesystem::path& path) {
        return std::filesystem::weakly_canonical(std::filesystem::absolute(path));
    }

    PluginHost::PluginHost() = default;

    PluginHost::~PluginHost() {
        try {
            unloadAll();
        } catch (...) {
            // keep whatever failed to unload in memory: its code may still be referenced
            for (auto& plugin: plugins_) {
                (void) plugin.release();
            }
        }
    }

    void PluginHost::load(const std::filesystem::path& path) {
        const auto fullPath = normalize(path);
        if (std::ranges::any_of(plugins_, [&](const auto& p) { return p->path == fullPath; })) {
            throw std::runtime_error(std::format("Plugin '{}' is already loaded", fullPath.string()));
        }

        auto loaded = std::make_unique<LoadedPlugin>();
        loaded->path = fullPath;
        loaded->library = std::make_unique<SharedLibrary>(fullPath);

        auto* create = loaded->library->symbol<Plugin*()>("lpgCreatePlugin");
        auto* destroy = loaded->library->symbol<void(Plugin*)>("lpgDestroyPlugin");

        // the message is copied out: the exception object's type may live in the library being closed
        std::string error;
        try {
            loaded->plugin = {create(), destroy};
            loaded->plugin->load(loaded->types);
        } catch (const std::exception& e) {
            error = e.what();
        } catch (...) {
            error = "unknown error";
        }

        if (not error.empty()) {
            loaded->types.unregisterAll();
            throw std::runtime_error(std::format("Plugin '{}' failed to load: {}", fullPath.string(), error));
        }

        plugins_.push_back(std::move(loaded));
    }

    bool PluginHost::unload(const std::filesystem::path& path) {
        const auto fullPath = normalize(path);
        auto it = std::ranges::find_if(plugins_, [&](const auto& p) { return p->path == fullPath; });
        if (it == plugins_.end()) {
            return false;
        }
        (*it)->shutDown();
        plugins_.erase(it);
        return true;
    }

    void PluginHost::unloadAll() {
        while (not plugins_.empty()) {
            plugins_.back()->shutDown();
            plugins_.pop_back();
        }
    }

} // lpg
