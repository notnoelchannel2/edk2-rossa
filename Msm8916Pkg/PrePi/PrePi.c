/** @file

  Copyright (c) 2011-2017, ARM Limited. All rights reserved.

  SPDX-License-Identifier: BSD-2-Clause-Patent

**/

#include <PiPei.h>

#include <Library/CacheMaintenanceLib.h>
#include <Library/DebugAgentLib.h>
#include <Library/PrePiLib.h>
#include <Library/PrintLib.h>
#include <Library/PrePiHobListPointerLib.h>
#include <Library/TimerLib.h>
#include <Library/PerformanceLib.h>

#include <Ppi/GuidedSectionExtraction.h>
#include <Ppi/ArmMpCoreInfo.h>
#include <Ppi/SecPerformance.h>

#include "PrePi.h"
#include "MDPRegs.h"
#include <Library/FwLog.h>

#define IS_XIP()  (((UINT64)FixedPcdGet64 (PcdFdBaseAddress) > mSystemMemoryEnd) ||\
                  ((FixedPcdGet64 (PcdFdBaseAddress) + FixedPcdGet32 (PcdFdSize)) <= FixedPcdGet64 (PcdSystemMemoryBase)))

UINT64  mSystemMemoryEnd = FixedPcdGet64 (PcdSystemMemoryBase) +
                           FixedPcdGet64 (PcdSystemMemorySize) - 1;

/* Device tree address the bootloader passed in x0, saved by _ModuleEntryPoint */
UINT64  mBootFdtAddress = 0;

UINTN Width = FixedPcdGet32(PcdMipiFrameBufferWidth);
UINTN Height = FixedPcdGet32(PcdMipiFrameBufferHeight);
UINTN Bpp = FixedPcdGet32(PcdMipiFrameBufferPixelBpp);
UINTN FbAddr = FixedPcdGet32(PcdMipiFrameBufferAddress);

VOID
PaintScreen(
  IN  UINTN   BgColor
)
{
  // Code from FramebufferSerialPortLib
	char* Pixels = (void*)FbAddr;

	// Set color.
	for (UINTN i = 0; i < Width; i++)
	{
		for (UINTN j = 0; j < Height; j++)
		{
			// Set pixel bit
			for (UINTN p = 0; p < (Bpp / 8); p++)
			{
				*Pixels = (unsigned char)BgColor;
				BgColor = BgColor >> 8;
				Pixels++;
			}
		}
	}
}

/*
 * The bootloader (stock aboot / lk2nd) leaves the DSI panel running in
 * continuous splash mode from one MDP source pipe. Re-point that pipe at our
 * framebuffer in 32bpp ARGB8888 with the stride of PcdMipiFrameBufferWidth.
 *
 * The scanout address is programmed explicitly instead of trusting the
 * bootloader to have used PcdMipiFrameBufferAddress: the Samsung bootloaders
 * keep their splash at 0x83000000 (cont_splash_mem), which is ordinary RAM in
 * our memory map.
 *
 * Every pipe that is staged on mixer 0 or still has a scanout address is
 * re-pointed (lk2nd's cont-splash code picks the first pipe with a non-zero
 * SRC0_ADDR, so the two always agree). Video mode panels latch the new pipe
 * state on the next vsync after CTL_FLUSH.
 *
 * Command mode panels (CTL_TOP MODE_SEL) only get a new frame when CTL_START
 * is kicked; lk2nd does that on every console update, so without it the
 * screen keeps showing lk2nd's last frame forever. Turn on ping-pong
 * autorefresh instead, exactly like lk2nd's "lk2nd.pass-simplefb=autorefresh"
 * (lk2nd/display/cont-splash/refresh.c, mdp5_enable_auto_refresh()).
 */
typedef struct {
  UINT32  Base;
  UINT32  StageShift;
  UINT32  FlushBit;
} MDP_PIPE_INFO;

STATIC CONST MDP_PIPE_INFO mMdpPipes[] = {
  { MDP_VP_0_RGB_0_BASE, CTL_LAYER_RGB0_SHIFT, CTL_FLUSH_RGB0 },  /* lk default */
  { MDP_VP_0_RGB_1_BASE, CTL_LAYER_RGB1_SHIFT, CTL_FLUSH_RGB1 },
  { MDP_VP_0_VIG_0_BASE, CTL_LAYER_VIG0_SHIFT, CTL_FLUSH_VIG0 },
  { MDP_VP_0_DMA_0_BASE, CTL_LAYER_DMA0_SHIFT, CTL_FLUSH_DMA0 },
};

