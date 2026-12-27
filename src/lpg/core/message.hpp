//
// Created by volt on 12/22/2024.
//

#ifndef LPG_ENGINE_MESSAGE_HPP
#define LPG_ENGINE_MESSAGE_HPP

#include <mutex>
#include <optional>
#include <string_view>
#include <typeinfo>

#include "api.hpp"
#include "entity.hpp"
#include "NameTable.hpp"
#include "Observable.hpp"
#include "SysCounter.hpp"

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
            static_assert(Reflected<TMsg>,
                "No metadata for this type: annotate it with LPG_MESSAGE and include its .gen.hpp");
            return registerMessageType(refl::type_name<TMsg>(), typeid(TMsg).name());
        }

        template<typename TMsg>
        int32_t getMessageTypeId() const {
            return getMessageTypeId(refl::type_name<TMsg>(), typeid(TMsg).name());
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


    struct LPG_MESSAGE PostSpawnMessage {
        AnyRef ref;
    };

    struct LPG_MESSAGE PreKillMessage {
        AnyRef ref;
    };

    struct LPG_MESSAGE UpdateMessage {
        double deltaTime;
    };

    /* Each frequency is a message type of its own, so handlers choose their rate by the one they take. */
    template<SysFreq Frequency>
    struct LPG_MESSAGE FixedUpdateMessage {
        /* The time between two of these. */
        static constexpr double fixedDeltaTime() {
            return SysFreqToPeriod(Frequency);
        }
    };

    /* Sent to the object which has an Observable data member that changed. */
    struct LPG_MESSAGE ValueChangedMessage {
        const void* observable; // the address of the member

        template<typename T>
        [[nodiscard]] bool isFor(const T& member) const {
            return observable == static_cast<const detail::ObservableBase*>(&member);
        }
    };

    struct LPG_MESSAGE TestMessage {
        const double a;
    };

}


#endif //MESSAGE_HPP
