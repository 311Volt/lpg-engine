//
// Created by volt on 12/22/2024.
//

#include <lpg/core/message.gen.hpp>

namespace lpg {

    MessageRegistry& MessageRegistry::instance() {
        static MessageRegistry registry;
        return registry;
    }

    MessageRegistry::MessageRegistry() {
        registerMessageType<PostSpawnMessage>();
        registerMessageType<PreKillMessage>();
        registerMessageType<UpdateMessage>();
        registerMessageType<FixedUpdateMessage>();
        registerMessageType<ValueChangedMessage>();
        registerMessageType<TestMessage>();
    }

    int32_t MessageRegistry::registerMessageType(std::string_view name, std::string_view typeKey) {
        std::scoped_lock lock(mutex_);
        return names_.claim(name, typeKey);
    }

    bool MessageRegistry::unregisterMessageType(std::string_view name) {
        std::scoped_lock lock(mutex_);
        return names_.release(name);
    }

    int32_t MessageRegistry::getMessageTypeId(std::string_view name, std::string_view typeKey) const {
        std::scoped_lock lock(mutex_);
        return names_.idOf(name, typeKey);
    }

    std::optional<int32_t> MessageRegistry::findMessageTypeId(std::string_view name) const {
        std::scoped_lock lock(mutex_);
        return names_.find(name);
    }

}
