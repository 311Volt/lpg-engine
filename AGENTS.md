# Architecture

## Scope of this section

This section holds high-level design only: layering, ownership, threading and conventions that apply across a whole subsystem or the engine. When editing it:

- Document the behaviour of one type, function or algorithm in a comment next to its declaration or definition, not here. This includes limits, constants and platform quirks.
- Prefer extending or generalizing an existing rule over adding a new one. If a rule now holds for every subsystem, move it to "All subsystems".
- Keep each rule to one or two sentences. If a rule needs more, the detail belongs in the code.

## All subsystems

### Stability

The API, public or internal, is still completely unstable. Change or remove anything outright; never keep functions, aliases or shims for compatibility.

### Layout

| Location | Contents |
|----------|----------|
| `src/lpg/core/` | Metadata, type registries, `World`, plugins, config registry and assets |
| `src/lpg/entities/` | The engine's own entity types and their messages |
| `src/lpg/systems/` | Systems such as rendering and physics |
| `src/lpg/util/` | Containers and helpers which know nothing about the engine |
| `tools/codegen/`, `cmake/LpgCodegen.cmake` | The reflection metadata generator and its CMake integration |

### Modules

The engine is one shared library, so that process-wide state exists once across the executable and all plugins. Anything used from another module is marked `LPG_API`.

### Dependencies

Third-party libraries are submodules under `deps/`, configured through the matching `deps/<name>.cmake`. alia is the platform and math layer, and its types may appear in public headers.

### Ownership

Type registries are process-wide and a `World` holds only instances. Unregistering an entity type destroys its entities in every `World`, and a plugin's types are unregistered before its library is closed.

## Entities and messages

- Entities are aggregates and messages are plain structs. Composition is by embedded or `Managed` members, which differ only in data layout, and type-specific behaviour is reached through the function pointers in `EntityInterface`, never through virtual functions.
- State which the engine must react to is an `Observable` data member. A transform is made of the optional members `position`, `rotation` and `scale` (`Transform.hpp`), relative to whatever contains a component.
- Registries identify types by unqualified name. An ID stays with its type for the life of the process, so modules may cache it.
- A message type is registered before the entity types which handle it, and a component type before the entity types which embed it.

## Reflection

The user-facing side, including the generator's limits, is documented in `README.md`.

- A header never includes generated code. Whoever needs the metadata includes the `.gen.hpp`.
- Metadata is generated only: never write a `TypeMeta` specialization by hand, and query it through `lpg::refl`.
- Entity code is instantiated in the module which registers the type (`Plugin.hpp`).

## Adding an engine type

1. Declare it in a header in `src/lpg/entities/`, annotated with `LPG_ENTITY` or `LPG_MESSAGE`. Generation and `registerBuiltinTypes` pick it up from there.
2. For annotated headers elsewhere, add them to the `lpg_generate_reflection` call in `CMakeLists.txt`.

# Workflow

## Building

```sh
cmake -S . -B build
cmake --build build
ctest --test-dir build --output-on-failure
```

Generated files are part of the build output: change the generator, not them.

## Verifying changes

The tests in `tests/` are smoke tests: `codegen/` covers generated metadata, `World`, dispatch and `Registry`, and `sample-plugin/` covers loading and unloading plugins. Run them after any change to the engine or the generator, and do not add to them unless asked.

For behaviour they do not cover, write a temporary program under `./tmp/{yyyy}{mm}{dd}/`, then build and run it.

## Formatting

`.clang-format` describes the style.
