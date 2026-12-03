/** @file FajitaRuntimeMarkLib.c

  Mark the page the reset path writes EFI_MEMORY_RUNTIME before
  ExitBootServices():

    PS_HOLD    (PcdPsHoldAddress, 0x0C264000)  - dropped to reset/shut down

  Moved out of FajitaPonDxe (deleted) so the marking no longer depends on that
  driver being present and dispatched: the constructor below runs when
  ResetSystemRuntimeDxe -- the module that owns FajitaResetSystemLib -- is
  loaded, which is always before ExitBootServices().

  qcom-evidence-safe: the shared-IMEM (0x146BF000) and TCSR (0x01FD3000) pages
  are deliberately not marked any more.  Marking them existed only for the
  last-reset evidence block, which is gone.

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

/**
  One page of MMIO: descriptor lookup + EFI_MEMORY_RUNTIME.  The address must
  already be in the GCD map (DeviceMemoryMap.h adds these regions in PEI), so
  a failure here means "do not touch this page at runtime", not "retry".

  @param[in]     Base   Page-aligned physical address.
  @param[in,out] Marked Library-private "already done" flag.
**/
STATIC
EFI_STATUS
FajitaMarkPageRuntime (
  IN     UINTN    Base,
  IN OUT BOOLEAN  *Marked
  )
{
  EFI_STATUS                       Status;
  EFI_GCD_MEMORY_SPACE_DESCRIPTOR  Descriptor;

  if (*Marked) {
    return EFI_SUCCESS;
  }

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

  *Marked = TRUE;
  DEBUG ((DEBUG_INFO, "FajitaRuntimeMark: 0x%lx is EFI_MEMORY_RUNTIME\n", Base));
  return EFI_SUCCESS;
}

EFI_STATUS
EFIAPI
FajitaMarkPSHoldRuntime (
  VOID
  )
{
  return FajitaMarkPageRuntime ((UINTN)FixedPcdGet32 (PcdPsHoldAddress), &mPSHoldPageIsRuntime);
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
  FajitaMarkPSHoldRuntime ();
  return EFI_SUCCESS;
}
