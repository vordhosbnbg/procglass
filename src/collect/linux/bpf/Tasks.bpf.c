// SPDX-License-Identifier: GPL-2.0-only
// Only the kernel fields below are needed for CO-RE relocation.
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

#include "TaskRow.h"

#pragma clang attribute push(__attribute__((preserve_access_index)), apply_to = record)
struct seq_file;
struct bpf_iter_meta {
    struct seq_file* seq;
};
struct bpf_iter__task {
    struct bpf_iter_meta* meta;
    struct task_struct* task;
};
struct seqcount {
    unsigned int sequence;
};
struct seqcount_spinlock {
    struct seqcount seqcount;
};
struct seqlock {
    struct seqcount_spinlock seqcount;
};
struct signal_struct {
    struct seqlock stats_lock;
    unsigned long long sum_sched_runtime;
};
struct sched_entity {
    unsigned long long sum_exec_runtime;
};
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
    int pid, tgid;
    unsigned long long start_boottime;
    struct sched_entity se;
    struct signal_struct* signal;
    struct css_set* cgroups;
};
#pragma clang attribute pop

struct bpf_iter_task {
    __u64 __opaque[3];
};

extern int bpf_iter_task_new(struct bpf_iter_task*, struct task_struct*, unsigned int) __ksym;
extern struct task_struct* bpf_iter_task_next(struct bpf_iter_task*) __ksym;
extern void bpf_iter_task_destroy(struct bpf_iter_task*) __ksym;
extern void bpf_rcu_read_lock(void) __ksym;
extern void bpf_rcu_read_unlock(void) __ksym;

enum { BPF_TASK_ITER_PROC_THREADS = 2, threadLimit = 2048 };
volatile unsigned int includeCgroup;

static __always_inline void readGroupCpu(struct task_struct* leader, struct TaskRow* row) {
    bpf_rcu_read_lock();
    struct signal_struct* signal = BPF_CORE_READ(leader, signal);
    if (!signal)
        goto done;

    unsigned int before = 0, after = 0;
    unsigned int threads = 0;
    unsigned long long total = 0;
    if (bpf_core_read(&before, sizeof(before), &signal->stats_lock.seqcount.seqcount.sequence) || (before & 1) ||
        bpf_core_read(&total, sizeof(total), &signal->sum_sched_runtime))
        goto done;

    // CPU already folded into signal by dead threads plus the runtime of the live threads.
    // Reject a sample if an exit raced the split or if the group exceeded the work bound.
    struct task_struct* thread;
    bpf_for_each(task, thread, leader, BPF_TASK_ITER_PROC_THREADS) {
        unsigned long long current = 0;
        if (++threads > threadLimit || bpf_core_read(&current, sizeof(current), &thread->se.sum_exec_runtime) ||
            total + current < total)
            goto done;
        total += current;
    }
    if (threads && !bpf_core_read(&after, sizeof(after), &signal->stats_lock.seqcount.seqcount.sequence) &&
        before == after) {
        row->cpuNs = total;
        row->cpuAvailable = 1;
    }

done:
    bpf_rcu_read_unlock();
}

SEC("iter/task")
int sampleTasks(struct bpf_iter__task* context) {
    struct task_struct* task = context->task;
    if (!task)
        return 0;
    int pid = BPF_CORE_READ(task, pid);
    if (pid <= 0 || pid != BPF_CORE_READ(task, tgid))
        return 0;

    struct TaskRow row = {.pid = pid};
    if (bpf_core_read(&row.startedNs, sizeof(row.startedNs), &task->start_boottime))
        return 0;
    readGroupCpu(task, &row);
    if (includeCgroup && bpf_core_field_exists(task->cgroups) && bpf_core_field_exists(struct css_set, dfl_cgrp) &&
        bpf_core_field_exists(struct cgroup, kn) && bpf_core_field_exists(struct kernfs_node, id)) {
        bpf_rcu_read_lock();
        row.cgroupId = BPF_CORE_READ(task, cgroups, dfl_cgrp, kn, id);
        bpf_rcu_read_unlock();
    }
    bpf_seq_write(context->meta->seq, &row, sizeof(row));
    return 0;
}

char LICENSE[] SEC("license") = "GPL";
