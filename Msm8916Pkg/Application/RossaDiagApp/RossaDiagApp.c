/*
 * RossaDiag / A3Diag (PcdDiagAppName): what the firmware sees on the Galaxy
 * Core Prime LTE (rossa) and the Galaxy A3 2015 (a3ulte); board differences
 * come from PCDs.
 *
 * Read-only and safe to run from the boot manager menu: it only reads
 * registers and protocols, then waits for keys so the output stays on
 * screen (J5Diag returned immediately, which looked like a crash when
 * started from the menu). The J5Diag probes that could hang or abort the
 * phone (PSCI SMC, timer MMIO frame, USB controller reset) are gone.
 *
 * Page 1: CPU, timer, GIC, PMIC, display, touch, storage
 * Page 2: live key + touch test (Vol+/Vol-/Power/Home), Home twice to exit,
 *         Power three times = firmware log viewer
 */

#include <Uefi.h>
#include <Library/LKEnvLib.h>
#include <Library/ArmGenericTimerCounterLib.h>
#include <Library/ArmLib.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/IoLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/PcdLib.h>
#include <Library/UefiApplicationEntryPoint.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Library/FwLog.h>
#include <Library/Msm8916CpuClock.h>

#include <Protocol/AbsolutePointer.h>
#include <Protocol/BlockIo.h>
#include <Protocol/GraphicsOutput.h>
#include <Protocol/QcomPm8x41.h>
#include <Protocol/Rt5033Battery.h>

#define GICD_TYPER      0x004
#define GICD_IIDR       0x008
#define GICC_IIDR       0x0FC
#define SPMI_HW_VERSION 0xF000   /* PcdSpmiBaseAddress + this */

STATIC UINT64
ReadCurrentEL (
  VOID
  )
{
  UINT64 Value;

  __asm__ volatile ("mrs %0, CurrentEL" : "=r" (Value));
  return (Value >> 2) & 3;
}

/*
 * All DDR in the UEFI memory map (system RAM plus the firmware/modem
 * carve-outs in it), i.e. what the device has, not PcdSystemMemorySize
 * (only the part PrePi relies on).
 */
STATIC UINT64
TotalRamMb (
  VOID
  )
{
  EFI_MEMORY_DESCRIPTOR *Map = NULL;
  EFI_MEMORY_DESCRIPTOR *Desc;
  UINTN                 MapSize = 0;
  UINTN                 MapKey;
  UINTN                 DescSize;
  UINT32                DescVersion;
  UINT64                Total = 0;
  EFI_STATUS            Status;

  Status = gBS->GetMemoryMap (&MapSize, NULL, &MapKey, &DescSize, &DescVersion);
  if (Status != EFI_BUFFER_TOO_SMALL) {
    return 0;
  }
  MapSize += 4 * DescSize;
  Map = AllocatePool (MapSize);
  if (Map == NULL) {
    return 0;
  }
  Status = gBS->GetMemoryMap (&MapSize, Map, &MapKey, &DescSize, &DescVersion);
  if (!EFI_ERROR (Status)) {
    for (Desc = Map; (UINT8 *)Desc < (UINT8 *)Map + MapSize;
         Desc = (EFI_MEMORY_DESCRIPTOR *)((UINT8 *)Desc + DescSize)) {
      if (Desc->PhysicalStart >= PcdGet64 (PcdSystemMemoryBase) &&
          Desc->Type != EfiMemoryMappedIO && Desc->Type != EfiMemoryMappedIOPortSpace) {
        Total += Desc->NumberOfPages * EFI_PAGE_SIZE;
      }
    }
  }
  FreePool (Map);
  return Total >> 20;
}

