#pragma once

// Private iterator output. Neither descriptor numbers nor paths leave the kernel.
struct DrmRow {
    unsigned int pid, uid;
};
