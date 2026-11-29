/** @file
*
*  Copyright (c) 2011-2015, ARM Limited. All rights reserved.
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
#include <Library/ArmLib.h>
#include <Library/ArmMmuLib.h>
#include <Library/ArmPlatformLib.h>
#include <Library/DebugLib.h>
#include <Library/HobLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/PcdLib.h>
#include <Library/PrintLib.h>
#include <Library/SerialPortLib.h>
#include <libfdt.h>

// This varies by device
#include <Configuration/DeviceMemoryMap.h>

extern UINT64 mSystemMemoryEnd;
extern UINT64 mBootFdtAddress;

VOID BuildMemoryTypeInformationHob(VOID);

STATIC
VOID InitMmu(IN ARM_MEMORY_REGION_DESCRIPTOR *MemoryTable)
{

  VOID *        TranslationTableBase;
  UINTN         TranslationTableSize;
  RETURN_STATUS Status;

  // Note: Because we called PeiServicesInstallPeiMemory() before
  // to call InitMmu() the MMU Page Table resides in
  // RAM (even at the top of DRAM as it is the first permanent memory
  // allocation)
  Status = ArmConfigureMmu(
      MemoryTable, &TranslationTableBase, &TranslationTableSize);

  if (EFI_ERROR(Status)) {
    DEBUG((EFI_D_ERROR, "Error: Failed to enable MMU: %r\n", Status));
  }
}

STATIC
VOID AddHob(PARM_MEMORY_REGION_DESCRIPTOR_EX Desc)
{
  BuildResourceDescriptorHob(
      Desc->ResourceType, Desc->ResourceAttribute, Desc->Address, Desc->Length);

  BuildMemoryAllocationHob(Desc->Address, Desc->Length, Desc->MemoryType);
}

STATIC
VOID
ScreenPrint (
  IN CONST CHAR8  *Format,
  ...
  )
{
  CHAR8   Line[128];
  VA_LIST Marker;
  UINTN   Len;

  VA_START (Marker, Format);
  Len = AsciiVSPrint (Line, sizeof (Line), Format, Marker);
  VA_END (Marker);
  SerialPortWrite ((UINT8 *)Line, Len);
}

STATIC
UINT64
FdtReadCells (
  IN CONST fdt32_t  *Cells,
  IN INT32          Count
  )
{
  UINT64 Value = 0;

  while (Count-- > 0) {
    Value = (Value << 32) | fdt32_to_cpu (*Cells++);
  }
  return Value;
}

/*
 * PcdRamFromDeviceTree: add the RAM that lies above everything the static
 * memory map describes, as listed in the /memory node(s) of the device tree
 * the bootloader passed in x0. lk2nd fills that node from the SMEM RAM
 * partition table, so it knows the real size and layout (e.g. the A3's two
 * ranks with a hole in between, where any access hangs the bus - probing
 * for RAM is not safe). Runs with the MMU off and only reads the tree.
 */
