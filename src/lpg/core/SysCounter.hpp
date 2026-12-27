//
// Created by volt on 12/26/2024.
//

#ifndef LPG_ENGINE_SYSTEMCOUNTER_HPP
#define LPG_ENGINE_SYSTEMCOUNTER_HPP

#include <array>
#include <bitset>
#include <utility>

namespace lpg {

    static constexpr double MasterSystemFrequency = 360.0;

    enum class SysFreq {
        Div0001_360Hz,
        Div0002_180Hz,
        Div0003_120Hz,
        Div0005_72Hz,
        Div0007_51Hz43,
        Div0011_32Hz73,
        Div0013_27Hz69,
        Div0019_18Hz95,
        Div0029_12Hz41,
        Div0037_9Hz73,
        Div0067_5Hz37,
        Div0131_2Hz75,
        Div0257_1Hz40,
        Div0521_1sec45,
        Div1031_2sec86,
        Div2053_5sec70,
        Div4099_11sec39,
        Div8201_22sec78,
        MAX
    };

    /* In the order of SysFreq. */
    inline constexpr std::array SysFreqDivisions {
        1, 2, 3, 5, 7, 11, 13, 19, 29, 37, 67, 131, 257, 521, 1031, 2053, 4099, 8201
    };
    static_assert(SysFreqDivisions.size() == std::to_underlying(SysFreq::MAX));

    inline constexpr int SysFreqToDivision(SysFreq freq) {
        return SysFreqDivisions[std::to_underlying(freq)];
    }

    static_assert(SysFreqToDivision(SysFreq::Div0029_12Hz41) == 29);
    static_assert(SysFreqToDivision(SysFreq::Div8201_22sec78) == 8201);

    /* In seconds. */
    inline constexpr double SysFreqToPeriod(SysFreq freq) {
        return SysFreqToDivision(freq) / MasterSystemFrequency;
    }

    /* One bit per SysFreq, indexed by its underlying value. */
    using SysFreqSet = std::bitset<std::to_underlying(SysFreq::MAX)>;

    class SystemCounters {
    public:

        /* Acknowledges a system tick. Systems that are assigned to any of the frequencies set in the
         * result should be called.
         *
         * This function should be called 360 times a second for SysFreq enumeration naming to serve
         * its intended function.
         */
        SysFreqSet tick() {
            SysFreqSet result;
            for (int i=0; i<counters.size(); ++i) {
                counters[i] = (counters[i] + 1) % SysFreqToDivision(static_cast<SysFreq>(i));
                if (counters[i] == 0) {
                    result.set(i);
                }
            }
            return result;
        }

    private:

        std::array<int, std::to_underlying(SysFreq::MAX)> counters {};
    };


}




#endif //LPG_ENGINE_SYSTEMCOUNTER_HPP
