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
    struct mm_struct* mm;
};
#ifdef PROCGLASS_TASK_RESIDENT
struct percpu_counter {
    long long count;
};
struct mm_struct {
    struct percpu_counter rss_stat[4];
};
struct vm_area_struct {
    struct mm_struct* vm_mm;
};
#endif
#pragma clang attribute pop

struct bpf_iter_task {
    __u64 __opaque[3];
};

extern int bpf_iter_task_new(struct bpf_iter_task*, struct task_struct*, unsigned int) __ksym;
extern struct task_struct* bpf_iter_task_next(struct bpf_iter_task*) __ksym;
extern void bpf_iter_task_destroy(struct bpf_iter_task*) __ksym;
extern void bpf_rcu_read_lock(void) __ksym;
extern void bpf_rcu_read_unlock(void) __ksym;
extern struct task_struct* bpf_task_acquire(struct task_struct*) __ksym;
extern void bpf_task_release(struct task_struct*) __ksym;

enum { BPF_TASK_ITER_ALL_PROCS = 0, BPF_TASK_ITER_PROC_THREADS = 2, threadLimit = 2048 };
#ifdef PROCGLASS_TASK_BATCH
struct TaskBatch batch;
#else
volatile unsigned int sampleFields;
#endif

#ifdef PROCGLASS_TASK_RESIDENT
struct bpf_iter_task_vma {
    __u64 __opaque[1];
} __attribute__((aligned(8)));

extern int bpf_iter_task_vma_new(struct bpf_iter_task_vma*, struct task_struct*, __u64) __ksym;
extern struct vm_area_struct* bpf_iter_task_vma_next(struct bpf_iter_task_vma*) __ksym;
extern void bpf_iter_task_vma_destroy(struct bpf_iter_task_vma*) __ksym;

static __always_inline void readMemory(struct task_struct* task, struct ResidentTaskRow* result) {
    result->swapPages = result->residentPages = noResidentPages;
    // Test for an address space before opening the iterator. Only dereference the address space the iterator pins.
    if (!task->mm)
        return;
    struct bpf_iter_task_vma iter;
    if (!bpf_iter_task_vma_new(&iter, task, 0)) {
        const struct vm_area_struct* mapping = bpf_iter_task_vma_next(&iter);
        const struct mm_struct* mm = mapping ? mapping->vm_mm : 0;
        long long file = 0, anon = 0, shared = 0, swap = 0;
        // MM_SWAPENTS is independent of the three resident counters.
        if (mm && !bpf_core_read(&swap, sizeof(swap), &mm->rss_stat[2].count))
            result->swapPages = swap > 0 ? (__u64)swap : 0;
        // Match /proc/PID/stat: read the positive global counts for file, anonymous and shared pages.
        if (mm && !bpf_core_read(&file, sizeof(file), &mm->rss_stat[0].count) &&
            !bpf_core_read(&anon, sizeof(anon), &mm->rss_stat[1].count) &&
            !bpf_core_read(&shared, sizeof(shared), &mm->rss_stat[3].count))
            result->residentPages =
                (file > 0 ? (__u64)file : 0) + (anon > 0 ? (__u64)anon : 0) + (shared > 0 ? (__u64)shared : 0);
    }
    bpf_iter_task_vma_destroy(&iter);
}
#endif

static __always_inline void readGroupCpu(struct task_struct* leader, struct TaskRow* row) {
    bpf_rcu_read_lock();
    struct signal_struct* signal = leader->signal;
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
        const unsigned long long current = thread->se.sum_exec_runtime;
        if (++threads > threadLimit || total + current < total)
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

static __always_inline void readTask(struct task_struct* task, struct ResidentTaskRow* result, unsigned int fields) {
    int pid = task->pid;
    if (pid <= 0 || pid != task->tgid)
        return;

    result->task.pid = pid;
    struct TaskRow* row = &result->task;
    row->startedNs = task->start_boottime;
    readGroupCpu(task, row);
    if ((fields & taskCgroup) && bpf_core_field_exists(task->cgroups) &&
        bpf_core_field_exists(struct css_set, dfl_cgrp) && bpf_core_field_exists(struct cgroup, kn) &&
        bpf_core_field_exists(struct kernfs_node, id)) {
        bpf_rcu_read_lock();
        row->cgroupId = BPF_CORE_READ(task, cgroups, dfl_cgrp, kn, id);
        bpf_rcu_read_unlock();
    }
#ifdef PROCGLASS_TASK_RESIDENT
    if (fields & taskResident)
        readMemory(task, result);
#endif
}

SEC("iter/task")
int sampleTasks(struct bpf_iter__task* context) {
    struct task_struct* trigger = context->task;
    if (!trigger)
        return 0;
#ifdef PROCGLASS_TASK_BATCH
    // A link filtered to the helper's own TID invokes this once per read. Walk leaders
    // directly under RCU instead of doing a separate PID lookup for every thread.
    const unsigned int fields = batch.fields;
    bpf_rcu_read_lock();
    struct task_struct* leader;
    batch.count = 0;
    bpf_for_each(task, leader, (struct task_struct*)0, BPF_TASK_ITER_ALL_PROCS) {
        // Reload the bounded index so the verifier need not unroll 2048 iterations.
        const unsigned int count = *(volatile unsigned int*)&batch.count;
        if (count >= batchLimit) {
            batch.count = batchLimit + 1;
            break;
        }
        struct ResidentTaskRow result = {};
        // Both the thread and VMA iterators need a referenced task.
        struct task_struct* pinned = bpf_task_acquire(leader);
        if (!pinned)
            continue;
        readTask(pinned, &result, fields);
        bpf_task_release(pinned);
        if (result.task.pid) {
            batch.rows[count] = result;
            batch.count = count + 1;
        }
    }
    bpf_rcu_read_unlock();
#else
    struct ResidentTaskRow result = {};
    const unsigned int fields = sampleFields;
    readTask(trigger, &result, fields);
    if (result.task.pid)
        bpf_seq_write(context->meta->seq, &result, fields & taskResident ? sizeof(result) : sizeof(result.task));
#endif
    return 0;
}

char LICENSE[] SEC("license") = "GPL";
