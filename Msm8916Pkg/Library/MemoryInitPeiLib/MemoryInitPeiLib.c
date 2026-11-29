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

// This varies by device
#include <Configuration/DeviceMemoryMap.h>

extern UINT64 mSystemMemoryEnd;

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

/*
 * Does RAM exist at Base? Runs before the MMU is on (no caches), so the
 * accesses go straight to the DDR controller. Missing DDR ranks on MSM8916
 * do not fault, they mirror lower RAM, so a pattern written at Base must
 * read back and must not show up 256 MB, 512 MB, ... further down. The
 * original contents are restored, which also undoes the write wherever it
 * landed when the address is a mirror (it may be live PrePi memory).
 */
STATIC
BOOLEAN
MemoryRegionPresent (
  IN UINT64  Base
  )
{
  volatile UINT64 *Ptr   = (volatile UINT64 *)(UINTN)Base;
  UINT64          Saved  = Ptr[0];
  UINT64          Saved1 = Ptr[1];
  UINT64          Pattern = 0x5AA5C33C0FF0F00FULL ^ Base;
  BOOLEAN         Present;
  UINT64          Lower;

  Ptr[0] = Pattern;
  Ptr[1] = ~Pattern;
  ArmDataSynchronizationBarrier ();
  Present = (Ptr[0] == Pattern) && (Ptr[1] == ~Pattern);

  for (Lower = Base - SIZE_256MB;
       Present && Lower >= FixedPcdGet64 (PcdSystemMemoryBase) && Lower < Base;
       Lower -= SIZE_256MB) {
    if (*(volatile UINT64 *)(UINTN)Lower == Pattern) {
      Present = FALSE;
    }
  }

  Ptr[0] = Saved;
  Ptr[1] = Saved1;
  ArmDataSynchronizationBarrier ();

  return Present;
}

STATIC
VOID AddHob(PARM_MEMORY_REGION_DESCRIPTOR_EX Desc)
{
  BuildResourceDescriptorHob(
      Desc->ResourceType, Desc->ResourceAttribute, Desc->Address, Desc->Length);

  BuildMemoryAllocationHob(Desc->Address, Desc->Length, Desc->MemoryType);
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
    case AddMemProbe:
      {
        CHAR8   Line[96];
        BOOLEAN Present = MemoryRegionPresent(MemoryDescriptorEx->Address);
        UINTN   Len = AsciiSPrint(Line, sizeof(Line), "RAM 0x%lx +%lu MB: %a\n\r",
                                  MemoryDescriptorEx->Address,
                                  MemoryDescriptorEx->Length >> 20,
                                  Present ? "yes" : "no");
        SerialPortWrite((UINT8 *)Line, Len);
        if (!Present) {
          MemoryDescriptorEx++;
          continue;
        }
      }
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
