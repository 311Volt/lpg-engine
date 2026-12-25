//
// Created by volt on 12/22/2024.
//

#ifndef LPG_ENGINE_MESSAGE_HPP
#define LPG_ENGINE_MESSAGE_HPP

#include <reflect>
#include <mutex>
#include <optional>
#include <string_view>
#include <typeinfo>

#include "api.hpp"
#include "entity.hpp"
#include "NameTable.hpp"

namespace lpg {

    struct MessageInterface {

        //TODO serialize & deserialize function pointers
    };

    /* Process-wide. Message types are identified by their unqualified name. */
    class LPG_API MessageRegistry {
    public:
        static MessageRegistry& instance();

        MessageRegistry(const MessageRegistry&) = delete;
        MessageRegistry& operator=(const MessageRegistry&) = delete;

        template<typename TMsg>
        int32_t registerMessageType() {
            static_assert(not refl::has_raw_array_member<TMsg>(),
                "Messages cannot have raw array members (use std::array) or more than 64 members");
            return registerMessageType(reflect::type_name<TMsg>(), typeid(TMsg).name());
        }

        template<typename TMsg>
        int32_t getMessageTypeId() const {
            return getMessageTypeId(reflect::type_name<TMsg>(), typeid(TMsg).name());
        }

        int32_t registerMessageType(std::string_view name, std::string_view typeKey);
        bool unregisterMessageType(std::string_view name);
        [[nodiscard]] int32_t getMessageTypeId(std::string_view name, std::string_view typeKey) const;
        [[nodiscard]] std::optional<int32_t> findMessageTypeId(std::string_view name) const;

    private:
        MessageRegistry();

        mutable std::mutex mutex_;
        NameTable names_ {"message type"};
    };

    namespace detail {
        /* Cached per module; every module gets the same answer from the registry. */
        template<typename TMessage>
        int32_t GetMessageTypeId() {
            static const int32_t id = MessageRegistry::instance().getMessageTypeId<TMessage>();
            return id;
        }
    }


    struct PostSpawnMessage {
        EntityDescriptor descriptor;
    };

    struct PreKillMessage {
        EntityDescriptor descriptor;
    };

    struct UpdateMessage {
        double deltaTime;
    };

    struct FixedUpdateMessage {
        double deltaTime;
    };

    struct TestMessage {
        const double a;
    };

}


#endif //MESSAGE_HPP
