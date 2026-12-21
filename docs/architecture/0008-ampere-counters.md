# 0008. Ampere counter programs

Accepted 2026-12-21 for [R-012](../ROADMAP.md#r-012--establish-which-allocation-dram-and-gpu-tracks-are-defensible) and the [Windows direct sampler](0007-windows-nvidia-sessions.md).

Linux and Windows use the same [layout queries](../../src/collect/nvidia/Topology.hpp), [program assembler](../../src/collect/nvidia/Assembler.hpp) and [packet and rate calculations](../../src/collect/nvidia/Target.hpp). The driver must identify a supported GA10x implementation and return a consistent mapping of enabled graphics and memory units. Check its population against NVML before programming the selected adapter. Keep the seed in the repository and generate bounded operations from these facts. A saved Windows program must still match a fresh expansion.

Each platform owns device identity, permission checks, transport, resource lifetime and clock mapping. Windows acknowledges copied bytes. Linux consumes a circular mapping and checks for overwrite. The stream setting is the only program difference for a given layout. Both platforms leave ordinary readings available if discovery, profiling or decoding fails.
