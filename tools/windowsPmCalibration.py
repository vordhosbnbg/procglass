"""Independent SM 8.6 arithmetic and streaming loads for the Windows PM probes."""

import argparse
from contextlib import ExitStack
import ctypes
import hashlib
import json
from pathlib import Path
import random
import re
import statistics
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, str(Path(__file__).resolve().parent))
from windowsPmWorkers import checkSamples, records

threads = 8 * 1024**2
size = threads * 16
actions = {"idle": (0, 0), "arithmetic": (12, 0), "stream": (0, 16), "mixed": (12, 16)}
ptx = """.version 7.1
.target sm_86
.address_size 64

.visible .entry arithmetic(.param .u64 dst, .param .u64 src) {
    .reg .u32 %r<4>;
    .reg .u64 %p<3>;
    .reg .f32 %x;
    mov.u32 %r0, %ctaid.x;
    mov.u32 %r1, %tid.x;
    mad.lo.u32 %r2, %r0, 256, %r1;
    cvt.rn.f32.u32 %x, %r2;
""" + 256 * "    fma.rn.f32 %x, %x, 0f3f800001, 0f3eaaaaab;\n" + """
    ld.param.u64 %p0, [dst];
    mul.wide.u32 %p1, %r2, 4;
    add.u64 %p2, %p0, %p1;
    st.global.f32 [%p2], %x;
    ret;
}

.visible .entry stream(.param .u64 dst, .param .u64 src) {
    .reg .u32 %r<8>;
    .reg .u64 %p<5>;
    mov.u32 %r0, %ctaid.x;
    mov.u32 %r1, %tid.x;
    mad.lo.u32 %r2, %r0, 256, %r1;
    ld.param.u64 %p0, [src];
    ld.param.u64 %p1, [dst];
    mul.wide.u32 %p2, %r2, 16;
    add.u64 %p3, %p0, %p2;
    add.u64 %p4, %p1, %p2;
    ld.global.cg.v4.u32 {%r4,%r5,%r6,%r7}, [%p3];
    st.global.cg.v4.u32 [%p4], {%r4,%r5,%r6,%r7};
    ret;
}
"""


def instructionCounts(sass):
    result = {}
    for name in ("arithmetic", "stream"):
        match = re.search(rf"^\s*{name}:\s*$", sass, re.M)
        if not match:
            raise ValueError(f"No {name} entry")
        ops = []
        for line in sass[match.end():].splitlines():
            ins = re.search(r"/\*([0-9a-fA-F]+)\*/\s+([^;]+);", line)
            if not ins:
                continue
            if int(ins[1], 16) != 16 * len(ops):
                raise ValueError("Noncontiguous SM 8.6 code")
            op = ins[2].split()[0]
            if op.startswith(("@", "BRA", "CALL", "RET", "JMP")):
                raise ValueError("Expected straight-line machine code")
            ops.append(op)
            if op == "EXIT":
                break
        if not ops or ops[-1] != "EXIT" or (name == "arithmetic" and ops.count("FFMA") != 256):
            raise ValueError("Unexpected kernel")
        if name == "stream" and (sum(op.startswith("LDG.E.128") for op in ops) != 1
                                 or sum(op.startswith("STG.E.128") for op in ops) != 1):
            raise ValueError("Missing vector transfer")
        result[name] = len(ops)
    return result


def assemble():
    with tempfile.TemporaryDirectory() as work:
        source, binary = (Path(work) / name for name in ("worker.ptx", "worker.cubin"))
        source.write_text(ptx, encoding="ascii")
        subprocess.run(["ptxas", "-arch=sm_86", str(source), "-o", str(binary)], check=True)
        sass = subprocess.check_output(["nvdisasm", "-c", str(binary)], text=True)
        return binary.read_bytes(), sass


def references(stack, bus):
    # Use the same physical adapter for the peak rates and the CUDA worker.
    nvml = ctypes.WinDLL("nvml.dll", winmode=0x800)
    dev = ctypes.c_void_p()

    def call(name, *args):
        result = getattr(nvml, name)(*args)
        if result:
            raise RuntimeError(f"{name} returned NVML {result}")

    def read(name, *args):
        value = ctypes.c_uint()
        call("nvmlDeviceGet" + name, dev, *args, ctypes.byref(value))
        return value.value

    call("nvmlInit_v2")
    stack.callback(call, "nvmlShutdown")
    call("nvmlDeviceGetHandleByPciBusId_v2", bus, ctypes.byref(dev))
    hardware = dict(pci=bus.decode(), cores=read("NumGpuCores"), width=read("MemoryBusWidth"),
                    smMHz=read("MaxClockInfo", 1), dramMHz=read("MaxClockInfo", 2))

    def status():
        rates = (ctypes.c_uint * 2)()
        call("nvmlDeviceGetUtilizationRates", dev, rates)
        return [time.perf_counter_ns(), rates[0], read("ClockInfo", 1), read("ClockInfo", 2)]

    return hardware, status