STATIC VOID
ShowCpu (
  VOID
  )
{
  UINT64 Freq;
  UINT64 Count0;
  UINT64 Count1;
  UINTN  GicD = (UINTN)PcdGet64 (PcdGicDistributorBase);
  UINTN  GicC = (UINTN)PcdGet64 (PcdGicInterruptInterfaceBase);
  UINT32 Typer;

  Print (L"CPU   EL%lu  MIDR %08lx  MPIDR %08lx\n",
         ReadCurrentEL (), (UINT64)ArmReadMidr (), (UINT64)ArmReadMpidr ());

  Freq   = ArmGenericTimerGetTimerFreq ();
  Count0 = ArmGenericTimerGetSystemCount ();
  gBS->Stall (100000);
  Count1 = ArmGenericTimerGetSystemCount ();
  Print (L"Timer %lu Hz, 100ms = %lu ticks\n", Freq, Count1 - Count0);

  Typer = MmioRead32 (GicD + GICD_TYPER);
  Print (L"GIC   %u IRQs, GICD_IIDR %08x GICC_IIDR %08x\n",
         ((Typer & 0x1F) + 1) * 32, MmioRead32 (GicD + GICD_IIDR), MmioRead32 (GicC + GICC_IIDR));
  Print (L"RAM   %lu MB\n", TotalRamMb ());
  {
    UINT32 Khz = Msm8916CpuClockGetKhz ();
    Print (L"Clock %u.%u MHz (A53 cluster)\n", Khz / 1000, (Khz % 1000) / 100);
  }

  /* MpParkDxe leaves the mask of parked cores at 0x80305000 */
  {
    UINT32 Mask = MmioRead32 (0x80305000);
    UINTN  N    = 0;
    UINTN  I;
    for (I = 0; I < 4; I++) {
      N += (Mask >> I) & 1;
    }
    Print (L"Cores %u of 4 online (mask 0x%x)%s\n", N, Mask,
           N == 4 ? L"" : L" - others not started, see the firmware log");
  }
}

STATIC VOID
ShowPmic (
  VOID
  )
{
  QCOM_PM8X41_PROTOCOL *Pmic;
  UINT32               ArbVer;

  ArbVer = MmioRead32 ((UINTN)PcdGet64 (PcdSpmiBaseAddress) + SPMI_HW_VERSION);
  Print (L"SPMI  arbiter version %08x (%a)\n", ArbVer, ArbVer >= 0x20010000 ? "v2" : "v1");

  if (EFI_ERROR (gBS->LocateProtocol (&gQcomPm8x41ProtocolGuid, NULL, (VOID **)&Pmic))) {
    Print (L"PMIC  driver not loaded\n");
    return;
  }

  Print (L"PMIC  rev %u, PON reason 0x%02x, POFF reason 0x%02x\n",
         Pmic->pm8x41_get_pmic_rev (), Pmic->pm8x41_get_pon_reason (),
         Pmic->pm8x41_get_pon_poff_reason1 ());
}

STATIC VOID
ShowDisplay (
  VOID
  )
{
  EFI_GRAPHICS_OUTPUT_PROTOCOL *Gop;

  if (EFI_ERROR (gBS->HandleProtocol (gST->ConsoleOutHandle, &gEfiGraphicsOutputProtocolGuid, (VOID **)&Gop)) &&
      EFI_ERROR (gBS->LocateProtocol (&gEfiGraphicsOutputProtocolGuid, NULL, (VOID **)&Gop))) {
    Print (L"GOP   none\n");
    return;
  }

  Print (L"GOP   %ux%u, FB 0x%lx (%lu KB)\n",
         Gop->Mode->Info->HorizontalResolution, Gop->Mode->Info->VerticalResolution,
         (UINT64)Gop->Mode->FrameBufferBase, (UINT64)Gop->Mode->FrameBufferSize >> 10);
}

/*
 * The touch driver's own protocol, not ConSplitter's virtual one (which
 * has no device path and reports a 0-65535 range): that is what
 * LocateProtocol tends to return first.
 */
STATIC EFI_ABSOLUTE_POINTER_PROTOCOL *
FindTouch (
  VOID
  )
{
  EFI_HANDLE                    *Handles;
  UINTN                         Count;
  UINTN                         Index;
  VOID                          *DevicePath;
  EFI_ABSOLUTE_POINTER_PROTOCOL *Touch = NULL;

  if (EFI_ERROR (gBS->LocateHandleBuffer (ByProtocol, &gEfiAbsolutePointerProtocolGuid,
                                          NULL, &Count, &Handles))) {
    return NULL;
  }
  for (Index = 0; Index < Count && Touch == NULL; Index++) {
    if (!EFI_ERROR (gBS->HandleProtocol (Handles[Index], &gEfiDevicePathProtocolGuid, &DevicePath))) {
      gBS->HandleProtocol (Handles[Index], &gEfiAbsolutePointerProtocolGuid, (VOID **)&Touch);
    }
  }
  FreePool (Handles);
  return Touch;
}

