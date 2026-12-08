// SPDX-License-Identifier: GPL-2.0-only
typedef unsigned char __u8;
typedef signed char __s8;
typedef unsigned short __u16;
typedef signed short __s16;
typedef unsigned int __u32;
typedef signed int __s32;
typedef unsigned long long __u64;
typedef signed long long __s64;
typedef __u16 __be16;
typedef __u32 __be32;
typedef __u32 __wsum;

#include <bpf/bpf_core_read.h>
#include <bpf/bpf_helpers.h>

#include "RuntimeRows.h"

#pragma clang attribute push(__attribute__((preserve_access_index)), apply_to = record)
struct kernfs_node {
    unsigned long long id;
};
struct cgroup {
    struct kernfs_node* kn;
};
struct css_set {
    struct cgroup* dfl_cgrp;
};
struct task_struct {
    int tgid;
    unsigned long long start_boottime;
    struct task_struct* group_leader;
    struct css_set* cgroups;
};
#pragma clang attribute pop

enum { hashMap = 1, arrayMap = 2, noExist = 1 };
struct {
    __uint(type, hashMap);
    __uint(max_entries, runtimeLimit);
    __type(key, struct RuntimeKey);
    __type(value, struct RuntimeValue);
} runtime SEC(".maps");

struct {
    __uint(type, arrayMap);
    __uint(max_entries, 1);
    __type(key, unsigned int);
    __type(value, unsigned long long);
} lost SEC(".maps");

static __always_inline void countLoss(void) {
    unsigned int key = 0;
    unsigned long long* count = bpf_map_lookup_elem(&lost, &key);
    if (count)
        __sync_fetch_and_add(count, 1);
}

static __always_inline int lifetime(struct task_struct* task, struct RuntimeKey* key) {
    const int pid = BPF_CORE_READ(task, tgid);
    if (pid <= 0)
        return 0;
    struct task_struct* leader = BPF_CORE_READ(task, group_leader);
    if (!leader || bpf_core_read(&key->startedNs, sizeof(key->startedNs), &leader->start_boottime)) {
        countLoss();
        return 0;
    }
    key->pid = pid;
    return 1;
}

static __always_inline struct RuntimeValue* valueFor(struct RuntimeKey* key) {
    struct RuntimeValue* value = bpf_map_lookup_elem(&runtime, key);
    if (!value) {
        struct RuntimeValue initial = {};
        bpf_map_update_elem(&runtime, key, &initial, noExist);
        value = bpf_map_lookup_elem(&runtime, key);
        if (!value)
            countLoss();
    }
    return value;
}

// This tracepoint receives the delta the scheduler just charged to sum_exec_runtime.
SEC("tp_btf/sched_stat_runtime")
int collectRuntime(unsigned long long* context) {
    struct task_struct* task = (void*)context[0];
    const unsigned long long delta = context[1];
    struct RuntimeKey key = {};
    if (!delta || !lifetime(task, &key))
        return 0;
    struct RuntimeValue* value = valueFor(&key);
    if (value) {
        __sync_fetch_and_add(&value->cpuNs, delta);
        if (bpf_core_field_exists(task->cgroups) && bpf_core_field_exists(struct css_set, dfl_cgrp) &&
            bpf_core_field_exists(struct cgroup, kn) && bpf_core_field_exists(struct kernfs_node, id)) {
            const unsigned long long id = BPF_CORE_READ(task, cgroups, dfl_cgrp, kn, id);
            if (id)
                __sync_lock_test_and_set(&value->groupId, id);
        }
    }
    return 0;
}

SEC("tp_btf/sched_process_exit")
int collectExit(unsigned long long* context) {
    const int groupDead = context[1];
    struct RuntimeKey key = {};
    if (!groupDead || !lifetime((void*)context[0], &key))
        return 0;
    struct RuntimeValue* value = valueFor(&key);
    if (value)
        __sync_lock_test_and_set(&value->exitedNs, bpf_ktime_get_boot_ns());
    return 0;
}

char LICENSE[] SEC("license") = "GPL";
