#ifndef LPG_ENGINE_PLUGIN_HPP
#define LPG_ENGINE_PLUGIN_HPP

/* Includes entity code generation: entity types are compiled into the module that registers them. */

#include <string>
#include <vector>

#include "api.hpp"
#include "entity.hpp"
#include "entity_codegen.hpp"
#include "message.hpp"

namespace lpg {

    /*
     * Registers types and remembers their names, so that they can all be unregistered together.
     * Register a type after the message types it handles and the component types it embeds.
     */
    class LPG_API TypeRegistrar {
    public:
        TypeRegistrar() = default;
        ~TypeRegistrar();

        TypeRegistrar(const TypeRegistrar&) = delete;
        TypeRegistrar& operator=(const TypeRegistrar&) = delete;

        template<typename TMessage>
        void registerMessage() {
            MessageRegistry::instance().registerMessageType<TMessage>();
            messages_.emplace_back(reflect::type_name<TMessage>());
        }

        template<Entity TEntity>
        void registerEntity() {
            EntityRegistry::instance().registerEntityType(
                reflect::type_name<TEntity>(), typeid(TEntity).name(), CreateEntityInterface<TEntity>());
            entities_.emplace_back(reflect::type_name<TEntity>());
        }

        /* Entity types first (destroying their entities), then message types, each in reverse order. */
        void unregisterAll();

    private:
        std::vector<std::string> messages_;
        std::vector<std::string> entities_;
    };

    class Plugin {
    public:
        virtual ~Plugin() = default;

        virtual void load(TypeRegistrar& types) = 0;

        /* Called after everything registered in load() has been unregistered. */
        virtual void unload() {}
    };

} // lpg

/* Put this in exactly one .cpp of a plugin's shared library. */
#define LPG_PLUGIN(PluginClass)                                                     \
    extern "C" LPG_PLUGIN_EXPORT ::lpg::Plugin* lpgCreatePlugin() {                 \
        return new PluginClass();                                                   \
    }                                                                               \
    extern "C" LPG_PLUGIN_EXPORT void lpgDestroyPlugin(::lpg::Plugin* plugin) {     \
        delete plugin;                                                              \
    }

#endif //LPG_ENGINE_PLUGIN_HPP
