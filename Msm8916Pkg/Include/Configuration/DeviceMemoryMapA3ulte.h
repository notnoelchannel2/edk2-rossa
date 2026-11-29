/*
 * Memory map for the Samsung Galaxy A3 2015 (a3ulte / a3lte, SM-A300F/FU).
 * Included from DeviceMemoryMap.h when MSM8916_DEVICE_A3ULTE is defined.
 *
 * RAM: the SM-A300FU has 1.5 GB as two 768 MB ranks, laid out like on the
 * J5 (see the default DeviceMemoryMap.h): 0x80000000-0xAFFFFFFF and
 * 0xC0000000-0xEFFFFFFF. 0xB0000000-0xBFFFFFFF is a hole that mirrors lower
 * RAM (confirmed with a RAM probe on a real A300FU), and Samsung's bootloader
 * puts sec_log at 0xAFE00000, the top of the first rank.
 *
 * Only the low 512 MB is assumed (PcdSystemMemorySize, UEFI region at
 * 0x98000000-0x9FFFFFFF), so 1 GB variants boot too. Everything above is
 * AddMemProbe: MemoryInitPeiLib adds a block only if RAM really answers at
 * its start and it doesn't mirror lower RAM.
 *
 * Reserved regions, cross-checked against:
 *   - mainline msm8916-samsung-a2015-common.dtsi (msm8916-mainline 6.12.1):
 *       tz-apps@85500000   0x00B00000 no-map (Samsung firmware modifications)
 *       mpss_mem           0x86800000 + 0x05400000
 *   - mainline msm8916.dtsi: tz-apps@86000000, smem@86300000, hyp@86400000,
 *     tz@86500000, reserved@86680000 (no-map), rmtfs@86700000, rfsa@867e0000,
 *     and wcnss/venus/mba allocated dynamically after MPSS inside
 *     0x86800000-0x8E800000 (alloc-ranges).
 *
 * The Samsung TZ carve-out is the same as on the J5 (0x85500000+0xB00000),
 * the 1 GB top end is the same as on rossa. MPSS + WCNSS + Venus + MBA are
 * kept inside the same 0x86700000-0x8D300000 block used by the other
 * targets (MPSS 0x86800000-0x8BC00000, then 0x600000 WCNSS, 0x500000 Venus,
 * 0x100000 MBA = 0x8CD00000 < 0x8D300000).
 *
 * The UEFI region (stacks + HOBs, PcdSystemMemoryUefiRegionSize = 128 MB)
 * sits at the top of PcdSystemMemorySize, i.e. 0x98000000-0x9FFFFFFF, which
 * must stay inside a fixed (not probed) "RAM Partition" below.
 */

#ifndef _DEVICE_MEMORY_MAP_A3ULTE_H_
#define _DEVICE_MEMORY_MAP_A3ULTE_H_