STATIC
VOID
AddRamFromDeviceTree (
  IN OUT ARM_MEMORY_REGION_DESCRIPTOR  *MemoryDescriptor,
  IN OUT UINTN                         *Index
  )
{
  PARM_MEMORY_REGION_DESCRIPTOR_EX Desc;
  VOID            *Fdt = (VOID *)(UINTN)mBootFdtAddress;
  UINT64          Floor = 0;
  INT32           Node;
  INT32           AddrCells;
  INT32           SizeCells;
  INT32           Len;
  CONST fdt32_t   *Reg;
  CONST CHAR8     *Type;
  UINT64          Base;
  UINT64          Size;
  UINT64          End;

  /* Everything below the end of the static table is described there */
  for (Desc = gDeviceMemoryDescriptorEx; Desc->Length != 0; Desc++) {
    if (Desc->ResourceType == EFI_RESOURCE_SYSTEM_MEMORY &&
        Desc->Address + Desc->Length > Floor) {
      Floor = Desc->Address + Desc->Length;
    }
  }

  if (mBootFdtAddress < FixedPcdGet64 (PcdSystemMemoryBase) ||
      mBootFdtAddress >= Floor ||
      fdt_check_header (Fdt) != 0) {
    ScreenPrint ("No device tree from the bootloader (x0=0x%lx), RAM up to 0x%lx only\n\r",
                 mBootFdtAddress, Floor);
    return;
  }

  AddrCells = fdt_address_cells (Fdt, 0);
  SizeCells = fdt_size_cells (Fdt, 0);
  if (AddrCells < 1 || AddrCells > 2 || SizeCells < 1 || SizeCells > 2) {
    ScreenPrint ("Device tree: odd #address-cells/#size-cells %d/%d\n\r", AddrCells, SizeCells);
    return;
  }

  for (Node = fdt_next_node (Fdt, -1, NULL); Node >= 0; Node = fdt_next_node (Fdt, Node, NULL)) {
    Type = fdt_getprop (Fdt, Node, "device_type", NULL);
    if (Type == NULL || AsciiStrCmp (Type, "memory") != 0) {
      continue;
    }

    Reg = fdt_getprop (Fdt, Node, "reg", &Len);
    if (Reg == NULL) {
      continue;
    }

    for ( ; Len >= (AddrCells + SizeCells) * 4; Len -= (AddrCells + SizeCells) * 4) {
      Base = FdtReadCells (Reg, AddrCells);
      Size = FdtReadCells (Reg + AddrCells, SizeCells);
      Reg += AddrCells + SizeCells;
      if (Size == 0) {
        continue;
      }

      End = Base + Size;
      ScreenPrint ("RAM 0x%lx-0x%lx (%lu MB)\n\r", Base, End - 1, Size >> 20);

      if (End <= Floor) {
        continue;
      }
      if (Base < Floor) {
        Base = Floor;
      }
      Base = ALIGN_VALUE (Base, SIZE_64KB);
      End &= ~((UINT64)SIZE_64KB - 1);
      if (End <= Base || *Index + 1 >= MAX_ARM_MEMORY_REGION_DESCRIPTOR_COUNT) {
        continue;
      }

      BuildResourceDescriptorHob (EFI_RESOURCE_SYSTEM_MEMORY,
                                  SYSTEM_MEMORY_RESOURCE_ATTR_CAPABILITIES,
                                  Base, End - Base);
      MemoryDescriptor[*Index].PhysicalBase = Base;
      MemoryDescriptor[*Index].VirtualBase  = Base;
      MemoryDescriptor[*Index].Length       = End - Base;
      MemoryDescriptor[*Index].Attributes   = ARM_MEMORY_REGION_ATTRIBUTE_WRITE_BACK;
      (*Index)++;
      ScreenPrint ("  added 0x%lx-0x%lx\n\r", Base, End - 1);
    }
  }
}

/*++

Routine Description:



Arguments:

  FileHandle  - Handle of the file being invoked.
  PeiServices - Describes the list of possible PEI Services.

Returns:

  Status -  EFI_SUCCESS if the boot mode could be set

--*/
EFI_STATUS
EFIAPI
MemoryPeim(IN EFI_PHYSICAL_ADDRESS UefiMemoryBase, IN UINT64 UefiMemorySize)
{

  PARM_MEMORY_REGION_DESCRIPTOR_EX MemoryDescriptorEx =
      gDeviceMemoryDescriptorEx;
  ARM_MEMORY_REGION_DESCRIPTOR
        MemoryDescriptor[MAX_ARM_MEMORY_REGION_DESCRIPTOR_COUNT];
  UINTN Index = 0;

  // Ensure PcdSystemMemorySize has been set
  ASSERT(PcdGet64(PcdSystemMemorySize) != 0);

  // Run through each memory descriptor
  while (MemoryDescriptorEx->Length != 0) {
    switch (MemoryDescriptorEx->HobOption) {
    case AddMem:
    case AddDev:
      AddHob(MemoryDescriptorEx);
      break;
    case NoHob:
    default:
      goto update;
    }

  update:
    ASSERT(Index < MAX_ARM_MEMORY_REGION_DESCRIPTOR_COUNT);

    MemoryDescriptor[Index].PhysicalBase = MemoryDescriptorEx->Address;
    MemoryDescriptor[Index].VirtualBase  = MemoryDescriptorEx->Address;
    MemoryDescriptor[Index].Length       = MemoryDescriptorEx->Length;
    MemoryDescriptor[Index].Attributes   = MemoryDescriptorEx->ArmAttributes;

    Index++;
    MemoryDescriptorEx++;
  }

  if (FixedPcdGetBool (PcdRamFromDeviceTree)) {
    AddRamFromDeviceTree (MemoryDescriptor, &Index);
  }

  // Last one (terminator)
  ASSERT(Index < MAX_ARM_MEMORY_REGION_DESCRIPTOR_COUNT);
  MemoryDescriptor[Index].PhysicalBase = 0;
  MemoryDescriptor[Index].VirtualBase  = 0;
  MemoryDescriptor[Index].Length       = 0;
  MemoryDescriptor[Index].Attributes   = 0;

  // Build Memory Allocation Hob
  SerialPortWrite((UINT8 *)"Enabling MMU\n\r", 14);
  DEBUG((EFI_D_INFO, "Configure MMU In \n"));
  InitMmu(MemoryDescriptor);
  DEBUG((EFI_D_INFO, "Configure MMU Out \n"));

  if (FeaturePcdGet(PcdPrePiProduceMemoryTypeInformationHob)) {
    // Optional feature that helps prevent EFI memory map fragmentation.
    BuildMemoryTypeInformationHob();
  }

  return EFI_SUCCESS;
}
