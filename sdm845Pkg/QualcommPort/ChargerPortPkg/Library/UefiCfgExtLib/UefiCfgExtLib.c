/** @file UefiCfgExtLib.c

  The two UefiCfgLib entry points that QcomLib needs but our UefiCfgLib
  instance does not implement.

  UefiCfgLib is answered by sdm845Pkg/Library/FajitaUefiCfgLib, which only
  carries GetConfigValue() because that is the only entry point this tree uses.
  QcomLib's DebugFvLoader.c, however, references GetConfigString() and
  GetMemRegionInfoByName().  Linking that object file forces both symbols to
  exist.

  Neither is reachable from the charger path: DebugFvLoader only runs when the
  platform asks QcomLib to mount a tools FV or a PIL image from flash.  This
  library answers EFI_NOT_FOUND, which is exactly what UefiCfgLib answers when
  the requested key/region is absent from uefiplat.cfg.

  Linked as "NULL|..." into the charger modules only, so it cannot affect
  anything else in the image.

  Copyright (c) 2026, OpenCode. All rights reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>

#include <Library/DebugLib.h>
#include <Library/UefiCfgLib.h>

EFI_STATUS
EFIAPI
GetConfigString (
  IN     CHAR8   *Key,
  IN OUT CHAR8   *Value,
  IN OUT UINTN   *ValBuffSize
  )
{
  DEBUG ((DEBUG_WARN, "%a: \"%a\" is not in the platform config table\n", __FUNCTION__, Key));
  return EFI_NOT_FOUND;
}

EFI_STATUS
EFIAPI
GetMemRegionInfoByName (
  IN     CHAR8         *RegionName,
  IN OUT MemRegionInfo *MemoryRegion
  )
{
  DEBUG ((DEBUG_WARN, "%a: region \"%a\" is not in the memory region table\n", __FUNCTION__, RegionName));
  return EFI_NOT_FOUND;
}