static ARM_MEMORY_REGION_DESCRIPTOR_EX gDeviceMemoryDescriptorEx[] = {
    /* Name               Address     Length      HobOption        ResourceAttribute    ArmAttributes
                                                          ResourceType          MemoryType */

    /* DDR Regions */
    {"Peripherals",       0x00000000, 0x80000000, AddMem, MEM_RES, UNCACHEABLE,  RtCode, NS_DEVICE},

    {"RAM Partition",     0x80000000, 0x00080000, AddMem, SYS_MEM, SYS_MEM_CAP, Conv,   WRITE_BACK_XN},
    {"UEFI FD",           0x80080000, 0x00200000, AddMem, SYS_MEM, SYS_MEM_CAP, BsCode, WRITE_BACK},
    {"RAM Partition",     0x80280000, 0x00080000, AddMem, SYS_MEM, SYS_MEM_CAP, Conv,   WRITE_BACK_XN},
    {"MPPark Code",       0x80300000, 0x00040000, AddMem, MEM_RES, UNCACHEABLE, RtCode, UNCACHED_UNBUFFERED},
    {"HLOS 2",            0x80340000, 0x00040000, AddMem, SYS_MEM, SYS_MEM_CAP, BsData, UNCACHED_UNBUFFERED},
    /* Unused Lumia leftovers: keep them out of the way, but not as runtime memory.
     * AArch64 runtime regions must be 64K aligned or ExitBootServices fails. */
    {"FBPT Payload",      0x80380000, 0x00001000, AddMem, SYS_MEM, SYS_MEM_CAP, Reserv, UNCACHED_UNBUFFERED},
    {"DBG2",              0x80381000, 0x00004000, AddMem, SYS_MEM, SYS_MEM_CAP, LdData, UNCACHED_UNBUFFERED},
    {"Capsule Header",    0x80385000, 0x00001000, AddMem, SYS_MEM, SYS_MEM_CAP, Reserv, UNCACHED_UNBUFFERED},
    {"TPM Control Area",  0x80386000, 0x00003000, AddMem, SYS_MEM, SYS_MEM_CAP, Reserv, UNCACHED_UNBUFFERED},
    {"RAM Partition",     0x80389000, 0x00005000, AddMem, SYS_MEM, SYS_MEM_CAP, Conv,   WRITE_BACK_XN},
    {"Reser. Uncached0",  0x8038E000, 0x00072000, AddMem, SYS_MEM, SYS_MEM_CAP, BsData, UNCACHED_UNBUFFERED},
    {"RAM Partition",     0x80400000, 0x00840000, AddMem, SYS_MEM, SYS_MEM_CAP, Conv,   WRITE_BACK_XN},
    {"CPU Vectors",       0x80C40000, 0x00010000, AddMem, SYS_MEM, SYS_MEM_CAP, BsCode, WRITE_BACK},
    {"Reser. Cached 0",   0x80C50000, 0x000B0000, AddMem, SYS_MEM, SYS_MEM_CAP, BsData, WRITE_BACK},
    /* 0x80D00000-0x85500000. Includes the stock splash buffer at 0x83000000;
     * PrePi moves scanout to "Display Reserved" before anything lands here. */
    {"RAM Partition",     0x80D00000, 0x04800000, AddMem, SYS_MEM, SYS_MEM_CAP, Conv,   WRITE_BACK_XN},
    /* Samsung TZ modifications (A3/A5 2015): tz-apps@85500000 no-map in mainline */
    {"Samsung TZ Apps",   0x85500000, 0x00B00000, AddMem, MEM_RES, UNCACHEABLE, Reserv, NS_DEVICE},
    {"TZ Apps",           0x86000000, 0x00300000, AddMem, SYS_MEM, SYS_MEM_CAP, Reserv, NS_DEVICE},
    {"SMEM",              0x86300000, 0x00100000, AddMem, MEM_RES, UNCACHEABLE, Reserv, UNCACHED_UNBUFFERED},
    {"TZ/HYP",            0x86400000, 0x00280000, AddMem, SYS_MEM, SYS_MEM_CAP, Reserv, NS_DEVICE},
    /* reserved@86680000 is no-map in mainline msm8916.dtsi, not usable RAM */
    {"Reserved",          0x86680000, 0x00080000, AddMem, MEM_RES, UNCACHEABLE, Reserv, NS_DEVICE},
    /* rmtfs/rfsa 0x86700000, MPSS 0x86800000-0x8BC00000, then WCNSS, Venus
     * and MBA, with spare room up to 0x8D300000 */
    {"MPSS/EFS/DHMS/PIL", 0x86700000, 0x06C00000, AddMem, SYS_MEM, SYS_MEM_CAP, Reserv, NS_DEVICE},
    {"RAM Partition",     0x8D300000, 0x00D00000, AddMem, SYS_MEM, SYS_MEM_CAP, Conv,   WRITE_BACK_XN},
    /* Scanout buffer: PcdMipiFrameBufferAddress, 540x960x4 = ~2 MB used */
    {"Display Reserved",  0x8E000000, 0x00800000, AddMem, MEM_RES, WRITE_THROUGH,MaxMem, WRITE_THROUGH},
    /* Up to 512 MB. Top 128 MB (0x98000000+) is the UEFI region. */
    {"RAM Partition",     0x8E800000, 0x11800000, AddMem, SYS_MEM, SYS_MEM_CAP, Conv,   WRITE_BACK_XN},
    /* Only if present (see above). Samsung's sec_log/sec_dbg buffers at
     * 0xAFE00000 only matter to Android. */
    {"RAM Probe Rank0",   0xA0000000, 0x10000000, AddMemProbe, SYS_MEM, SYS_MEM_CAP, Conv, WRITE_BACK_XN},
    /* Hole on 2x768 MB parts (mirrors), real RAM on contiguous 1 GB parts */
    {"RAM Probe Hole",    0xB0000000, 0x10000000, AddMemProbe, SYS_MEM, SYS_MEM_CAP, Conv, WRITE_BACK_XN},
    /* Second 768 MB rank of the 1.5 GB A300FU */
    {"RAM Probe Rank1",   0xC0000000, 0x30000000, AddMemProbe, SYS_MEM, SYS_MEM_CAP, Conv, WRITE_BACK_XN},

    /* Terminator for MMU */
    {"Terminator", 0, 0, 0, 0, 0, 0, 0}};

#endif /* _DEVICE_MEMORY_MAP_A3ULTE_H_ */
