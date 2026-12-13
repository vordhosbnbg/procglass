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

#include "DeviceRows.h"
#include <bpf/bpf_core_read.h>
#include <bpf/bpf_helpers.h>

#pragma clang attribute push(__attribute__((preserve_access_index)), apply_to = record)
struct task_struct {
    int tgid;
    unsigned long long start_boottime;
    struct task_struct* group_leader;
};
struct gendisk {
    struct block_device* part0;
    __u64 diskseq;
};
struct block_device {
    unsigned int bd_dev;
    struct gendisk* bd_disk;
};
struct bvec_iter {
    unsigned int bi_size;
};
struct bio {
    struct block_device* bi_bdev;
    unsigned int bi_opf;
    struct bvec_iter bi_iter;
};
struct ns_common {
    unsigned int inum;
};
struct net {
    struct ns_common ns;
};
typedef struct {
    struct net* net;
} possible_net_t;
struct net_device {
    int ifindex;
    possible_net_t nd_net;
};
struct dst_entry {
    struct net_device* dev;
};
struct sock_common {
    possible_net_t skc_net;
};
struct sock {
    struct sock_common __sk_common;
    int sk_rx_dst_ifindex;
    struct dst_entry* sk_dst_cache;
};
struct sk_buff {
    unsigned long _skb_refdst;
    unsigned int len;
    int skb_iif;
    unsigned short transport_header;
    unsigned char* head;
    unsigned char* data;
};
#pragma clang attribute pop

enum { hashMap = 1, arrayMap = 2, noExist = 1 };
struct {
    __uint(type, hashMap);
    __uint(max_entries, deviceIoLimit);
    __type(key, struct DeviceKey);
    __type(value, struct DeviceValue);
} totals SEC(".maps");
struct {
    __uint(type, arrayMap);
    __uint(max_entries, 1);
    __type(key, unsigned int);
    __type(value, unsigned int);
} lost SEC(".maps");

static __always_inline int missing(void) {
    unsigned int zero = 0;
    unsigned int* count = bpf_map_lookup_elem(&lost, &zero);
    if (count)
        __sync_fetch_and_add(count, 1);
    return 0;
}

static __always_inline int charge(unsigned int device, __u64 generation, int output, unsigned int bytes) {
    if (!bytes)
        return 0;
    struct task_struct* task = bpf_get_current_task_btf();
    if (!device || !generation || !task->tgid)
        return missing();
    struct DeviceKey key = {
        .startedNs = task->group_leader->start_boottime, .generation = generation, .device = device, .pid = task->tgid};
    struct DeviceValue* value = bpf_map_lookup_elem(&totals, &key);
    if (!value) {
        struct DeviceValue initial = {};
        bpf_map_update_elem(&totals, &key, &initial, noExist);
        value = bpf_map_lookup_elem(&totals, &key);
        if (!value)
            return missing();
    }
    __sync_lock_test_and_set(&value->lastNs, bpf_ktime_get_boot_ns());
    if (output)
        __sync_fetch_and_add(&value->output, bytes);
    else
        __sync_fetch_and_add(&value->input, bytes);
    return 0;
}

#ifndef PROCGLASS_NETWORK
// Before partition remapping. The partition and its whole disk are separate views of the same submission.
SEC("fentry/submit_bio")
int submitBlock(__u64* ctx) {
    struct bio* bio = (void*)ctx[0];
    const unsigned int op = bio->bi_opf & 0xff;
    if (op > 1 || !bio->bi_iter.bi_size)
        return 0;
    struct block_device* device = bio->bi_bdev;
    struct gendisk* disk = device->bd_disk;
    const unsigned int whole = disk->part0->bd_dev;
    if (device->bd_dev != whole)
        charge(device->bd_dev, disk->diskseq, op, bio->bi_iter.bi_size);
    return charge(whole, disk->diskseq, op, bio->bi_iter.bi_size);
}
#else
static __always_inline int sendOn(struct dst_entry* dst, unsigned int bytes) {
    if (!dst)
        return missing();
    struct net_device* device = BPF_CORE_READ(dst, dev);
    return charge(BPF_CORE_READ(device, ifindex), BPF_CORE_READ(device, nd_net.net, ns.inum), 1, bytes);
}

SEC("fexit/tcp_sendmsg")
int tcpSent(__u64* ctx) {
    struct sock* sk = (void*)ctx[0];
    __u64 result = 0;
    if (bpf_get_func_ret(ctx, &result) || (int)result <= 0)
        return 0;
    return sendOn(sk->sk_dst_cache, (int)result);
}

SEC("fexit/tcp_recvmsg")
int tcpReceived(__u64* ctx) {
    struct sock* sk = (void*)ctx[0];
    __u64 result = 0;
    if (bpf_get_func_ret(ctx, &result) || (int)result <= 0 || (ctx[3] & 2)) // MSG_PEEK
        return 0;
    return charge(sk->sk_rx_dst_ifindex, sk->__sk_common.skc_net.net->ns.inum, 0, (int)result);
}

// Datagram routes can change on each send. Use the actual packet rather than the socket cache.
static __always_inline int sendDatagram(struct sk_buff* skb) {
    const int headers = (int)((unsigned long)BPF_CORE_READ(skb, head) + skb->transport_header -
                              (unsigned long)BPF_CORE_READ(skb, data)) +
                        8;
    if (headers < 8 || skb->len <= (unsigned int)headers)
        return 0;
    return sendOn((void*)(skb->_skb_refdst & ~1UL), skb->len - headers);
}

SEC("fentry/udp_send_skb")
int udpSent(__u64* ctx) {
    return sendDatagram((void*)ctx[0]);
}
SEC("fentry/udp_v6_send_skb")
int udp6Sent(__u64* ctx) {
    return sendDatagram((void*)ctx[0]);
}
SEC("fentry/skb_consume_udp")
int udpReceived(__u64* ctx) {
    struct sock* sk = (void*)ctx[0];
    struct sk_buff* skb = (void*)ctx[1];
    const int bytes = ctx[2]; // Negative for MSG_PEEK.
    return bytes > 0 ? charge(skb->skb_iif, sk->__sk_common.skc_net.net->ns.inum, 0, bytes) : 0;
}
#endif
char LICENSE[] SEC("license") = "GPL";
