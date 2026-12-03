/** @file FajitaRuntimeMarkLib.h

  Mark the pages that the reset path touches EFI_MEMORY_RUNTIME before
  ExitBootServices():

    0x0C264000  PS_HOLD (`+PSHOLD`, uefiplat-fajita.cfg PSHOLD)
    0x146BF000  shared IMEM, "IMEM Cookie Base" (the reset evidence block at
                +0x7F0 lives here)
    0x01FD3000  TCSR_BOOT_MISC_DETECT inside TCSR_TCSR_REGS (dload cookie)

  Qualcomm's ResetSystemLib/Win does the same for the "+PSHOLD" HWIO region in
  LibInitializeResetSystem(), then writes gPSHoldAddress from LibResetSystem()
  at runtime.  Those pages must be runtime-mapped or the accesses fault after
  ExitBootServices, i.e. the reset/shutdown silently does nothing (or hangs).

  The PS_HOLD call used to live in FajitaPonDxe.  Software cannot rely on
  driver load order to keep a page mapped, so it now runs from this library's
  constructor, which is linked into ResetSystemRuntimeDxe via
  FajitaResetSystemLib.

  Copyright (c) 2026, OpenCode. All rights reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#ifndef FAJITA_RUNTIME_MARK_LIB_H_
#define FAJITA_RUNTIME_MARK_LIB_H_

#include <Uefi.h>

/**
  Add EFI_MEMORY_RUNTIME to the 4 KB page containing PcdPsHoldAddress.

  Idempotent; safe to call more than once.

  @retval EFI_SUCCESS            The page is runtime-mapped (already or now)
  @retval Others                 gDS could not describe or update the page
**/
EFI_STATUS
EFIAPI
FajitaMarkPSHoldRuntime (
  VOID
  );

/**
  Add EFI_MEMORY_RUNTIME to the 4 KB page holding the shared-IMEM reset
  evidence block (FAJITA_RESET_EVIDENCE_ADDRESS, i.e. 0x146BF000).

  Idempotent; boot-services only (gDS is gone at runtime), which is fine: the
  constructor already did it while DXE was running.

  @retval EFI_SUCCESS            The page is runtime-mapped (already or now)
  @retval Others                 gDS could not describe or update the page
**/
EFI_STATUS
EFIAPI
FajitaMarkImemRuntime (
  VOID
  );

/**
  Add EFI_MEMORY_RUNTIME to the 4 KB page containing FAJITA_DLOAD_COOKIE_ADDR
  (0x01FD3000, TCSR_BOOT_MISC_DETECT), so the reset path can read the cookie
  back at runtime without faulting.

  Idempotent; boot-services only.

  @retval EFI_SUCCESS            The page is runtime-mapped (already or now)
  @retval Others                 gDS could not describe or update the page
**/
EFI_STATUS
EFIAPI
FajitaMarkTcsrRuntime (
  VOID
  );

/**
  Has FajitaMarkImemRuntime() succeeded?  Never touches gDS, so it is safe to
  call after ExitBootServices; used by the reset path as a "may I write this
  page" gate (writing an unmapped page would fault, i.e. hang the shutdown).
**/
BOOLEAN
EFIAPI
FajitaIsImemRuntimeMarked (
  VOID
  );

/**
  Has FajitaMarkTcsrRuntime() succeeded?  Never touches gDS.
**/
BOOLEAN
EFIAPI
FajitaIsTcsrRuntimeMarked (
  VOID
  );

#endif /* FAJITA_RUNTIME_MARK_LIB_H_ */