STATIC
VOID
MdpProgramPipe (
  IN CONST MDP_PIPE_INFO  *Pipe
  )
{
  /* Switch to 32bpp argb8888 at our address and stride */
  MmioWrite32 (Pipe->Base + PIPE_SSPP_SRC0_ADDR, (UINT32)FbAddr);
  MmioWrite32 (Pipe->Base + PIPE_SSPP_SRC_FORMAT, 0x000236FF);
  MmioWrite32 (Pipe->Base + PIPE_SSPP_SRC_UNPACK_PATTERN, 0x03020001);
  MmioWrite32 (Pipe->Base + PIPE_SSPP_SRC_YSTRIDE, (UINT32)(Width * (Bpp / 8)));
}

STATIC
VOID
SetupScanout (
  VOID
  )
{
  UINT32  Layer;
  UINT32  Flush = 0;
  UINT32  VsyncCount;
  UINTN   Index;

  Layer = MmioRead32 (MDP_CTL_0_BASE + CTL_LAYER_0);
  for (Index = 0; Index < ARRAY_SIZE (mMdpPipes); Index++) {
    if (((Layer >> mMdpPipes[Index].StageShift) & 0x7) != 0 ||
        MmioRead32 (mMdpPipes[Index].Base + PIPE_SSPP_SRC0_ADDR) != 0) {
      MdpProgramPipe (&mMdpPipes[Index]);
      Flush |= mMdpPipes[Index].FlushBit;
    }
  }

  /* Nothing looks active: fall back to RGB0 */
  if (Flush == 0) {
    MdpProgramPipe (&mMdpPipes[0]);
    Flush = mMdpPipes[0].FlushBit;
  }

  MmioWrite32 (MDP_CTL_0_BASE + CTL_FLUSH, Flush);

  if ((MmioRead32 (MDP_CTL_0_BASE + CTL_TOP) & CTL_TOP_MODE_SEL_CMD) != 0 &&
      (MmioRead32 (MDP_PP_0_BASE + PP_AUTOREFRESH_CONFIG) & PP_AUTOREFRESH_EN) == 0) {
    VsyncCount = 19200000 / (UINT32)(Height * 60); /* 60 fps from the 19.2 MHz XO */
    MmioWrite32 (MDP_PP_0_BASE + PP_SYNC_CONFIG_VSYNC, VsyncCount | PP_SYNC_VSYNC_COUNTER_EN);
    MmioWrite32 (MDP_PP_0_BASE + PP_AUTOREFRESH_CONFIG, PP_AUTOREFRESH_EN | 1);
    MmioWrite32 (MDP_CTL_0_BASE + CTL_START, 1);
  }
}

/*
 * Optional sign of life (PcdBootBuzz): a short buzz as soon as the firmware
 * starts, before anything touches the display, so "the screen didn't
 * change" can be told apart from "the firmware never ran". The MMU is still
 * off here, so the TLMM is written directly; the generic timer gives the
 * delay.
 */
#define TLMM_CFG(n)        (FixedPcdGet64 (PcdGpioTlmmBaseAddress) + \
                            FixedPcdGet64 (PcdGpioTlmmCtlOffset) + \
                            (n) * FixedPcdGet64 (PcdGpioTlmmCtlElementSize))
#define TLMM_IN_OUT(n)     (FixedPcdGet64 (PcdGpioTlmmBaseAddress) + \
                            FixedPcdGet64 (PcdGpioTlmmIoOffset) + \
                            (n) * FixedPcdGet64 (PcdGpioTlmmIoElementSize))
#define MOTOR_GPIO_NONE    0xFFFFFFFF

STATIC
VOID
TlmmOutput (
  IN UINT32   Gpio,
  IN BOOLEAN  High
  )
{
  MmioWrite32 (TLMM_IN_OUT (Gpio), High ? BIT1 : 0);
  MmioWrite32 (TLMM_CFG (Gpio), BIT9); /* GPIO function, no pull, 2 mA, OE */
}

STATIC
VOID
DelayMs (
  IN UINTN  Ms
  )
{
  UINT64  Freq;
  UINT64  Start;
  UINT64  Now;

  __asm__ volatile ("mrs %0, cntfrq_el0" : "=r" (Freq));
  if (Freq == 0) {
    Freq = 19200000;
  }
  __asm__ volatile ("isb; mrs %0, cntpct_el0" : "=r" (Start) :: "memory");
  do {
    __asm__ volatile ("isb; mrs %0, cntpct_el0" : "=r" (Now) :: "memory");
  } while ((Now - Start) < (Freq / 1000) * Ms);
}

STATIC
VOID
BootBuzz (
  VOID
  )
{
  UINT32 Enable = FixedPcdGet32 (PcdMotorEnableGpio);
  UINT32 Pwm    = FixedPcdGet32 (PcdMotorPwmGpio);

  if (!FixedPcdGetBool (PcdBootBuzz) || Enable == MOTOR_GPIO_NONE) {
    return;
  }

  if (Pwm != MOTOR_GPIO_NONE) {
    TlmmOutput (Pwm, TRUE);
  }
  TlmmOutput (Enable, TRUE);
  DelayMs (150);
  TlmmOutput (Enable, FALSE);
}

