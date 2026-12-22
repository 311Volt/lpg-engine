# Bundled dependencies

Each dependency is a Git submodule under this directory. Initialize them before
configuring the project:

```sh
git submodule update --init --recursive
```

## CMake options

Each dependency exposes `LPG_ENGINE_DEP_<NAME>_*` options, where `<NAME>` is one
of `ALIA`, `ASSIMP`, `BULLET3`, `ENTT`, `MPH`, or `REFLECT`:

- **`LPG_ENGINE_DEP_<NAME>_ENABLE`** — Controls whether the dependency is added
  to the build. The engine requires all of them, so disabling one is a configure
  error.
- **`LPG_ENGINE_DEP_<NAME>_BUILD_TYPE`** (default: `inherit`) — Sets the
  subproject-scoped `CMAKE_BUILD_TYPE` when given a named CMake build type
  (`Debug`, `Release`, `RelWithDebInfo`, or `MinSizeRel`). The CMake generator
  still selects the compiler build configuration for the full build.
- **`LPG_ENGINE_DEP_<NAME>_CMAKE_OPTS`** — Semicolon-separated
  `-DNAME[:TYPE]=VALUE` options applied when configuring the dependency.
- **`LPG_ENGINE_DEP_ALIA_STATIC`**, **`LPG_ENGINE_DEP_ASSIMP_STATIC`**
  (default: `OFF`), **`LPG_ENGINE_DEP_BULLET3_STATIC`** (default: `ON`) — Builds
  the library as a static rather than a shared library. Header-only dependencies
  have no static/shared choice.

alia's own dependencies (FreeType, stb, dr_libs, mdspan) are nested submodules
with their own `ALIA_DEP_<NAME>_*` options; see
[alia/deps/README.md](alia/deps/README.md).

## Pinned versions

| Dependency | `<NAME>` | Upstream | Pinned release / commit |
| --- | --- | --- | --- |
| alia | `ALIA` | `311Volt/alia` | `e9ee30e9` (snapshot) |
| Assimp | `ASSIMP` | `assimp/assimp` | `v6.0.6` |
| Bullet | `BULLET3` | `bulletphysics/bullet3` | `3.25` |
| EnTT | `ENTT` | `skypjack/entt` | `v3.16.0` |
| mph | `MPH` | `qlibs/mph` | `v5.0.4` |
| reflect | `REFLECT` | `qlibs/reflect` | `v1.2.4` |
