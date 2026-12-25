#include <lpg_generated/sample_plugin.types.hpp>

namespace {

    class SamplePlugin final: public lpg::Plugin {
    public:
        void load(lpg::TypeRegistrar& types) override {
            lpg::generated::register_sample_plugin(types);
        }
    };

}

LPG_PLUGIN(SamplePlugin)
