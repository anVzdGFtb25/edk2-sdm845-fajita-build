/** @file FajitaHwioShim.c

  Minimal stand-in for Qualcomm's EFI_HWIO_PROTOCOL.MapRegion().

  This is a shim, not Qualcomm code: the original library looks the name up in
  the HWIO database generated from uefiplat.cfg.  Only "+PSHOLD" is needed by
  FajitaResetSystemLib, so the table has exactly that one entry and its value
  comes from the PCD generated out of uefiplat-fajita.cfg.

  Copyright (c) 2026, OpenCode. All rights reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/DebugLib.h>
#include <Library/PcdLib.h>

#include <FajitaPlatformConfig.h>
#include <Library/FajitaHwioShim.h>

/*
  Keep the DSC/decimal PCD in sync with the generated config header.
*/
#if FixedPcdGet32 (PcdPsHoldAddress) != FAJITA_PSHOLD_ADDRESS
#error "PcdPsHoldAddress does not match FAJITA_PSHOLD_ADDRESS (uefiplat-fajita.cfg)"
#endif

EFI_STATUS
EFIAPI
FajitaHwioMapRegion (
  IN  CONST CHAR8  *Name,
  OUT UINT8        **Address
  )
{
  if ((Name == NULL) || (Address == NULL)) {
    return EFI_INVALID_PARAMETER;
  }

  if (AsciiStrCmp (Name, "+PSHOLD") == 0) {
    *Address = (UINT8 *)(UINTN)FixedPcdGet32 (PcdPsHoldAddress);
    return EFI_SUCCESS;
  }

  DEBUG ((DEBUG_ERROR, "FajitaHwioShim: MapRegion(\"%a\") is not in the shim table\n", Name));
  *Address = NULL;
  return EFI_NOT_FOUND;
}
