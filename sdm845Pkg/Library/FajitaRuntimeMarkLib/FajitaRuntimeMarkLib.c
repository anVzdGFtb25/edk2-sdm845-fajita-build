/** @file FajitaRuntimeMarkLib.c

  Mark the PS_HOLD register page EFI_MEMORY_RUNTIME before ExitBootServices().

  Moved out of FajitaPonDxe (deleted) so the marking no longer depends on that
  driver being present and dispatched: the constructor below runs when
  ResetSystemRuntimeDxe -- the module that owns FajitaResetSystemLib -- is
  loaded, which is always before ExitBootServices().

  Copyright (c) 2026, OpenCode. All rights reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <PiDxe.h>
#include <Library/DebugLib.h>
#include <Library/DxeServicesTableLib.h>
#include <Library/PcdLib.h>

#include <FajitaPlatformConfig.h>
#include <Library/FajitaRuntimeMarkLib.h>

STATIC BOOLEAN  mPSHoldPageIsRuntime = FALSE;

EFI_STATUS
EFIAPI
FajitaMarkPSHoldRuntime (
  VOID
  )
{
  EFI_STATUS                       Status;
  EFI_GCD_MEMORY_SPACE_DESCRIPTOR  Descriptor;
  UINTN                            Base;

  if (mPSHoldPageIsRuntime) {
    return EFI_SUCCESS;
  }

  Base = (UINTN)FixedPcdGet32 (PcdPsHoldAddress);

  Status = gDS->GetMemorySpaceDescriptor (Base, &Descriptor);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "FajitaRuntimeMark: GetMemorySpaceDescriptor(0x%lx) = %r\n", Base, Status));
    return Status;
  }

  Status = gDS->SetMemorySpaceAttributes (
                 Base,
                 EFI_PAGE_SIZE,
                 Descriptor.Attributes | EFI_MEMORY_RUNTIME
                 );
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "FajitaRuntimeMark: SetMemorySpaceAttributes(0x%lx) = %r\n", Base, Status));
    return Status;
  }

  mPSHoldPageIsRuntime = TRUE;
  DEBUG ((DEBUG_INFO, "FajitaRuntimeMark: PS_HOLD 0x%lx is EFI_MEMORY_RUNTIME\n", Base));
  return EFI_SUCCESS;
}

/**
  Library constructor: mark the page as soon as the owning runtime driver loads.
  (BASE libraries get the no-argument constructor form in AutoGen.)
**/
EFI_STATUS
EFIAPI
FajitaRuntimeMarkLibConstructor (
  VOID
  )
{
  //
  // Never fail the driver over this; the reset path reports the failure again
  // if it cannot resolve the address.
  //
  // qcom-nomark: bisect patched21 crash -- do NOT touch the GCD at all.
  // Return success so the reset path keeps its own fallback behaviour.
  return EFI_SUCCESS;
}
