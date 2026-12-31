#pragma once

// The iterator and its loader agree on this fixed-width, host-endian record.
struct TaskRow {
    unsigned long long startedNs;
    unsigned long long cpuNs;
    unsigned long long cgroupId;
    unsigned int pid;
    unsigned int cpuAvailable;
};

struct ResidentTaskRow {
    struct TaskRow task;
    unsigned long long residentPages, swapPages;
};

static const unsigned long long noResidentPages = ~0ULL;
enum TaskFields { taskCgroup = 1, taskResident = 2 };

enum { batchLimit = 2048 };
struct TaskBatch {
    unsigned int fields, count;
    struct ResidentTaskRow rows[batchLimit];
};
