//
// Created by volt on 12/22/2024.
//

#include "data.hpp"

#include <format>



namespace lpg {

    namespace detail {

    }

    template<class... Ts>
    struct overloaded : Ts... { using Ts::operator()...; };

    std::string DataUnitToStr(const DataUnit &dataUnit) {

        return std::visit(overloaded {
            [](std::integral auto i) -> std::string {
                return std::format("{}", i);
            },
            [](std::floating_point auto i) -> std::string {
                return std::format("{}", i);
            },
            [](bool b) -> std::string {
                return std::string(b ? "true" : "false");
            },
            []<typename T>(const alia::vec2<T>& v) -> std::string {
                return std::format("{},{}", v.x, v.y);
            },
            []<typename T>(const alia::vec3<T>& v) -> std::string {
                return std::format("{},{},{}", v.x, v.y, v.z);
            },
            []<typename T>(const alia::vec4<T>& v) -> std::string {
                return std::format("{},{},{},{}", v.x, v.y, v.z, v.w);
            },
            [](const std::string& str) -> std::string {
                return str;
            }
        }, dataUnit);
    }

    std::string DataUnitToStr(PtrToDataUnit dataUnit) {
        return std::visit(overloaded {
            [](const auto* p) {
                return DataUnitToStr(DataUnit{*p});
            }
        }, dataUnit);
    }

} // lpg