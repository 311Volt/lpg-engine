# LPG Engine

A simple C++23 game engine made with [alia](https://github.com/311Volt/alia).
It targets old hardware (OpenGL 2.1 / DX9) and is designed to power relatively unsophisticated 2D and 3D games.

## Status
WIP. The overall architecture concept is mostly complete and coding has begun.

## Building

Third-party libraries are pinned as Git submodules and built from their CMake
projects. Initialize the dependencies before configuring:

```sh
git submodule update --init --recursive
cmake -S . -B build
cmake --build build
```

This also builds the demo, `lpg_engine_demo`; pass `-DLPG_ENGINE_BUILD_DEMO=OFF`
to skip it. Dependency options and pinned versions are documented in
[deps/README.md](deps/README.md).

## Goals

This engine is meant to power an unannounced game that I'm developing. As such, it will be designed specifically to provide a sense of "uniqueness" that would not be likely to emerge from a game made using a mainstream engine. This is to be achieved by:

- employing a number of uncommon/unorthodox rendering techniques
- experimentation within the basic ideas of game engine design

These ideas were born from the observation that video games - especially low-budget ones - are generally shaped by technical (and in particular, architectural) limitations as much as anything else.

LPG Engine also aims to:

- achieve high efficiency, in particular low overhead for simpler scenes
- utilize the full power of latest C++ features to address a number of annoyances and challenges usually encountered while making games with existing engines
- be a vehicle for design exploration involving an all-out abuse of any and all static reflection hacks possible
- provide automatic data layout optimization systems to enable some of the benefits associated with data-oriented programming while at the same time allowing programmers to think in a more traditional way

All of the above is also, to some extent, an excuse to develop my own game engine (game engine development is one hell of a drug)