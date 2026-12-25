#include "NameTable.hpp"

#include <format>
#include <stdexcept>

namespace lpg {

    NameTable::NameTable(std::string_view kind): kind_(kind) {}

    int32_t NameTable::claim(std::string_view name, std::string_view typeKey) {
        if (claims_.contains(name)) {
            throw std::runtime_error(std::format("{} '{}' is already registered", kind_, name));
        }
        auto [it, inserted] = ids_.try_emplace(
            {std::string(name), std::string(typeKey)}, static_cast<int32_t>(ids_.size()));
        claims_.emplace(std::string(name), Claim{std::string(typeKey), it->second});
        return it->second;
    }

    bool NameTable::release(std::string_view name) {
        auto it = claims_.find(name);
        if (it == claims_.end()) {
            return false;
        }
        claims_.erase(it);
        return true;
    }

    int32_t NameTable::idOf(std::string_view name, std::string_view typeKey) const {
        auto it = claims_.find(name);
        if (it == claims_.end()) {
            throw std::runtime_error(std::format("{} '{}' is not registered", kind_, name));
        }
        if (it->second.typeKey != typeKey) {
            throw std::runtime_error(std::format(
                "{} '{}' is registered by a different type of the same name", kind_, name
            ));
        }
        return it->second.id;
    }

    std::optional<int32_t> NameTable::find(std::string_view name) const {
        auto it = claims_.find(name);
        if (it == claims_.end()) {
            return std::nullopt;
        }
        return it->second.id;
    }

}
