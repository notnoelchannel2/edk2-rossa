/** @file
 *
 *  Copyright (c) 2011-2014, ARM Limited. All rights reserved.
 *  Copyright (c) 2014, Linaro Limited. All rights reserved.
 *
 *  This program and the accompanying materials
 *  are licensed and made available under the terms and conditions of the BSD
 *License which accompanies this distribution.  The full text of the license may
 *be found at http://opensource.org/licenses/bsd-license.php
 *
 *  THE PROGRAM IS DISTRIBUTED UNDER THE BSD LICENSE ON AN "AS IS" BASIS,
 *  WITHOUT WARRANTIES OR REPRESENTATIONS OF ANY KIND, EITHER EXPRESS OR
 *IMPLIED.
 *
 **/

#include <PiPei.h>

#include <Library/DebugLib.h>
#include <Library/HobLib.h>
#include <Library/IoLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/PcdLib.h>
#include <Library/PrintLib.h>
#include <Library/SerialPortLib.h>
#include <Library/Msm8916CpuClock.h>

#define MOTOR_GPIO_NONE   0xFFFFFFFF
#define TLMM_CFG(n)       (FixedPcdGet64(PcdGpioTlmmBaseAddress) + \
                           FixedPcdGet64(PcdGpioTlmmCtlOffset) + \
                           (n) * FixedPcdGet64(PcdGpioTlmmCtlElementSize))
#define TLMM_IN_OUT(n)    (FixedPcdGet64(PcdGpioTlmmBaseAddress) + \
                           FixedPcdGet64(PcdGpioTlmmIoOffset) + \
                           (n) * FixedPcdGet64(PcdGpioTlmmIoElementSize))
#define TLMM_CFG_OE       (1U << 9)
#define TLMM_CFG_DRV_2MA  (0U << 6)
#define TLMM_OUT_HIGH     (1U << 1)

STATIC VOID
TlmmOutput (
  IN UINT32   Gpio,
  IN BOOLEAN  High
  )
{
  /* Set the level first so the pin doesn't glitch when the output turns on */
  MmioWrite32(TLMM_IN_OUT(Gpio), High ? TLMM_OUT_HIGH : 0);
  /* GPIO function 0, no pull, 2 mA, output enable */
  MmioWrite32(TLMM_CFG(Gpio), TLMM_CFG_OE | TLMM_CFG_DRV_2MA);
}

/*
 * Vibration motor with a PWM input (Galaxy A3 2015): park the haptic driver
 * with the enable line low and the PWM line at a constant 100% duty, so
 * switching PcdMotorEnableGpio alone turns the motor on and off, for the
 * firmware's diagnostics and for OS drivers (rossakeys.sys) that only know
 * a single motor GPIO.
 */
STATIC VOID
MotorInit (
  VOID
  )
{
  UINT32 Enable = FixedPcdGet32(PcdMotorEnableGpio);
  UINT32 Pwm    = FixedPcdGet32(PcdMotorPwmGpio);

  if (Pwm == MOTOR_GPIO_NONE) {
    return;
  }

  if (Enable != MOTOR_GPIO_NONE) {
    TlmmOutput(Enable, FALSE);
  }
  TlmmOutput(Pwm, TRUE);
}

STATIC VOID
CntDelayUs (
  IN UINTN  Us
  )
{
  UINT64 Freq;
  UINT64 Start;
  UINT64 Now;

  __asm__ volatile ("mrs %0, cntfrq_el0" : "=r" (Freq));
  if (Freq == 0) {
    Freq = 19200000;
  }
  __asm__ volatile ("isb; mrs %0, cntpct_el0" : "=r" (Start) :: "memory");
  do {
    __asm__ volatile ("isb; mrs %0, cntpct_el0" : "=r" (Now) :: "memory");
  } while ((Now - Start) * 1000000 < Freq * Us);
}

/* mux_div_set_src_div() from Linux clk-regmap-mux-div.c */
STATIC BOOLEAN
CpuMuxSet (
  IN UINT32  Src,
  IN UINT32  Hid
  )
{
  UINTN Count;

  MmioWrite32 (APCS_MUX_CFG_RCGR,
               (MmioRead32 (APCS_MUX_CFG_RCGR) & ~(APCS_MUX_SRC_MASK | APCS_MUX_DIV_MASK)) |
               (Src << APCS_MUX_SRC_SHIFT) | Hid);
  MmioOr32 (APCS_MUX_CMD_RCGR, APCS_MUX_CMD_UPDATE);
  for (Count = 0; Count < 500; Count++) {
    if ((MmioRead32 (APCS_MUX_CMD_RCGR) & APCS_MUX_CMD_UPDATE) == 0) {
      return TRUE;
    }
    CntDelayUs (1);
  }
  return FALSE;
}

