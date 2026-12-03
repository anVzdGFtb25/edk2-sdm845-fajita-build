/** @file FajitaHwioShim.h

  Minimal stand-in for Qualcomm's EFI_HWIO_PROTOCOL.MapRegion().

  Qualcomm's ResetSystemLib/Win finds the PS_HOLD register with

      HWIOProtocol->MapRegion (HWIOProtocol, "+PSHOLD", &gPSHoldAddress);

  and the address comes from the HWIO database generated out of uefiplat.cfg's
  [RegisterMap].  Our build has neither the HWIO protocol nor that database, so
  this library answers the same call shape for the one region we need, using
  the FixedPcd value that comes from FajitaPlatformConfig.h.

  Copyright (c) 2026, OpenCode. All rights reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#ifndef FAJITA_HWIO_SHIM_H_
#define FAJITA_HWIO_SHIM_H_

#include <Uefi.h>

/**
  Same shape as EFI_HWIO_PROTOCOL.MapRegion() minus the protocol pointer.

  Supported names:
    "+PSHOLD"  -> PcdPsHoldAddress (FAJITA_PSHOLD_ADDRESS, 0x0C264000,
                  uefiplat-fajita.cfg [RegisterMap] "PSHOLD")

  Any other name returns EFI_NOT_FOUND.

  @param[in]  Name      HWIO region name, e.g. "+PSHOLD"
  @param[out] Address   Receives the mapped register address

  @retval EFI_SUCCESS            Name is known, Address is filled in
  @retval EFI_INVALID_PARAMETER  Name or Address is NULL
  @retval EFI_NOT_FOUND          Name is not in the shim's table
**/
EFI_STATUS
EFIAPI
FajitaHwioMapRegion (
  IN  CONST CHAR8  *Name,
  OUT UINT8        **Address
  );

#endif /* FAJITA_HWIO_SHIM_H_ */