STATIC EFI_ABSOLUTE_POINTER_PROTOCOL *mTouch;

STATIC VOID
ShowTouch (
  VOID
  )
{
  mTouch = FindTouch ();
  if (mTouch == NULL) {
    Print (L"Touch not found (no answer from the touch controller?)\n");
    return;
  }

  Print (L"Touch found, %lux%lu (touch the screen in the key test)\n",
         mTouch->Mode->AbsoluteMaxX, mTouch->Mode->AbsoluteMaxY);
}

STATIC VOID
ShowStorage (
  VOID
  )
{
  EFI_HANDLE            *Handles;
  UINTN                 Count;
  UINTN                 Index;
  EFI_BLOCK_IO_PROTOCOL *BlockIo;
  UINTN                 Shown = 0;

  if (EFI_ERROR (gBS->LocateHandleBuffer (ByProtocol, &gEfiBlockIoProtocolGuid, NULL, &Count, &Handles))) {
    Print (L"Disks none\n");
    return;
  }

  for (Index = 0; Index < Count; Index++) {
    if (EFI_ERROR (gBS->HandleProtocol (Handles[Index], &gEfiBlockIoProtocolGuid, (VOID **)&BlockIo)) ||
        BlockIo->Media->LogicalPartition) {
      continue;
    }

    Print (L"Disk  %a: %lu MB%a\n",
           BlockIo->Media->RemovableMedia ? "SD card" : "eMMC   ",
           MultU64x32 (BlockIo->Media->LastBlock + 1, BlockIo->Media->BlockSize) >> 20,
           BlockIo->Media->ReadOnly ? ", read-only" : "");
    Shown++;
  }

  if (Shown == 0) {
    Print (L"Disks none\n");
  }
  if (Shown == 1) {
    Print (L"      (no SD card detected)\n");
  }

  FreePool (Handles);
}

STATIC CONST CHAR16 *
KeyName (
  IN EFI_INPUT_KEY  *Key
  )
{
  switch (Key->ScanCode) {
    case SCAN_UP:   return L"Vol+ (Up)";
    case SCAN_DOWN: return L"Vol- (Down)";
    case SCAN_ESC:  return L"Home/Back (Esc)";
    default:        break;
  }

  if (Key->UnicodeChar == CHAR_CARRIAGE_RETURN) {
    return L"Power/Recents (Enter)";
  }

  return L"other key";
}

STATIC VOID Buzz (IN UINTN Ms);

STATIC VOID ShowFirmwareLog (VOID);

STATIC VOID
KeyTest (
  VOID
  )
{
  EFI_INPUT_KEY              Key;
  EFI_EVENT                  Events[2];
  UINTN                      NumEvents = 1;
  UINTN                      Index;
  BOOLEAN                    HomeOnce = FALSE;
  UINTN                      EnterCount = 0;
  EFI_ABSOLUTE_POINTER_STATE State;
  BOOLEAN                    WasTouching = FALSE;

  Print (L"\nKey/touch test: press keys (each one buzzes), touch the screen.\n"
         L"Power 3x = firmware log, Home twice = exit.\n");
  gST->ConIn->Reset (gST->ConIn, FALSE);

  Events[0] = gST->ConIn->WaitForKey;
  if (mTouch != NULL) {
    Events[NumEvents++] = mTouch->WaitForInput;
  }

  for ( ; ; ) {
    gBS->WaitForEvent (NumEvents, Events, &Index);

    if (Index == 1) {
      if (!EFI_ERROR (mTouch->GetState (mTouch, &State))) {
        BOOLEAN Touching = (State.ActiveButtons & EFI_ABSP_TouchActive) != 0;
        if (Touching) {
          Print (L"  touch %lu,%lu\n", State.CurrentX, State.CurrentY);
        } else if (WasTouching) {
          Print (L"  released\n");
        }
        WasTouching = Touching;
      }
      continue;
    }

    if (EFI_ERROR (gST->ConIn->ReadKeyStroke (gST->ConIn, &Key))) {
      continue;
    }

    Print (L"  %s\n", KeyName (&Key));
    Buzz (80);

    if (Key.UnicodeChar == CHAR_CARRIAGE_RETURN) {
      if (++EnterCount == 3) {
        EnterCount = 0;
        ShowFirmwareLog ();
        Print (L"\nKey/touch test again. Power 3x = firmware log, Home twice = exit.\n");
      }
    } else {
      EnterCount = 0;
    }

    if (Key.ScanCode == SCAN_ESC) {
      if (HomeOnce) {
        return;
      }
      HomeOnce = TRUE;
    } else {
      HomeOnce = FALSE;
    }
  }
}