/*
 * Run the A53 cluster at PcdCpuFrequencyKhz from the A53 PLL, the way Linux
 * does it (a53-pll.c sr2 ops, apcs-msm8916.c): park the CPU on GPLL0/2 =
 * 400 MHz, re-lock the PLL at L = f / 19.2 MHz, switch back. The bootloaders
 * leave the cluster slower than that. Voltage is not touched: mainline
 * Linux runs these devices at up to 998.4 MHz on the bootloader's VDD_APC,
 * faster OPPs need CPR voltage scaling.
 */
STATIC VOID
CpuClockInit (
  VOID
  )
{
  UINT32 TargetKhz = FixedPcdGet32 (PcdCpuFrequencyKhz);
  UINT32 L         = TargetKhz / MSM8916_XO_KHZ;
  UINT32 Mode;
  UINTN  Count;
  CHAR8  Line[96];
  UINTN  Len;
  UINT32 BeforeKhz;

  if (TargetKhz == 0) {
    return;
  }

  BeforeKhz = Msm8916CpuClockGetKhz ();
  if (BeforeKhz == TargetKhz) {
    return;
  }

  /* Make sure GPLL0 is voted on for the APCS before running from it */
  MmioOr32 (0x01845000, BIT0);   /* APCS_GPLL_ENA_VOTE: GPLL0 */
  CntDelayUs (50);

  if (!CpuMuxSet (APCS_MUX_SRC_GPLL0, 3)) {   /* 800 / 2 = 400 MHz */
    SerialPortWrite ((UINT8 *)"CPU: mux did not switch, clock unchanged\n\r", 42);
    return;
  }

  /* clk_pll_sr2_set_rate(): disable, L/M/N, clk_pll_sr2_enable() */
  Mode = MmioRead32 (A53PLL_MODE) & ~(A53PLL_MODE_OUTCTRL | A53PLL_MODE_BYPASSNL | A53PLL_MODE_RESET_N);
  MmioWrite32 (A53PLL_MODE, Mode);
  MmioWrite32 (A53PLL_L_VAL, L);
  MmioWrite32 (A53PLL_M_VAL, 0);
  MmioWrite32 (A53PLL_N_VAL, 1);
  MmioWrite32 (A53PLL_MODE, Mode | A53PLL_MODE_BYPASSNL);
  CntDelayUs (10);
  MmioWrite32 (A53PLL_MODE, Mode | A53PLL_MODE_BYPASSNL | A53PLL_MODE_RESET_N);
  for (Count = 0; Count < 200; Count++) {
    if (MmioRead32 (A53PLL_STATUS) & A53PLL_STATUS_LOCK) {
      break;
    }
    CntDelayUs (5);
  }
  if ((MmioRead32 (A53PLL_STATUS) & A53PLL_STATUS_LOCK) == 0) {
    /* Stay on GPLL0, full speed: 800 MHz */
    CpuMuxSet (APCS_MUX_SRC_GPLL0, 1);
    Len = AsciiSPrint (Line, sizeof (Line), "CPU: A53 PLL did not lock, %u MHz from GPLL0\n\r",
                       Msm8916CpuClockGetKhz () / 1000);
    SerialPortWrite ((UINT8 *)Line, Len);
    return;
  }
  MmioWrite32 (A53PLL_MODE, Mode | A53PLL_MODE_BYPASSNL | A53PLL_MODE_RESET_N | A53PLL_MODE_OUTCTRL);

  CpuMuxSet (APCS_MUX_SRC_A53PLL, 1);         /* divider 1 */

  Len = AsciiSPrint (Line, sizeof (Line), "CPU: %u.%u -> %u.%u MHz\n\r",
                     BeforeKhz / 1000, (BeforeKhz % 1000) / 100,
                     Msm8916CpuClockGetKhz () / 1000, (Msm8916CpuClockGetKhz () % 1000) / 100);
  SerialPortWrite ((UINT8 *)Line, Len);
}

EFI_STATUS
EFIAPI
PlatformPeim(VOID)
{

  BuildFvHob(PcdGet64(PcdFvBaseAddress), PcdGet32(PcdFvSize));

  MotorInit();
  CpuClockInit();

  return EFI_SUCCESS;
}