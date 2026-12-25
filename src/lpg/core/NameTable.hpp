#ifndef LPG_ENGINE_NAMETABLE_HPP
#define LPG_ENGINE_NAMETABLE_HPP

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace lpg {

    /*
     * Name <-> ID bookkeeping shared by the type registries. Not thread safe on its own.
     *
     * A name can be registered by only one type at a time. An ID belongs to a (name, type key) pair
     * for the life of the process: IDs cached by any module stay valid across a plugin reload, and a
     * different type which later takes over a freed name gets a different ID.
     */
    class NameTable {
    public:
        explicit NameTable(std::string_view kind);

        /* Throws if the name is already registered. */
        int32_t claim(std::string_view name, std::string_view typeKey);

        bool release(std::string_view name);

        /* Throws if the name is not registered, or is registered by a different type. */
        [[nodiscard]] int32_t idOf(std::string_view name, std::string_view typeKey) const;

        /* Empty if the name is not currently registered. */
        [[nodiscard]] std::optional<int32_t> find(std::string_view name) const;

    private:
        struct Claim {
            std::string typeKey;
            int32_t id;
        };

        std::string kind_;
        std::map<std::string, Claim, std::less<>> claims_;
        std::map<std::pair<std::string, std::string>, int32_t> ids_;
    };

}

#endif //LPG_ENGINE_NAMETABLE_HPP