/* Unconditional progress line on the screen (RELEASE builds too) */
STATIC
VOID
PrePiMarker (
  IN CONST CHAR8  *Text
  )
{
  SerialPortWrite ((UINT8 *)Text, AsciiStrLen (Text));
}

EFI_STATUS
GetPlatformPpi (
  IN  EFI_GUID  *PpiGuid,
  OUT VOID      **Ppi
  )
{
  UINTN                   PpiListSize;
  UINTN                   PpiListCount;
  EFI_PEI_PPI_DESCRIPTOR  *PpiList;
  UINTN                   Index;

  PpiListSize = 0;
  ArmPlatformGetPlatformPpiList (&PpiListSize, &PpiList);
  PpiListCount = PpiListSize / sizeof (EFI_PEI_PPI_DESCRIPTOR);
  for (Index = 0; Index < PpiListCount; Index++, PpiList++) {
    if (CompareGuid (PpiList->Guid, PpiGuid) == TRUE) {
      *Ppi = PpiList->Ppi;
      return EFI_SUCCESS;
    }
  }

  return EFI_NOT_FOUND;
}

VOID
PrePiMain (
  IN  UINTN   UefiMemoryBase,
  IN  UINTN   StacksBase,
  IN  UINT64  StartTimeStamp
  )
{
  EFI_HOB_HANDOFF_INFO_TABLE  *HobList;
  ARM_MP_CORE_INFO_PPI        *ArmMpCoreInfoPpi;
  UINTN                       ArmCoreCount;
  ARM_CORE_INFO               *ArmCoreInfoTable;
  EFI_STATUS                  Status;
  CHAR8                       Buffer[100];
  UINTN                       CharCount;
  UINTN                       StacksSize;
  FIRMWARE_SEC_PERFORMANCE    Performance;

  // If ensure the FD is either part of the System Memory or totally outside of the System Memory (XIP)
  ASSERT (
    IS_XIP () ||
    ((FixedPcdGet64 (PcdFdBaseAddress) >= FixedPcdGet64 (PcdSystemMemoryBase)) &&
     ((UINT64)(FixedPcdGet64 (PcdFdBaseAddress) + FixedPcdGet32 (PcdFdSize)) <= (UINT64)mSystemMemoryEnd))
    );

  // Sign of life before touching the display (PcdBootBuzz)
  BootBuzz();

  // Flush FrameBuffer
  PaintScreen(0);

  // Take over the panel the bootloader left running
  SetupScanout();

  // Initialize the architecture specific bits
  ArchInitialize ();

  // Initialize the Serial Port, start this boot's firmware log
  FwLogReset ();
  SerialPortInitialize ();
  CharCount = AsciiSPrint (
                Buffer,
                sizeof (Buffer),
                "UEFI firmware (version %s built at %a on %a)\n\r",
                (CHAR16 *)PcdGetPtr (PcdFirmwareVersionString),
                __TIME__,
                __DATE__
                );
  SerialPortWrite ((UINT8 *)Buffer, CharCount);

  // Initialize the Debug Agent for Source Level Debugging
  InitializeDebugAgent (DEBUG_AGENT_INIT_POSTMEM_SEC, NULL, NULL);
  SaveAndSetDebugTimerInterrupt (TRUE);

  // Declare the PI/UEFI memory region
  HobList = HobConstructor (
              (VOID *)UefiMemoryBase,
              FixedPcdGet32 (PcdSystemMemoryUefiRegionSize),
              (VOID *)UefiMemoryBase,
              (VOID *)StacksBase // The top of the UEFI Memory is reserved for the stacks
              );
  PrePeiSetHobList (HobList);

  PrePiMarker ("PrePi: HOB list ready, setting up memory\n\r");

  // Initialize MMU and Memory HOBs (Resource Descriptor HOBs)
  Status = MemoryPeim (UefiMemoryBase, FixedPcdGet32 (PcdSystemMemoryUefiRegionSize));
  ASSERT_EFI_ERROR (Status);

  // Create the Stacks HOB (reserve the memory for all stacks)
  if (ArmIsMpCore ()) {
    StacksSize = PcdGet32 (PcdCPUCorePrimaryStackSize) +
                 ((FixedPcdGet32 (PcdCoreCount) - 1) * FixedPcdGet32 (PcdCPUCoreSecondaryStackSize));
  } else {
    StacksSize = PcdGet32 (PcdCPUCorePrimaryStackSize);
  }

  BuildStackHob (StacksBase, StacksSize);

  PrePiMarker ("PrePi: MMU on, GIC\n\r");

  // Initialize QGIC
  Status = QGicPeim();

  if (EFI_ERROR(Status)) {
    DEBUG((EFI_D_ERROR, "Failed to configure GIC\n"));
    CpuDeadLoop();
  }

  // TODO: Call CpuPei as a library
  BuildCpuHob (ArmGetPhysicalAddressBits (), PcdGet8 (PcdPrePiCpuIoSize));

  if (ArmIsMpCore ()) {
    // Only MP Core platform need to produce gArmMpCoreInfoPpiGuid
    Status = GetPlatformPpi (&gArmMpCoreInfoPpiGuid, (VOID **)&ArmMpCoreInfoPpi);

    // On MP Core Platform we must implement the ARM MP Core Info PPI (gArmMpCoreInfoPpiGuid)
    ASSERT_EFI_ERROR (Status);

    // Build the MP Core Info Table
    ArmCoreCount = 0;
    Status       = ArmMpCoreInfoPpi->GetMpCoreInfo (&ArmCoreCount, &ArmCoreInfoTable);
    if (!EFI_ERROR (Status) && (ArmCoreCount > 0)) {
      // Build MPCore Info HOB
      BuildGuidDataHob (&gArmMpCoreInfoGuid, ArmCoreInfoTable, sizeof (ARM_CORE_INFO) * ArmCoreCount);
    }
  }

  // Store timer value logged at the beginning of firmware image execution
  Performance.ResetEnd = GetTimeInNanoSecond (StartTimeStamp);

  // Build SEC Performance Data Hob
  BuildGuidDataHob (&gEfiFirmwarePerformanceGuid, &Performance, sizeof (Performance));

  // Set the Boot Mode
  SetBootMode (ArmPlatformGetBootMode ());

  PrePiMarker ("PrePi: platform init\n\r");

  // Initialize Platform HOBs (CpuHob and FvHob)
  Status = PlatformPeim ();
  ASSERT_EFI_ERROR (Status);

  // Now, the HOB List has been initialized, we can register performance information
  PERF_START (NULL, "PEI", NULL, StartTimeStamp);

  // SEC phase needs to run library constructors by hand.
  ProcessLibraryConstructorList ();

  PrePiMarker ("PrePi: decompressing FV\n\r");

  // Assume the FV that contains the SEC (our code) also contains a compressed FV.
  Status = DecompressFirstFv ();
  ASSERT_EFI_ERROR (Status);
  if (EFI_ERROR (Status)) {
    PrePiMarker ("PrePi: FV decompression FAILED\n\r");
  }

  PrePiMarker ("PrePi: starting DXE core\n\r");

  // Load the DXE Core and transfer control to it
  Status = LoadDxeCoreFromFv (NULL, 0);
  ASSERT_EFI_ERROR (Status);
  PrePiMarker ("PrePi: loading the DXE core FAILED\n\r");
}

