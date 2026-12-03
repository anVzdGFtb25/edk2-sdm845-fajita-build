/** @file
  FajitaPonDxe: program the PMIC PON PS_HOLD power-off type for the OnePlus 6T.

  This is a thin platform wrapper around Qualcomm's own PmicLib PON code
  (sdm845Pkg/Library/FajitaPmicPonLib, imported verbatim from
  boot_images/QcomPkg):

    - FajitaPmicPonInit()   -> pm_pon_init()
    - FajitaPmicPonPowerOff (PM_PON_RESET_CFG_NORMAL_SHUTDOWN)
                            -> pm_pon_ps_hold_cfg (0, NORMAL_SHUTDOWN)

  and it talks to the PMIC through Qualcomm's own SPMI stack
  (QcomPkg/Library/SPMILib, ported as FajitaSpmiLib).

  The PON configuration is persistent PMIC state, so programming it once in
  DXE is equivalent to Android's qpnp_pon_system_pwr_off() at power-off time.
  At runtime the reset path only has to drop PS_HOLD.

  Copyright (c) Qualcomm Technologies, Inc. and/or its subsidiaries.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <PiDxe.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/DxeServicesTableLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>

#include "FajitaPmicPon.h"

/* sdm845.dtsi: restart@10ac000 pshold-base */
#define PS_HOLD_BASE  0x0C264000U

/**
  Mark the PS_HOLD register page as EFI_MEMORY_RUNTIME so that the runtime
  ResetSystemLib may write it after ExitBootServices (Qualcomm does the same
  for the "+PSHOLD" HWIO region in ResetSystemLib/Win/ResetSystemLib.c).
**/
STATIC
VOID
MarkPSHoldRuntime (
  VOID
  )
{
  EFI_STATUS                       Status;
  EFI_GCD_MEMORY_SPACE_DESCRIPTOR  Descriptor;

  Status = gDS->GetMemorySpaceDescriptor (PS_HOLD_BASE, &Descriptor);
  if (EFI_ERROR (Status)) {
    AsciiPrint ("FajitaPon: GetMemorySpaceDescriptor(0x%08x) = %r\n", PS_HOLD_BASE, Status);
    return;
  }

  Status = gDS->SetMemorySpaceAttributes (
                 PS_HOLD_BASE,
                 EFI_PAGE_SIZE,
                 Descriptor.Attributes | EFI_MEMORY_RUNTIME
                 );
  if (EFI_ERROR (Status)) {
    AsciiPrint ("FajitaPon: SetMemorySpaceAttributes(0x%08x) = %r\n", PS_HOLD_BASE, Status);
    return;
  }

  AsciiPrint ("FajitaPon: PS_HOLD 0x%08x marked EFI_MEMORY_RUNTIME\n", PS_HOLD_BASE);
}

EFI_STATUS
EFIAPI
FajitaPonDxeInitialize (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS  Status;

  //
  // Push the status text below the OnePlus 6T camera cutout: the UEFI console
  // starts at the top-left corner, which the notch covers.
  //
  AsciiPrint ("\n\n\n\n\n\n\n\n\n\n");

  MarkPSHoldRuntime ();

  Status = FajitaPmicPonInit ();
  if (EFI_ERROR (Status)) {
    AsciiPrint ("FajitaPon: FajitaPmicPonInit = %r\n", Status);
  } else {
    Status = FajitaPmicPonPowerOff (PM_PON_RESET_CFG_NORMAL_SHUTDOWN);
    if (EFI_ERROR (Status)) {
      AsciiPrint ("FajitaPon: FAILED (pm8998=%r)\n", Status);
    } else {
      AsciiPrint ("FajitaPon: PON power-off configured (pm8998=%r)\n", Status);
    }
  }

  /* Keep the result on screen long enough to photograph. */
  gBS->Stall (3000000);

  return Status;
}
