/** @file FajitaRuntimeMarkLib.h

  Mark the PS_HOLD register page EFI_MEMORY_RUNTIME before ExitBootServices().

  Qualcomm's ResetSystemLib/Win does this for the "+PSHOLD" HWIO region in
  LibInitializeResetSystem(), then writes gPSHoldAddress from LibResetSystem()
  at runtime.  The page must be runtime-mapped or that write faults after
  ExitBootServices, i.e. the reset/shutdown silently does nothing.

  The call used to live in FajitaPonDxe.  Software cannot rely on driver load
  order to keep a page mapped, so it now runs from this library's constructor,
  which is linked into ResetSystemRuntimeDxe via FajitaResetSystemLib.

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

#endif /* FAJITA_RUNTIME_MARK_LIB_H_ */