VOID
CEntryPoint (
  IN  UINTN  MpId,
  IN  UINTN  UefiMemoryBase,
  IN  UINTN  StacksBase
  )
{
  UINT64  StartTimeStamp;

  // Initialize the platform specific controllers
  ArmPlatformInitialize (MpId);

  if (ArmPlatformIsPrimaryCore (MpId) && PerformanceMeasurementEnabled ()) {
    // Initialize the Timer Library to setup the Timer HW controller
    TimerConstructor ();
    // We cannot call yet the PerformanceLib because the HOB List has not been initialized
    StartTimeStamp = GetPerformanceCounter ();
  } else {
    StartTimeStamp = 0;
  }

  // Data Cache enabled on Primary core when MMU is enabled.
  ArmDisableDataCache ();
  // Invalidate instruction cache
  ArmInvalidateInstructionCache ();
  // Enable Instruction Caches on all cores.
  ArmEnableInstructionCache ();

  // Define the Global Variable region when we are not running in XIP
  if (!IS_XIP ()) {
    if (ArmPlatformIsPrimaryCore (MpId)) {
      if (ArmIsMpCore ()) {
        // Signal the Global Variable Region is defined (event: ARM_CPU_EVENT_DEFAULT)
        ArmCallSEV ();
      }
    } else {
      // Wait the Primary core has defined the address of the Global Variable region (event: ARM_CPU_EVENT_DEFAULT)
      ArmCallWFE ();
    }
  }

  // If not primary Jump to Secondary Main
  if (ArmPlatformIsPrimaryCore (MpId)) {
    InvalidateDataCacheRange (
      (VOID *)UefiMemoryBase,
      FixedPcdGet32 (PcdSystemMemoryUefiRegionSize)
      );

    // Goto primary Main.
    PrimaryMain (UefiMemoryBase, StacksBase, StartTimeStamp);
  } else {
    SecondaryMain (MpId);
  }

  // DXE Core should always load and never return
  ASSERT (FALSE);
}
