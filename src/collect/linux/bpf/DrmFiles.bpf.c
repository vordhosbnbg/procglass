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

#include "DrmRow.h"
#include <bpf/bpf_helpers.h>

#pragma clang attribute push(__attribute__((preserve_access_index)), apply_to = record)
struct seq_file;
struct bpf_iter_meta {
    struct seq_file* seq;
    __u64 seq_num;
};
struct inode {
    unsigned int i_rdev;
    unsigned short i_mode;
};
struct file {
    struct inode* f_inode;
};
struct cred {
    struct {
        unsigned int val;
    } euid;
};
struct task_struct {
    int tgid;
    const struct cred* cred;
};
struct bpf_iter__task_file {
    struct bpf_iter_meta* meta;
    struct task_struct* task;
    unsigned int fd;
    struct file* file;
};
#pragma clang attribute pop

SEC("iter/task_file")
int drmFiles(struct bpf_iter__task_file* context) {
    struct file* file = context->file;
    struct task_struct* task = context->task;
    struct DrmRow row = {};
    if (file && task) {
        // After the traversal budget, fill the bounded read with failure
        // markers even if no more DRM files exist. Never certify a prefix.
        if (context->meta->seq_num >= 32768) {
            row.pid = ~0u;
        } else {
            // Linux encodes the major in the upper 12 bits of the kernel dev_t.
            struct inode* node = file->f_inode;
            if (!node || (node->i_rdev >> 20) != 226 || (node->i_mode & 0170000) != 0020000)
                return 0;
            row.pid = task->tgid;
            row.uid = task->cred->euid.val;
        }
    }
    // The final callback writes a zero row to distinguish EOF from a short read.
    bpf_seq_write(context->meta->seq, &row, sizeof(row));
    return 0;
}

char LICENSE[] SEC("license") = "GPL";