/*
 * Firmware log (PcdFwLogBase, filled by every SerialPortWrite; DEBUG builds
 * log everything there). Vol-/Vol+ page down/up, Power toggles "only lines
 * about storage and errors", Home leaves.
 */
STATIC BOOLEAN
LogLineInteresting (
  IN CONST CHAR8  *Line,
  IN UINTN        Len
  )
{
  STATIC CONST CHAR8 *Words[] = { "mmc", "MMC", "sdhci", "SDHCI", "eMMC", "card",
                                  "rror", "ail", "ASSERT", "RAM ", "CPU", "PrePi" };
  UINTN W;
  UINTN I;
  UINTN WLen;

  for (W = 0; W < ARRAY_SIZE (Words); W++) {
    WLen = AsciiStrLen (Words[W]);
    for (I = 0; I + WLen <= Len; I++) {
      if (CompareMem (Line + I, Words[W], WLen) == 0) {
        return TRUE;
      }
    }
  }
  return FALSE;
}

STATIC VOID
ShowFirmwareLog (
  VOID
  )
{
  FW_LOG_HEADER *Log = (FW_LOG_HEADER *)(UINTN)FixedPcdGet64 (PcdFwLogBase);
  CONST CHAR8   *Text;
  UINTN         Used;
  UINTN         *Starts;
  UINTN         Lines = 0;
  UINTN         Shown;
  UINTN         *View;
  UINTN         Cols;
  UINTN         Rows;
  UINTN         Top;
  UINTN         I;
  BOOLEAN       Filter = FALSE;
  EFI_INPUT_KEY Key;
  UINTN         Index;
  CHAR16        Buf[128];

  if (Log == NULL || Log->Magic != FW_LOG_MAGIC) {
    Print (L"\nNo firmware log in this build.\n");
    return;
  }

  Text = (CONST CHAR8 *)(Log + 1);
  Used = MIN (Log->Used, Log->Size);

  /* Line start offsets */
  for (I = 0; I < Used; I++) {
    if (Text[I] == '\n') {
      Lines++;
    }
  }
  Starts = AllocatePool ((Lines + 2) * sizeof (UINTN));
  View   = AllocatePool ((Lines + 2) * sizeof (UINTN));
  if (Starts == NULL || View == NULL) {
    return;
  }
  Lines     = 0;
  Starts[0] = 0;
  for (I = 0; I < Used; I++) {
    if (Text[I] == '\n' && I + 1 < Used) {
      Starts[++Lines] = I + 1;
    }
  }
  Lines++;
  Starts[Lines] = Used;

  if (EFI_ERROR (gST->ConOut->QueryMode (gST->ConOut, gST->ConOut->Mode->Mode, &Cols, &Rows))) {
    Cols = 60;
    Rows = 40;
  }
  Cols = MIN (Cols - 1, ARRAY_SIZE (Buf) - 1);
  Rows -= 2;

  for ( ; ; ) {
    Shown = 0;
    for (I = 0; I < Lines; I++) {
      if (!Filter || LogLineInteresting (Text + Starts[I], Starts[I + 1] - Starts[I])) {
        View[Shown++] = I;
      }
    }
    Top = (Shown > Rows) ? Shown - Rows : 0;   /* start at the end */

    for ( ; ; ) {
      gST->ConOut->ClearScreen (gST->ConOut);
      Print (L"Log %u/%u lines%s, %u KB%s. Vol+/- page, Power filter, Home exit\n",
             Shown, Lines, Filter ? L" (filtered)" : L"", (UINT32)(Used >> 10),
             Log->Lost ? L", FULL" : L"");
      for (I = Top; I < Shown && I < Top + Rows; I++) {
        UINTN Start = Starts[View[I]];
        UINTN Len   = Starts[View[I] + 1] - Start;
        UINTN C;
        UINTN N = 0;
        for (C = 0; C < Len && N < Cols; C++) {
          CHAR8 Ch = Text[Start + C];
          if (Ch == '\n') {
            break;
          }
          Buf[N++] = (Ch >= 32 && Ch < 127) ? (CHAR16)Ch : L'.';
        }
        Buf[N] = 0;
        Print (L"%s\n", Buf);
      }

      gBS->WaitForEvent (1, &gST->ConIn->WaitForKey, &Index);
      if (EFI_ERROR (gST->ConIn->ReadKeyStroke (gST->ConIn, &Key))) {
        continue;
      }
      if (Key.ScanCode == SCAN_ESC) {
        FreePool (Starts);
        FreePool (View);
        gST->ConOut->ClearScreen (gST->ConOut);
        return;
      }
      if (Key.UnicodeChar == CHAR_CARRIAGE_RETURN) {
        Filter = !Filter;
        break;
      }
      if (Key.ScanCode == SCAN_DOWN) {
        Top = MIN (Top + Rows, (Shown > Rows) ? Shown - Rows : 0);
      } else if (Key.ScanCode == SCAN_UP) {
        Top = (Top > Rows) ? Top - Rows : 0;
      }
    }
  }
}

