# 0007. Select one Windows NVIDIA session provider at build time

Accepted 2026-12-16 for [R-095](../ROADMAP.md#r-095--investigate-direct-windows-nvidia-counters-without-cupti). [Qualification and limits](../performance/windows-nvidia-direct.md)

The standard Windows build uses ordinary GPU readings. Local MSVC builds may select either CUPTI or a private, digest-pinned direct profile. The two providers have separate opt-ins and share the recorder’s profiling thread, cancellation, suspend handling and publication contract. The direct program is specific to one physical board, video BIOS and driver. Exclude that executable from installation and reject package configuration. Do not select profiles by product name or accept runtime programs.

The direct provider also accepts a private template at configure time. The [generated build](../performance/nvidia-profile-portability.md#generated-desktop-build) embeds the same pinned program and the matching layout. Before each reservation it reads the device layout and requires exact equality, including logical SM routes. Neither the program nor the layout is selected from a runtime file. Both direct builds share the same saved opt-in and package exclusions.

A session must match the one selected adapter LUID. It alone owns its profiling lease, device resources and clock calibration. It lends a bounded batch of complete, timed execution and DRAM intervals to a synchronous callback. The recorder copies it into the selected slot only while the request is current. The first trigger supplies a boundary. Loss of clock continuity or stream integrity ends the session. Previously published intervals survive, uncovered time stays empty and ordinary busy time remains independently usable.

The tray and timeline consume the same reader-owned history for both providers. Process rankings continue to use separate Windows observations. A device counter cannot identify which process issued the work.