def peaks(hardware):
    if (hardware["cores"], hardware["smMHz"], hardware["width"], hardware["dramMHz"],
            hardware["cudaMemoryKHz"], hardware["cudaWidth"], hardware["sms"], hardware["l2"]) != (
            10240, 2100, 384, 9501, 9501000, 384, 80, 6291456):
        raise ValueError("Unsupported peak reference")
    return (hardware["cores"] * hardware["smMHz"] * 10**6,
            hardware["width"] // 8 * 2 * hardware["dramMHz"] * 10**6)


def commands(stack, binary, ordinal):
    cuda = ctypes.WinDLL("nvcuda.dll", winmode=0x800)

    def call(name, *args):
        result = getattr(cuda, name)(*args)
        if result:
            raise RuntimeError(f"{name} returned CUDA {result}")

    pointer, ref = ctypes.c_void_p, ctypes.byref
    device = ctypes.c_int()
    call("cuInit", 0)
    call("cuDeviceGet", ref(device), ordinal)
    luid, mask = ctypes.c_uint64(), ctypes.c_uint()
    call("cuDeviceGetLuid", ref(luid), ref(mask), device)
    bus = ctypes.create_string_buffer(32)
    call("cuDeviceGetPCIBusId", bus, len(bus), device)
    hardware, status = references(stack, bus.value)
    for name, key in (("cudaMemoryKHz", 36), ("cudaWidth", 37), ("sms", 16), ("l2", 38)):
        value = ctypes.c_int()
        call("cuDeviceGetAttribute", ref(value), key, device)
        hardware[name] = value.value
    peaks(hardware)
    context, module = pointer(), pointer()
    call("cuDevicePrimaryCtxRetain", ref(context), device)
    stack.callback(call, "cuDevicePrimaryCtxRelease_v2", device)
    call("cuCtxSetCurrent", context)
    call("cuModuleLoadData", ref(module), binary)
    stack.callback(call, "cuModuleUnload", module)
    functions = [pointer(), pointer()]
    for function, name in zip(functions, (b"arithmetic", b"stream")):
        call("cuModuleGetFunction", ref(function), module, name)
    dst, src = pointer(), pointer()
    for buf in (dst, src):
        call("cuMemAlloc_v2", ref(buf), ctypes.c_size_t(size))
        stack.callback(call, "cuMemFree_v2", buf)
    data = random.Random(91).randbytes(size)
    call("cuMemcpyHtoD_v2", src, data, ctypes.c_size_t(size))
    args = (pointer * 2)(ctypes.addressof(dst), ctypes.addressof(src))

    def issue(action):
        start = time.perf_counter_ns()
        for func, count in zip(functions, actions[action]):
            for _ in range(count):
                call("cuLaunchKernel", func, threads // 256, 1, 1, 256, 1, 1, 0, None, args, None)
        call("cuCtxSynchronize")
        return start, time.perf_counter_ns()

    issue("mixed")
    observed = ctypes.create_string_buffer(size)
    call("cuMemcpyDtoH_v2", observed, dst, ctypes.c_size_t(size))
    if observed.raw != data:
        raise ValueError("Streaming copy verification failed")
    return luid.value, mask.value, issue, hardware, status


def directStart(pm):
    device, = records(pm, "device")
    start, = records(pm, "started")
    if (device["device"], device["subsystem"], device["driver"]) != ("2208", "39673842", "0020000000100680"):
        raise ValueError("Unexpected direct PM adapter")
    hz = int(start["qpc_hz"])
    first, last = int(start["started"]), int(start["qpc_end"])
    if hz <= 0 or first <= 0 or not 0 <= (last - first) * 1000 <= hz:
        raise ValueError("Invalid direct start bracket")
    return int(device["luid"], 16), hz, (first + last) * 10**9 // (2 * hz)


def trial(pm, worker, ordinal, direct=False):
    if pm.exists():
        raise ValueError("Start the worker before sampling with fresh output paths")
    binary, sass = assemble()
    print(instructionCounts(sass))
    with worker.open("x", encoding="utf-8") as file, ExitStack() as stack:
        luid, mask, issue, hardware, status = commands(stack, binary, ordinal)
        print("ready", flush=True)
        limit = time.monotonic() + 60
        while time.monotonic() < limit:
            header = pm.read_text(encoding="utf-8-sig") if pm.exists() else ""
            if (direct and records(header, "started")) or (not direct and len(records(header, "clock")) >= 2):
                break
            time.sleep(.025)
        else:
            raise TimeoutError("Missing sampler start")
        extra = {}
        if direct:
            adapter, hz, origin = directStart(header)
            if (luid, mask) != (adapter, 1) or hardware["pci"].lower() != "0000:03:00.0":
                raise ValueError("Direct PM device mismatch")
            warm = []
            while time.perf_counter_ns() < origin + 750_000_000:
                warm.append(issue("mixed"))
            if not warm or warm[-1][1] >= origin + 1_000_000_000:
                raise ValueError("Invalid warm-up window")
            extra = dict(qpcHz=hz, warmup=[len(warm), warm[0][0], warm[-1][1]])
        else:
            device, = records(header, "luid")
            if (luid, mask) != (int(device["luid"]), int(device["node_mask"])):
                raise ValueError("Device mismatch")
            origin = int(records(header, "clock")[1]["cupti_ns"])
        rows = []
        for i, action in enumerate(list(actions) * 10):
            target = origin + 1_010_000_000 + i * 100_000_000
            time.sleep(max(0, (target - time.perf_counter_ns()) / 10**9))
            if time.perf_counter_ns() > target + 50_000_000:
                raise ValueError("Missed worker deadline")
            rows.append([action, *issue(action), *status()])
        json.dump(dict(luid=luid, mask=mask, origin=origin, hardware=hardware, sass=sass, rows=rows,
                       sha256=hashlib.sha256(binary).hexdigest(), **extra), file)


def compare(pm, worker):
    device, start, samples = checkSamples(pm)
    if ((worker["luid"], worker["mask"]) != (int(device["luid"]), int(device["node_mask"]))
            or worker["origin"] != int(start["cupti_ns"])):
        raise ValueError("Different capture or device")
    hardware = worker["hardware"]
    adapter, = records(pm, "device")
    if (adapter["pci"].lower() != hardware["pci"].lower() or "name=NVIDIA GeForce RTX 3080 Ti " not in pm
            or records(pm, "chip") != [{"chip": "GA102"}]):
        raise ValueError("Unexpected adapter")
    return compareSamples(samples, worker)


def compareSamples(samples, worker):
    peak = peaks(worker["hardware"])
    counts = instructionCounts(worker["sass"])
    print("instructions/thread", counts)
    groups = {action: [] for action in actions}
    normalized = {action: [] for action in actions}
    for i, (action, row) in enumerate(zip(list(actions) * 10, worker["rows"], strict=True)):
        kind, first, last, polled, busy, sm, memory = row
        sample = samples[9 + i]
        if action != kind or not int(sample["begin_ns"]) <= first <= last < int(sample["end_ns"]):
            raise ValueError("Command outside scheduled sample")
        if polled < last or not 0 <= busy <= 100 or min(sm, memory) <= 0:
            raise ValueError("Invalid gauge or clock")
        duration = int(sample["end_ns"]) - int(sample["begin_ns"])
        totals = float(sample["instructions"]), float(sample["bytes"])
        groups[action].append(totals)
        normalized[action].append([n * 1e11 / (duration * scale) for n, scale in zip(totals, peak)])
    print("peak/s", peak)
    for action, ratios in normalized.items():
        print(action, "raw device %", [statistics.median(values) for values in zip(*ratios)])
    idle = [statistics.median(column) for column in zip(*groups["idle"])]
    print("idle", idle)
    result = {}
    for action, (arithmetic, stream) in list(actions.items())[1:]:
        instructions = threads * (arithmetic * counts["arithmetic"] + stream * counts["stream"])
        traffic = threads * (arithmetic * 4 + stream * 32)
        errors = []
        for column, baseline, reference in zip(zip(*groups[action]), idle, (instructions, traffic)):
            delta = [100 * ((number - baseline) / reference - 1) for number in column]
            errors.append((min(delta), statistics.median(delta), max(delta)))
        print(action, instructions, traffic, "instruction/byte errors % (min/median/max)", errors)
        result[action] = errors
    return result


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("pm", type=Path)
    parser.add_argument("worker", type=Path)
    parser.add_argument("--device", type=int, default=0)
    modes = parser.add_mutually_exclusive_group()
    modes.add_argument("--replay", action="store_true")
    modes.add_argument("--direct", action="store_true", help="synchronize with the standalone WDDM probe")
    options = parser.parse_args()
    if options.replay:
        compare(options.pm.read_text(encoding="utf-8-sig"), json.loads(options.worker.read_text(encoding="utf-8")))
    else:
        trial(options.pm, options.worker, options.device, options.direct)
