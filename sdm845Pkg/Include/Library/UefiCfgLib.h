/** @file UefiCfgLib.h

  GetConfigValue() definition from Qualcomm's UefiCfgLib, trimmed to the one
  call this tree makes.

  Copyright (c) 2012-2015 Qualcomm Technologies, Inc.  All Rights Reserved.

**/

/*=============================================================================
                              EDIT HISTORY


 when       who     what, where, why
 --------   ---     -----------------------------------------------------------
 04/18/14   vk      Move to MemRegionInfo.h
 10/18/14   jb      Add allocate only declaration
 05/22/14   vk      Revert type change
 05/19/14   vk      GetConfigValue64 support
 10/18/13   vk      Update MemRegionInfo struct members
 06/11/13   niting    Added func to get config value from an input table
 01/15/12   vk      Initial Version

=============================================================================*/
/*
  FAJITA PORT NOTE

  Qualcomm's UefiCfgLib parses uefiplat.cfg at boot (UefiPlatCfg.c in XBLCore)
  and hands the values out through this call.  Our sdm845 UEFI build has no
  parser, so sdm845Pkg/Library/FajitaUefiCfgLib answers the same call with the
  values from uefiplat-fajita.cfg, frozen into FajitaPlatformConfig.h.

  Only GetConfigValue() is provided; nothing in this tree uses the memory map
  / string / 64-bit variants.

  Copyright (c) 2026, OpenCode. All rights reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent
*/
#ifndef __UEFI_CFG_LIB__H__
#define __UEFI_CFG_LIB__H__

#include <Uefi.h>

/**
  Get config value created by parsing the platform config file

  @param  Key                    Pointer to ASCII parameter to search for in config file
  @param  Value                  On input pointer to buffer used to return value

  @retval EFI_SUCCESS            Successfully retrieved the entry
  @retval EFI_NOT_FOUND          Unable to find specified entry in config table
  @retval EFI_NOT_READY          Error: Config SharedLib is not initialized
  @retval EFI_INVALID_PARAMETER  Key or Value is NULL
**/
EFI_STATUS
GetConfigValue (IN CHAR8* Key, IN OUT UINT32* Value);

#endif /* __UEFI_CFG_LIB__H__ */
