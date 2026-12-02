/** @file SPMIRuntime.c

  Library implementation to support SPMI calls from runtime code.

  Adapted from Qualcomm boot_images
  QcomPkg/Library/SPMIRuntimeLib/SPMIRuntime.c with two changes:
    * the vendor Timetick_RunTimeInit() call is dropped (our OS glue reads the
      generic counter through TimerLib instead), and
    * the entry point takes no arguments and can be called from any DXE driver
      once the SPMI bus is initialised.

  Copyright (c) 2012-2016 Qualcomm Technologies Inc.. All rights reserved.
  Copyright (c) 2026, OpenCode. All rights reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent

**/

#include <PiDxe.h>
#include <Uefi.h>

#include <Library/BaseLib.h>
#include <Library/DebugLib.h>
#include <Library/IoLib.h>
#include <Library/UefiRuntimeLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>
#include <Library/DxeServicesTableLib.h>

#include <Guid/EventGroup.h>

#include "SpmiBus.h"
#include "SpmiBus_Os.h"
#include "SpmiBus_Runtime.h"

/* Round off to page size */
#define ROUND_TO_PAGE(x) (x & (~(EFI_PAGE_SIZE - 1)))
#define SUPPORTED_BUS_COUNT 1

STATIC EFI_EVENT SPMIVirtualAddressChangeEvent = NULL;

STATIC UINTN puPmicArbSpmiVirtualAddress[SUPPORTED_BUS_COUNT] = { 0 };

/**
  Virtual address change notification call back.  It converts the cached
  arbiter base address to a virtual address.
**/
STATIC
VOID
EFIAPI
SPMIVirtualAddressChangeCallBack (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  uint32  i;

  for (i = 0; i < SUPPORTED_BUS_COUNT; i++) {
    gRT->ConvertPointer (0, (VOID **)&puPmicArbSpmiVirtualAddress[i]);
    SpmiBus_OsSetCoreBaseAddress (i, puPmicArbSpmiVirtualAddress[i]);
  }
}

/**
  Mark the PMIC arbiter window as EFI_MEMORY_RUNTIME so that SPMI transactions
  keep working after ExitBootServices, and register the virtual-address-change
  callback.  Call this from DXE after the SPMI bus has been initialised.
**/
EFI_STATUS
EFIAPI
FajitaSpmiRuntimeInit (
  VOID
  )
{
  uint32                           i;
  EFI_STATUS                       Status;
  EFI_GCD_MEMORY_SPACE_DESCRIPTOR  Descriptor;

  for (i = 0; i < SUPPORTED_BUS_COUNT; i++) {
    SpmiBus_OsGetCoreBaseAddress (i, &puPmicArbSpmiVirtualAddress[i]);

    if (puPmicArbSpmiVirtualAddress[i] != 0) {
      uint32  SpmiMemMapSize = 0;

      Status = gDS->GetMemorySpaceDescriptor (
                      ROUND_TO_PAGE (puPmicArbSpmiVirtualAddress[i]),
                      &Descriptor
                      );
      if (EFI_ERROR (Status)) {
        return Status;
      }

      SpmiBus_OsGetCoreMemoryMapSize (i, &SpmiMemMapSize);

      Status = gDS->SetMemorySpaceAttributes (
                      ROUND_TO_PAGE (puPmicArbSpmiVirtualAddress[i]),
                      (EFI_PAGE_SIZE) * SpmiMemMapSize,
                      Descriptor.Attributes | EFI_MEMORY_RUNTIME
                      );
      if (EFI_ERROR (Status)) {
        return Status;
      }
    }
  }

  Status = gBS->CreateEventEx (
                  EVT_NOTIFY_SIGNAL,
                  TPL_CALLBACK,
                  SPMIVirtualAddressChangeCallBack,
                  NULL,
                  &gEfiEventVirtualAddressChangeGuid,
                  &SPMIVirtualAddressChangeEvent
                  );
  return Status;
}
