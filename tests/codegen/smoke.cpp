/* Exercises generated metadata end to end: registration, World, message dispatch and Registry. */

#include <cstdio>
#include <cstdlib>
#include <sstream>
#include <string>
#include <type_traits>

#include <lpg/builtin_types.hpp>
#include <lpg/core/Registry.hpp>
#include <lpg/core/World.hpp>

#include <lpg/entities/Character.gen.hpp>
#include <lpg_generated/lpg_codegen_test.types.hpp>

#define CHECK(...)                                                              \
    do {                                                                        \
        if (not (__VA_ARGS__)) {                                                \
            std::fprintf(stderr, "%s:%d: failed: %s\n", __FILE__, __LINE__, #__VA_ARGS__); \
            std::exit(1);                                                       \
        }                                                                       \
    } while (false)

using namespace lpg;

static_assert(refl::type_name<game::Soldier>() == "Soldier");
static_assert(refl::num_data_members<game::Soldier>() == 4);
static_assert(refl::member_name<2, game::Soldier>() == "ammo");
static_assert(std::is_same_v<refl::member_type<2, game::Soldier>, float[4]>);
static_assert(refl::has_member_attr<IsComponent, 1, game::Soldier>());
static_assert(not refl::has_member_attr<IsComponent, 0, game::Health>());
static_assert(refl::member_attr<MaxValue, 0, game::Health>().val == 100);
static_assert(refl::member_attr<MaxValue, 1, game::Settings>().val == game::Settings::MaxVolume);
static_assert(refl::has_member_attr<HelpText, 1, game::Settings>());
static_assert(not refl::has_attributes<0, game::Settings>());
static_assert(std::get<std::string_view>(refl::member_attr<DefaultValue, 0, game::Video>().value).starts_with("a default"));

int main() {
    TypeRegistrar types;
    registerBuiltinTypes(types);
    generated::register_lpg_codegen_test(types);

    const auto soldierType = EntityRegistry::instance().findEntityTypeId("Soldier");
    CHECK(soldierType.has_value());
    const auto& soldierInterface = *EntityRegistry::instance().findInterface(*soldierType);
    CHECK(soldierInterface.embeddedComponents.size() == 1);
    CHECK(soldierInterface.embeddedComponents[0].name == "health");
    CHECK(soldierInterface.embeddedComponents[0].offset == refl::member_offset<1, game::Soldier>());

    {
        World world;
        world.spawnEntity<game::Soldier>();
        world.spawnEntity<Character>();

        const auto soldiers = world.query<game::Soldier>();
        CHECK(soldiers.size() == 1);
        game::Soldier& soldier = *world.at(soldiers[0]);
        CHECK(soldier.spawnCount == 1);
        CHECK(world.query<game::Health>().size() == 1);

        world.sendMessage(soldier, game::Damage{10});
        CHECK(soldier.health.points == 90);

        world.broadcastMessageToType<Character>(DupaMessage{2});
        CHECK(world.at(world.query<Character>().at(0))->position->y == 2);
    }

    Registry registry;
    game::Settings settings;
    registry.registerValue("cfg", settings);
    std::ostringstream dump;
    registry.dump(dump);
    CHECK(dump.str().find("cfg.video.width") != std::string::npos);
    CHECK(dump.str().find("cfg.volume") != std::string::npos);
    CHECK(refl::member_attr<HelpText, 1, game::Settings>().text == "0 is silent, \"1\" is full volume");

    std::puts("codegen smoke test passed");
}