/*
 * Vibration motor: PcdMotorEnableGpio high = on. rossa: GPIO72 (Samsung
 * msm_vibrator.c, mainline regulator-haptic). A3 2015: GPIO76 enables the
 * haptic driver, whose PWM input (GPIO50) PlatformPeiLib holds high.
 */
#define MOTOR_GPIO         FixedPcdGet32 (PcdMotorEnableGpio)
#define MOTOR_TLMM_CFG     (0x01000000 + MOTOR_GPIO * 0x1000)
#define MOTOR_TLMM_IN_OUT  (MOTOR_TLMM_CFG + 4)

STATIC VOID
Buzz (
  IN UINTN  Ms
  )
{
  UINT32 Cfg;

  if (MOTOR_GPIO == 0xFFFFFFFF) {
    return;
  }

  Cfg = MmioRead32 (MOTOR_TLMM_CFG);

  /* GPIO function, no pull, output enable; keep drive strength */
  MmioWrite32 (MOTOR_TLMM_CFG, (Cfg & ~0x3Fu) | BIT9);
  MmioWrite32 (MOTOR_TLMM_IN_OUT, BIT1);
  gBS->Stall (Ms * 1000);
  MmioWrite32 (MOTOR_TLMM_IN_OUT, 0);
}

/* What the OS will see on the SD slot (SDC2 SDHCI caps at 0x07864940/44) */
STATIC VOID
ShowSdCaps (
  VOID
  )
{
  UINT32 C0   = MmioRead32 (0x07864940);
  UINT32 C1   = MmioRead32 (0x07864944);
  UINT8  Hc1  = MmioRead8 (0x07864928);
  UINT16 Clk  = MmioRead16 (0x0786492C);
  UINT16 Hc2  = MmioRead16 (0x0786493E);
  UINT32 Div  = ((Clk >> 8) & 0xFF) | (((Clk >> 6) & 0x3) << 8);
  UINT32 Base = (C0 >> 8) & 0xFF;
  UINT32 Khz  = (Div == 0) ? Base * 1000 : (Base * 1000) / (2 * Div);

  Print (L"SD caps %08x/%08x: HS %s (must be off), 1.8V %s, UHS %s\n", C0, C1,
         (C0 & BIT21) ? L"ON" : L"off", (C0 & BIT26) ? L"ON" : L"off",
         (C1 & 0x7) ? L"on" : L"off");
  Print (L"SD caps override %08x/%08x\n", MmioRead32 (0x07864A1C), MmioRead32 (0x07864A20));
  Print (L"SD firmware bus: %u kHz, %u-bit, HS %s, UHS mode %u\n", Khz,
         (Hc1 & BIT1) ? 4 : 1, (Hc1 & BIT2) ? L"on" : L"off", Hc2 & 0x7);
}

