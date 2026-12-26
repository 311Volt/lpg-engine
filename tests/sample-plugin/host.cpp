/* Loads the sample plugin, uses its types together with the engine's, and unloads it, twice. */

#include <cstdio>
#include <cstdlib>
#include <sstream>
#include <stdexcept>
#include <string>

#include <lpg/builtin_types.hpp>
#include <lpg/core/PluginHost.hpp>
#include <lpg/core/Registry.hpp>
#include <lpg/core/World.hpp>

#include <lpg/core/message.gen.hpp>
#include <lpg/entities/Character.gen.hpp>
#include <lpg/entities/PerlinNoiseTerrain.gen.hpp>
#include <sample/turret.gen.hpp>

#define CHECK(...)                                                              \
    do {                                                                        \
        if (not (__VA_ARGS__)) {                                                \
            std::fprintf(stderr, "%s:%d: failed: %s\n", __FILE__, __LINE__, #__VA_ARGS__); \
            std::exit(1);                                                       \
        }                                                                       \
    } while (false)

using namespace lpg;

static bool hasEntityType(const char* name) {
    return EntityRegistry::instance().findEntityTypeId(name).has_value();
}

static bool hasMessageType(const char* name) {
    return MessageRegistry::instance().findMessageTypeId(name).has_value();
}

int main(int argc, char** argv) {
    CHECK(argc == 2);
    const char* pluginPath = argv[1];

    TypeRegistrar builtins;
    PluginHost host;
    World world;

    // the plugin needs types of the engine which are not registered yet: nothing of it may stay behind
    std::string failure;
    try {
        host.load(pluginPath);
    } catch (const std::runtime_error& error) {
        failure = error.what();
    }
    std::printf("load without the engine types: %s\n", failure.c_str());
    // failing for another reason, such as a missing file, does not count
    CHECK(failure.find("'PerlinNoiseTerrain' is not registered") != std::string::npos
          or failure.find("'DupaMessage' is not registered") != std::string::npos);
    CHECK(not hasMessageType("Fire"));
    CHECK(not hasEntityType("Magazine"));
    CHECK(not hasEntityType("Turret"));

    registerBuiltinTypes(builtins);

    for (int round = 0; round < 2; ++round) {
        host.load(pluginPath);
        CHECK(hasMessageType("Fire"));
        CHECK(hasEntityType("Magazine"));
        CHECK(hasEntityType("Turret"));

        const auto turretType = *EntityRegistry::instance().findEntityTypeId("Turret");
        const auto& components = EntityRegistry::instance().findInterface(turretType)->embeddedComponents;
        CHECK(components.size() == 2);
        CHECK(components[0].entityTypeId == *EntityRegistry::instance().findEntityTypeId("Magazine"));
        CHECK(components[1].entityTypeId == *EntityRegistry::instance().findEntityTypeId("PerlinNoiseTerrain"));

        world.spawnEntity<sample::Turret>();
        const auto turrets = world.query<sample::Turret>();
        CHECK(turrets.size() == 1);
        sample::Turret& turret = *world.at(turrets[0]);
        CHECK(world.query<sample::Magazine>().size() == 1);
        CHECK(world.query<PerlinNoiseTerrain>().size() == 1);

        world.broadcastMessage(UpdateMessage{0.5});
        CHECK(turret.aliveFor == 0.5);
        world.broadcastMessage(DupaMessage{2});
        CHECK(turret.position->y == 2);
        world.sendMessage(turret, sample::Fire{3});
        CHECK(turret.magazine.rounds == 27);
        world.broadcastMessageToType<sample::Magazine>(sample::Fire{1});
        CHECK(turret.magazine.rounds == 26);

        CHECK(host.unload(pluginPath));
        CHECK(not hasMessageType("Fire"));
        CHECK(not hasEntityType("Magazine"));
        CHECK(not hasEntityType("Turret"));
        // the engine's type stays, but the instance inside the plugin's entity is gone with it
        CHECK(hasEntityType("PerlinNoiseTerrain"));
        CHECK(world.query<PerlinNoiseTerrain>().empty());
    }

    // the plugin's metadata is usable by code which does not load it
    Registry registry;
    sample::TurretSettings settings;
    registry.registerValue("turret", settings);
    std::ostringstream dump;
    registry.dump(dump);
    CHECK(dump.str().find("turret.range") != std::string::npos);

    std::puts("plugin test passed");
}
