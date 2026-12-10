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

enum { BPF_TASK_ITER_PROC_THREADS = 2, threadLimit = 2048 };
volatile unsigned int sampleFields;

#ifdef PROCGLASS_TASK_RESIDENT
struct bpf_iter_task_vma {
    __u64 __opaque[1];
} __attribute__((aligned(8)));

extern int bpf_iter_task_vma_new(struct bpf_iter_task_vma*, struct task_struct*, __u64) __ksym;
extern struct vm_area_struct* bpf_iter_task_vma_next(struct bpf_iter_task_vma*) __ksym;
extern void bpf_iter_task_vma_destroy(struct bpf_iter_task_vma*) __ksym;

static __always_inline unsigned long long readResidentPages(struct task_struct* task) {
    // Test for an address space before opening the iterator. Only dereference the address space the iterator pins.
    if (!BPF_CORE_READ(task, mm))
        return noResidentPages;
    struct bpf_iter_task_vma iter;
    unsigned long long pages = noResidentPages;
    if (!bpf_iter_task_vma_new(&iter, task, 0)) {
        const struct vm_area_struct* mapping = bpf_iter_task_vma_next(&iter);
        const struct mm_struct* mm = mapping ? BPF_CORE_READ(mapping, vm_mm) : 0;
        long long file = 0, anon = 0, shared = 0;
        // Match /proc/PID/stat: read the positive global counts for file, anonymous and shared pages.
        if (mm && !bpf_core_read(&file, sizeof(file), &mm->rss_stat[0].count) &&
            !bpf_core_read(&anon, sizeof(anon), &mm->rss_stat[1].count) &&
            !bpf_core_read(&shared, sizeof(shared), &mm->rss_stat[3].count))
            pages = (file > 0 ? (__u64)file : 0) + (anon > 0 ? (__u64)anon : 0) + (shared > 0 ? (__u64)shared : 0);
    }
    bpf_iter_task_vma_destroy(&iter);
    return pages;
}
#endif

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

    struct ResidentTaskRow result = {.task.pid = pid};
    struct TaskRow* row = &result.task;
    if (bpf_core_read(&row->startedNs, sizeof(row->startedNs), &task->start_boottime))
        return 0;
    readGroupCpu(task, row);
    const unsigned int fields = sampleFields;
    if ((fields & taskCgroup) && bpf_core_field_exists(task->cgroups) &&
        bpf_core_field_exists(struct css_set, dfl_cgrp) && bpf_core_field_exists(struct cgroup, kn) &&
        bpf_core_field_exists(struct kernfs_node, id)) {
        bpf_rcu_read_lock();
        row->cgroupId = BPF_CORE_READ(task, cgroups, dfl_cgrp, kn, id);
        bpf_rcu_read_unlock();
    }
#ifdef PROCGLASS_TASK_RESIDENT
    if (fields & taskResident) {
        result.residentPages = readResidentPages(task);
        bpf_seq_write(context->meta->seq, &result, sizeof(result));
        return 0;
    }
#endif
    bpf_seq_write(context->meta->seq, row, sizeof(*row));
    return 0;
}

char LICENSE[] SEC("license") = "GPL";
