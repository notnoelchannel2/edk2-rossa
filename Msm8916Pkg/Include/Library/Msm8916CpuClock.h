/*
 * MSM8916 A53 cluster clock: the APCS mux/divider (Linux apcs-msm8916.c,
 * clk-regmap-mux-div.c) fed by either GPLL0 (800 MHz) or the A53 PLL
 * (Linux a53-pll.c, "sr2" PLL, 19.2 MHz XO reference).
 *
 * Header-only so PEI, DXE and applications can all read the current CPU
 * frequency from the registers (no measuring needed).
 */

#ifndef _MSM8916_CPU_CLOCK_H_
#define _MSM8916_CPU_CLOCK_H_

#include <Library/IoLib.h>

#define APCS_MUX_CMD_RCGR         0x0B011050
#define APCS_MUX_CFG_RCGR         0x0B011054
#define APCS_MUX_CMD_UPDATE       BIT0
#define APCS_MUX_SRC_SHIFT        8
#define APCS_MUX_SRC_MASK         (0x7 << APCS_MUX_SRC_SHIFT)
#define APCS_MUX_DIV_MASK         0x1F
#define APCS_MUX_SRC_GPLL0        4
#define APCS_MUX_SRC_A53PLL       5

#define A53PLL_BASE               0x0B016000
#define A53PLL_MODE               (A53PLL_BASE + 0x00)
#define A53PLL_L_VAL              (A53PLL_BASE + 0x04)
#define A53PLL_M_VAL              (A53PLL_BASE + 0x08)
#define A53PLL_N_VAL              (A53PLL_BASE + 0x0C)
#define A53PLL_STATUS             (A53PLL_BASE + 0x1C)
#define A53PLL_MODE_OUTCTRL       BIT0
#define A53PLL_MODE_BYPASSNL      BIT1
#define A53PLL_MODE_RESET_N       BIT2
#define A53PLL_STATUS_LOCK        BIT16

#define MSM8916_XO_KHZ            19200
#define MSM8916_GPLL0_KHZ         800000

/* Current A53 frequency in kHz from the mux and PLL registers, 0 if unknown */
STATIC inline
UINT32
Msm8916CpuClockGetKhz (
  VOID
  )
{
  UINT32 Cfg = MmioRead32 (APCS_MUX_CFG_RCGR);
  UINT32 Src = (Cfg & APCS_MUX_SRC_MASK) >> APCS_MUX_SRC_SHIFT;
  UINT32 Hid = Cfg & APCS_MUX_DIV_MASK;   /* divider = (Hid + 1) / 2 */
  UINT32 ParentKhz;

  switch (Src) {
    case APCS_MUX_SRC_GPLL0:
      ParentKhz = MSM8916_GPLL0_KHZ;
      break;
    case APCS_MUX_SRC_A53PLL:
      if ((MmioRead32 (A53PLL_MODE) & 0x7) != 0x7) {
        return 0;
      }
      ParentKhz = (MmioRead32 (A53PLL_L_VAL) & 0x3FF) * MSM8916_XO_KHZ;
      break;
    case 0:
      ParentKhz = MSM8916_XO_KHZ;
      break;
    default:
      return 0;
  }

  if (Hid == 0) {
    return ParentKhz;  /* bypass */
  }
  return (UINT32)(((UINT64)ParentKhz * 2) / (Hid + 1));
}

#endif /* _MSM8916_CPU_CLOCK_H_ */
