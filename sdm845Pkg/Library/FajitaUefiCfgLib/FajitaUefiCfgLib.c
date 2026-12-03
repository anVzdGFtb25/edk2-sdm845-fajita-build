/** @file FajitaUefiCfgLib.c

  Minimal replacement for Qualcomm's UefiCfgLib.

  Qualcomm parses uefiplat.cfg through UefiPlatCfg.c and stores the key/value
  pairs in a table that GetConfigValue() searches.  This build has no parser
  and does not embed the cfg, so the table below is frozen at build time from
  sdm845Pkg/Include/FajitaPlatformConfig.h -- which is itself generated from
  sdm845Pkg/Tools/uefiplat-fajita.cfg by gen_fajita_platform_config.py.

  The keys are the ones the vendored Qualcomm code asks for:
  ResetSystemLib/Win (PSHoldOffset, PSHoldSHFT) and CookieLib
  (DloadCookieAddr, DloadCookieValue, EDLCookieAddr).

  Copyright (c) 2026, OpenCode. All rights reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/DebugLib.h>

#include <FajitaPlatformConfig.h>
#include <Library/UefiCfgLib.h>

typedef struct {
  CONST CHAR8    *Name;
  UINT32         Value;
} FAJITA_CFG_VALUE;

STATIC CONST FAJITA_CFG_VALUE  mFajitaCfgValues[] = {
  { "PSHoldOffset",     FAJITA_PSHOLD_OFFSET      },
  { "PSHoldSHFT",       FAJITA_PSHOLD_SHIFT       },
  { "DloadCookieAddr",  FAJITA_DLOAD_COOKIE_ADDR  },
  { "DloadCookieValue", FAJITA_DLOAD_COOKIE_VALUE },
  { "EDLCookieAddr",    FAJITA_EDL_COOKIE_ADDR    },
  { "SharedIMEMBaseAddr", FAJITA_SHARED_IMEM_BASE },
};

/**
  Get config value created by parsing the platform config file

  @param  Key                    Pointer to ASCII parameter to search for in config file
  @param  Value                  On input pointer to buffer used to return value

  @retval EFI_SUCCESS            Successfully retrieved the entry
  @retval EFI_NOT_FOUND          Unable to find specified entry in config table
  @retval EFI_INVALID_PARAMETER  Key or Value is NULL
**/
EFI_STATUS
GetConfigValue (
  IN     CHAR8   *Key,
  IN OUT UINT32  *Value
  )
{
  UINTN  Index;

  if ((Key == NULL) || (Value == NULL)) {
    return EFI_INVALID_PARAMETER;
  }

  for (Index = 0; Index < sizeof (mFajitaCfgValues) / sizeof (mFajitaCfgValues[0]); Index++) {
    if (AsciiStrCmp (Key, mFajitaCfgValues[Index].Name) == 0) {
      *Value = mFajitaCfgValues[Index].Value;
      return EFI_SUCCESS;
    }
  }

  DEBUG ((DEBUG_ERROR, "FajitaUefiCfgLib: GetConfigValue(\"%a\") not found\n", Key));
  return EFI_NOT_FOUND;
}