STATIC VOID
ShowMotor (
  VOID
  )
{
  if (MOTOR_GPIO == 0xFFFFFFFF) {
    Print (L"Motor not configured\n");
    return;
  }
  Print (L"Motor GPIO%u cfg %08x, buzzing 500 ms...", MOTOR_GPIO, MmioRead32 (MOTOR_TLMM_CFG));
  Buzz (500);
  Print (L" done (cfg now %08x)\n", MmioRead32 (MOTOR_TLMM_CFG));
}

/*
 * Rough state of charge from the open-circuit voltage of a 4.35 V Li-ion
 * cell (the A3's EB-BA300ABE and rossa's EB-BG360CBE), as a sanity check
 * of the gauge's own estimate: the RT5033 runs on its built-in battery
 * model here, Android loads a tuned one.
 */
STATIC UINT32
OcvToPercent (
  IN UINT32  Mv
  )
{
  STATIC CONST UINT16 Curve[][2] = {
    { 3400,   0 }, { 3600,   5 }, { 3700,  15 }, { 3750,  25 }, { 3800,  40 },
    { 3850,  50 }, { 3900,  58 }, { 4000,  70 }, { 4100,  80 }, { 4200,  90 },
    { 4300,  97 }, { 4350, 100 },
  };
  UINTN I;

  if (Mv <= Curve[0][0]) {
    return 0;
  }
  for (I = 1; I < ARRAY_SIZE (Curve); I++) {
    if (Mv <= Curve[I][0]) {
      return Curve[I - 1][1] + (Mv - Curve[I - 1][0]) * (Curve[I][1] - Curve[I - 1][1]) /
                               (Curve[I][0] - Curve[I - 1][0]);
    }
  }
  return 100;
}

STATIC VOID
ShowBattery (
  VOID
  )
{
  STATIC CONST CHAR16      *States[] = { L"discharging", L"full", L"charging", L"not charging" };
  RT5033_BATTERY_PROTOCOL  *Batt;
  RT5033_BATTERY_STATUS    St;

  if (EFI_ERROR (gBS->LocateProtocol (&gRt5033BatteryProtocolGuid, NULL, (VOID **)&Batt))) {
    Print (L"Battery: RT5033 driver not loaded (no answer from charger/gauge?)\n");
    return;
  }
  Batt->GetStatus (Batt, &St);
  if (St.GaugeFound) {
    Print (L"Battery: %u%%, %u mV (avg %u, ocv %u)%s\n", St.Capacity, St.VoltageMv, St.AvgVoltageMv,
           St.OcvMv, St.BatteryPresent ? L"" : L", not detected");
    Print (L"         ~%u%% by open-circuit voltage (rough 4.35 V Li-ion curve)\n",
           OcvToPercent (St.OcvMv));
  } else {
    Print (L"Battery: fuel gauge not answering (i2c 14/15 @0x35)\n");
  }
  if (St.ChargerFound) {
    Print (L"Charger: %s%s%s, id 0x%02x, regs %02x %02x %02x %02x %02x %02x %02x\n",
           States[St.State & 3], St.State == Rt5033ChgCharging ? (St.FastCharge ? L" (fast)" : L" (pre)") : L"",
           St.SafetyStop ? L", STOPPED: over-voltage" : L"", St.ChargerId,
           St.Regs[0], St.Regs[1], St.Regs[2], St.Regs[3], St.Regs[4], St.Regs[5], St.Regs[6]);
  } else {
    Print (L"Charger: not answering (i2c 22/23 @0x34)\n");
  }
}

EFI_STATUS
EFIAPI
RossaDiagMain (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  gST->ConOut->ClearScreen (gST->ConOut);
  Print (L"%a - %a\n\n", (CHAR8 *)PcdGetPtr (PcdDiagAppName), (CHAR8 *)PcdGetPtr (PcdDeviceProduct));

  ShowCpu ();
  ShowPmic ();
  ShowDisplay ();
  ShowTouch ();
  ShowBattery ();
  ShowSdCaps ();
  ShowMotor ();
  ShowStorage ();

  KeyTest ();
  return EFI_SUCCESS;
}
