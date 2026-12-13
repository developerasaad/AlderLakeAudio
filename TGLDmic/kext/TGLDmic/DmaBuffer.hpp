// Derived from TGLDmic: Copyright (c) 2026, Konstantinos (labrouss) and
// TGLDmic contributors. BSD-3-Clause; see TGLDmic/LICENSE.
// Modifications: Copyright (c) 2026 Asaad Khan. All rights reserved.
// See LICENSE and NOTICE at the repository root.
#pragma once
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IODMACommand.h>
#include <IOKit/IOMapper.h>
#include <IOKit/IOLib.h>
#include <IOKit/pci/IOPCIDevice.h>
#include <pexpert/pexpert.h>
#include "EnhancedChecks.hpp"
#include "DmaSg.hpp"

// One DMA-able buffer as the HDA controller sees it: below 4 GB (the SOF page
// table packs 20-bit page numbers), addressed by IOVA so it works with VT-d on
// or off, and described as a list of bus segments (DmaSg::List).
//
// asked for kIOMemoryPhysicallyContiguous, which XNU serves with
// kmem_alloc_contig below 4 GB; on the MSI (no IOMMU, DisableIoMapper) a
// 128-page request failed after some uptime ("vm_page_find_contiguous(num=128,
// low=1048575): found 0 pages") and every later start failed in the DSP boot.
// Without the flag, IOBufferMemoryDescriptor with a 32-bit physical mask takes
// wired pages from the low-memory pool one by one (KMA_LOMEM,
// xnu-11417 IOKernelAllocateWithPhysicalRestrict). The kernel virtual mapping
// is still one range, so memcpy/bzero and the HAL's user mapping of the ring
// are unchanged. `maxSegments` bounds the discontiguous runs; single-page
// buffers (BDLs, page table) pass 1 and so keep one contiguous segment.
struct DmaBuffer {
    IOBufferMemoryDescriptor *mem {nullptr};
    IODMACommand *cmd {nullptr};
    uint8_t *virt {nullptr};
    uint64_t iova {0};               // bus address of byte 0 (first segment)
    size_t size {0};
    DmaSg::List list {nullptr, 0, 0, 0};
    bool prepared {false};

    // How the controller addresses memory: IOVA from the device's mapper, or from the system
    // mapper when the device has none (Tahoe + HDAUniversal; a v0.4.7 test proved physical
    // addresses do not work there: DMA fetched nothing). tgldmicdma=2 forces physical for testing.
    enum Mode { kAuto = 0, kForceMapped = 1, kForcePhysical = 2 };
    bool physical {false};
    static constexpr mach_vm_address_t kPhysMask = 0x00000000FFFFF000ULL;

    static int modeArg() {
        int v = 0;
        return PE_parse_boot_argn("tgldmicdma", &v, sizeof(v)) ? v : kAuto;
    }

    uint32_t segments() const { return list.count; }

    bool alloc(IOPCIDevice *pci, size_t bytes, uint32_t maxSegments = 1) {
        release();
        if (!bytes || !maxSegments || maxSegments > DmaSg::kMaxSegments) return false;
        size = round_page(bytes);
        list.seg = static_cast<DmaSg::Segment *>(IOMalloc(sizeof(DmaSg::Segment) * maxSegments));
        if (!list.seg) { size = 0; return false; }
        list.cap = maxSegments;
        DmaSg::reset(list);
        IOMapper *mapper = IOMapper::copyMapperForDevice(pci);
        int mode = modeArg();
        physical = (mode == kForcePhysical);
        IOOptionBits opts = kIODirectionInOut | (physical ? kIOMemoryMapperNone : 0);
        mem = IOBufferMemoryDescriptor::inTaskWithPhysicalMask(kernel_task, opts, size, kPhysMask);
        if (!mem || mem->prepare() != kIOReturnSuccess) { OSSafeReleaseNULL(mapper); release(); return false; }
        prepared = true;
        virt = static_cast<uint8_t *>(mem->getBytesNoCopy());
        if (!virt) { OSSafeReleaseNULL(mapper); release(); return false; }
        bzero(virt, size);
        bool ok = physical ? collectPhysical() : collectMapped(mapper);
        OSSafeReleaseNULL(mapper);
        if (!ok || list.total != size || !DmaSg::pageAligned(list)) { release(); return false; }
        iova = list.seg[0].addr;
        return true;
    }

    // Push CPU-written data to RAM: the controller may DMA without snooping the CPU caches.
    void sync() {
        if (mem) mem->performOperation(kIOMemoryIncoherentIOFlush, 0, size);
        if (cmd) cmd->synchronize(kIODirectionOut);
    }
    // Drop stale cache lines before the CPU reads data the controller wrote.
    void invalidate() { if (mem) mem->performOperation(kIOMemoryIncoherentIOFlush, 0, size); }

    void release() {
        if (cmd) { cmd->clearMemoryDescriptor(true); OSSafeReleaseNULL(cmd); }
        if (mem) { if (prepared) mem->complete(); OSSafeReleaseNULL(mem); }
        if (list.seg) IOFree(list.seg, sizeof(DmaSg::Segment) * list.cap);
        list = DmaSg::List{nullptr, 0, 0, 0};
        virt = nullptr; iova = 0; size = 0; physical = false; prepared = false;
    }

private:
    bool collectPhysical() {
        for (IOByteCount off = 0; off < size;) {
            IOByteCount len = 0;
            const addr64_t a = mem->getPhysicalSegment(off, &len, kIOMemoryMapperNone);
            if (!a || !len) return false;
            if (len > size - off) len = size - off;
            if (DmaSg::append(list, a, len) != DmaSg::Error::None) return false;
            off += len;
        }
        return true;
    }

    bool collectMapped(IOMapper *mapper) {
        cmd = IODMACommand::withSpecification(kIODMACommandOutputHost64, 32, 0,
                  IODMACommand::kMapped, 0, 1, mapper, nullptr);
        if (!cmd || cmd->setMemoryDescriptor(mem, true) != kIOReturnSuccess) return false;
        UInt64 off = 0;
        while (off < size) {
            const UInt64 at = off;
            IODMACommand::Segment64 seg {};
            UInt32 n = 1;
            if (cmd->gen64IOVMSegments(&off, &seg, &n) != kIOReturnSuccess || n != 1 || !seg.fLength ||
                off <= at || seg.fLength > size - at) return false;
            // Without an IOMMU the bus address must be the page's own physical
            // address. Anything else would be an IODMACommand bounce page: the
            // controller would write capture data there and the HAL, which maps
            // the buffer itself, would never see it.
            if (!mapper)
                for (UInt64 o = 0; o < seg.fLength; o += DmaSg::kPageBytes)
                    if (mem->getPhysicalSegment(at + o, nullptr, kIOMemoryMapperNone) != seg.fIOVMAddr + o) return false;
            if (DmaSg::append(list, seg.fIOVMAddr, seg.fLength) != DmaSg::Error::None) return false;
        }
        return true;
    }
};
