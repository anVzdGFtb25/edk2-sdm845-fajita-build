/** @file FajitaRuntimeMarkLib.h

  Mark the PS_HOLD register page EFI_MEMORY_RUNTIME before
  ExitBootServices():

    0x0C264000  PS_HOLD (`+PSHOLD`, uefiplat-fajita.cfg PSHOLD)

  Qualcomm's ResetSystemLib/Win does the same for the "+PSHOLD" HWIO region in
  LibInitializeResetSystem(), then writes gPSHoldAddress from LibResetSystem()
  at runtime.  That page must be runtime-mapped or the write faults after
  ExitBootServices, i.e. the reset/shutdown silently does nothing (or hangs).

  Nothing else is marked.  The qcom-evidence branch also marked shared IMEM
  (0x146BF000) and TCSR (0x01FD3000) so the reset path could record a
  last-reset evidence block; qcom-evidence-safe drops both the writes and the
  marks so only the original PS_HOLD behaviour remains.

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
