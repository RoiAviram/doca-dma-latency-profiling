# DOCA DMA Host Sample - Instrumented for Latency Profiling

A hands-on demonstration of **NVIDIA DOCA DMA** host-side setup, enhanced with 
sub-millisecond timing instrumentation to profile the PCIe memory-registration 
pipeline. Developed as part of an exploration into hardware acceleration and DPU programming.

---

## Background

NVIDIA's **BlueField DPU** (Data Processing Unit) connects to an x86/ARM host 
over PCIe. The DOCA DMA API lets the DPU **directly read host memory** over that 
PCIe link without the host CPU being involved in the data movement — a classic 
RDMA-style zero-copy transfer.

The overall flow has two sides:

| Side | Role |
|------|------|
| **Host** (this binary) | Allocates a buffer, registers it with DOCA mmap, exports a PCI descriptor so the DPU knows which memory to reach |
| **DPU** (separate binary) | Imports the descriptor, programs the BlueField DMA engine, and performs the actual memory copy |

This repository contains the **host side** only.

---

## What Was Instrumented and Why

All timing uses `clock_gettime(CLOCK_MONOTONIC)`, the POSIX-standard monotonic 
clock. It is the correct choice because:
- It is **unaffected by NTP or wall-clock adjustments** - no sudden jumps
- It has **nanosecond resolution** on Linux
- It is **async-signal-safe** (safe even in signal handlers)

### Measurement points

| Measurement | What it captures |
|-------------|-----------------|
| **`t_setup_start`** | Captured before `allocate_dma_host_resources()`. Anchors the total host setup time. |
| **`doca_mmap_export_pci` duration** | The most hardware-intensive host-side operation. This call drives the kernel driver to pin the buffer pages, populate IOMMU tables for PCIe access, and produce the opaque export descriptor. On real hardware this is the dominant latency term. |
| **`save_config_info_to_files` duration** | Time spent serialising the export descriptor and buffer metadata to disk. Pure I/O overhead, useful to distinguish from driver latency in a profile. |
| **Total setup time** | `t_setup_end − t_setup_start` - spans everything from resource allocation to files written. The single most useful number for end-to-end benchmarking. |

### Log output added

```
[INFO][DMA_COPY_HOST] Buffer prepared: 4.0 MB (4194304 bytes) at 0x7f3a2c000000
[INFO][DMA_COPY_HOST] doca_mmap_export_pci completed in 1.243 ms (desc_len=256 B)
[INFO][DMA_COPY_HOST] File export completed in 0.087 ms
[INFO][DMA_COPY_HOST] Total host setup time:  3.781 ms
[INFO][DMA_COPY_HOST] Host is READY -- export desc: /tmp/export_desc.bin | buffer info: /tmp/buffer_info.txt
```

*(Values shown are illustrative; actual numbers depend on system load and hardware.)*

---

## Hardware Requirement & Current State

> **This binary requires a physical NVIDIA BlueField DPU.**

The binary is developed and compiled inside an **NVIDIA DOCA 2.9.0 Docker 
container running on QEMU/ARM64 emulation** (WSL2 host). In this environment:

- ✅ The code **compiles cleanly** with zero warnings
- ✅ All DOCA library calls are correctly structured
- ✅ The instrumentation logic is fully testable at compile time
- ❌ Execution will fail at `allocate_dma_host_resources()` because there is no 
  PCIe device to open (`/dev/infiniband/` or equivalent will be absent)

This is expected and documented. The project goal is **demonstrating well-
structured, production-quality DOCA code** - not running a DMA transfer in 
emulation.

### On real hardware, the expected flow is:

1. Flash a BlueField-2/3 with the matching DOCA firmware
2. Run this host binary, providing the DPU's PCIe BDF (e.g. `03:00.0`) and a 
   buffer size
3. Copy the two generated files (`export_desc.bin`, `buffer_info.txt`) to the DPU 
   over SSH
4. Run the companion DPU binary on the BlueField
5. Press Enter on the host to release resources

---

## Build

```bash
# Inside the DOCA 2.9.0 container:
cd /doca_devel/samples/doca_dma/dma_copy_host
ninja -C build
```

Expected: clean compile, zero warnings, zero errors. The resulting binary is `build/doca_dma_copy_host`.

---

## Project Structure

```
dma_copy_host/
├── dma_copy_host_sample.c   ← Host-side DMA setup + timing instrumentation (modified)
├── dma_copy_host_main.c     ← Argument parsing and entry point (unchanged)
├── dma_common.h             ← Shared DOCA resource helpers (unchanged)
└── meson.build              ← Build system configuration (unchanged)
```

---

## Skills Demonstrated

- **NVIDIA DOCA SDK** - `doca_mmap`, `doca_mmap_export_pci`, `doca_dev`, resource 
  lifecycle management
- **POSIX real-time clocks** - `CLOCK_MONOTONIC` with nanosecond resolution, 
  correct elapsed-time arithmetic
- **PCIe / DMA architecture** - understanding of host-side memory pinning, IOMMU, 
  and descriptor-based DMA handoff
- **Professional C logging** - `DOCA_LOG_INFO`/`DOCA_LOG_ERR` with structured, 
  human-readable output
- **Error propagation patterns** - `DOCA_ERROR_PROPAGATE`, `goto`-based cleanup

---

## References

- [NVIDIA DOCA Documentation](https://docs.nvidia.com/doca/sdk/)
- [DOCA DMA Sample Guide](https://docs.nvidia.com/doca/sdk/doca-dma/index.html)
- [BlueField DPU Product Page](https://www.nvidia.com/en-us/networking/products/data-processing-unit/)
