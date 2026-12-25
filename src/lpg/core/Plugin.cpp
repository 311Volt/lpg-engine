#include "Plugin.hpp"

namespace lpg {

    TypeRegistrar::~TypeRegistrar() {
        try {
            unregisterAll();
        } catch (...) {
            // only reachable if destroyed during message dispatch; the names stay taken
        }
    }

    void TypeRegistrar::unregisterAll() {
        while (not entities_.empty()) {
            EntityRegistry::instance().unregisterEntityType(entities_.back());
            entities_.pop_back();
        }
        while (not messages_.empty()) {
            MessageRegistry::instance().unregisterMessageType(messages_.back());
            messages_.pop_back();
        }
    }

} // lpg
