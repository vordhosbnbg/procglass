#pragma once

enum { runtimeLimit = 8192 };

struct RuntimeKey {
    unsigned long long startedNs;
    unsigned int pid;
    unsigned int reserved;
};

struct RuntimeValue {
    unsigned long long cpuNs;
    unsigned long long groupId;
    unsigned long long exitedNs;
};
