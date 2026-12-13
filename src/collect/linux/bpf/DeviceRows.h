#pragma once

enum { deviceIoLimit = 512 };

struct DeviceKey {
    unsigned long long startedNs;
    unsigned long long generation; // Disk sequence or network namespace inode.
    unsigned int device;           // Kernel dev_t or interface index.
    unsigned int pid;
};

struct DeviceValue {
    unsigned long long input;
    unsigned long long output;
    unsigned long long lastNs;
};
