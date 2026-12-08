#pragma once

// The iterator and its loader agree on this fixed-width, host-endian record.
struct TaskRow {
    unsigned long long startedNs;
    unsigned long long cpuNs;
    unsigned long long cgroupId;
    unsigned int pid;
    unsigned int cpuAvailable;
};
