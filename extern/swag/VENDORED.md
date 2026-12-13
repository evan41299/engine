# Vendored: SwagScriptCore

Copied from the Swag Unreal project (`Plugins/SwagScript/Source/SwagScriptCore`, v5) and built with
`SWAG_STANDALONE`. `SwagScriptCoreModule.cpp` (Unreal module boilerplate) and `FSwagDiskFileSystem`
are fenced off by `SWAG_STANDALONE`, and the engine supplies its own disk (`engine/src/script/ScriptFileSystem`).

Keep this folder byte-identical to the Unreal copy so language fixes can be copied either way. Once the core has
its own repository, replace this folder with a git submodule.

`tests/core_tests.cpp` is the core's own test suite (`Extras/CoreTests/main.cpp`), run by ctest.

## Local changes (port these to the Unreal copy)

1. **`when me.event`** (parser, compiler, VM; tests at the end of `tests/core_tests.cpp`). A handler on the
   runner's own device, so one script can be attached to many entities. The handler is stored with device
   `SwagEvents::MeDevice` ("me"); `FSwagRunner::Emit` matches it when the emitted device is the runner's `me`.
   `await me.event` is not supported yet.
