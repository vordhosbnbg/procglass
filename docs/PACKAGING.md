# Linux packages

## Stage a release build

Install the Linux desktop and [BPF collector](BPF-COLLECTOR.md) build dependencies and initialize the pinned submodules. Build with the dedicated packaging preset.

```sh
cmake --preset linux-clang-package
cmake --build --preset linux-clang-package
ctest --preset linux-clang-package
```

The build stages separate `Desktop` and `Collector` install components under `build/linux-clang-package/stage/desktop` and `build/linux-clang-package/stage/collector`. It rebuilds those roots from the install rules. Staging strips the ELF executables with CMake’s install-time strip tool. The version and replay checks can also run from the staged roots.

```sh
build/linux-clang-package/stage/desktop/usr/bin/procglass --version
build/linux-clang-package/stage/desktop/usr/bin/procglass --replay
build/linux-clang-package/stage/collector/usr/lib/procglass/procglass-collector --version
```

Use the ordinary Debug and Release presets for development and profiling.
