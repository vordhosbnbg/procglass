# ProcGlass

- Read [the README](README.md) for build commands and [the roadmap](docs/ROADMAP.md) for accepted work, dependencies, and completion evidence.
- Use C++23, camelCase for functions, PascalCase for types, and the checked-in clang-format style. Prefer RAII, explicit ownership, and `std::expected` for recoverable failures.
- Keep history portable and headless. Linux collectors own OS reads. The desktop app owns SDL, ImGui, and Vulkan. Preserve timestamps and gaps when publishing data to the UI.
- Pin external sources as Git submodules under `external/`. Follow the [dependency update instructions](docs/DEPENDENCIES.md) and keep configure and build offline. Apply warnings to first-party targets.
- Build and run the relevant CTest preset. Record the observed result, environment, and any untested native behavior on the owning roadmap item. Give cross-module decisions a short ADR when they are settled.
