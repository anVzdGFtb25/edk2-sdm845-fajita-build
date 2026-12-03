/** @file QcomUefiCfgLib.c

  EDK2 port replacement for Qualcomm's UefiCfgLib (Library/UefiConfigLib).

  Qualcomm's original is a *pass-through*: UefiCfgLib.c loads a shared library
  ("UEFI Config Lib") out of a ShLib HOB that ShLibMgr builds at boot, and
  forwards the four calls to it.  This firmware has neither ShLibMgr nor an
  uefiplat.cfg parser, so the pass-through would answer EFI_NOT_READY for
  everything.

  This implementation answers the same four API calls from the fajita cfg,
  frozen at build time into FajitaCfg.h (generated from
  sdm845Pkg/Tools/uefiplat-fajita.cfg).  Only the plumbing is new; the data
  and the semantics are Qualcomm's.

  Not Qualcomm code.  Copyright (c) 2026, OpenCode.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/UefiCfgLib.h>
#include <MemRegionInfo.h>

//
// cfg cache-attribute spelling -> ARM_MEMORY_REGION_ATTRIBUTES
//
#define QCOM_CFG_ARM_ATTR_WRITE_BACK     ARM_MEMORY_REGION_ATTRIBUTE_WRITE_BACK
#define QCOM_CFG_ARM_ATTR_WRITE_BACK_XN  ARM_MEMORY_REGION_ATTRIBUTE_WRITE_BACK  /* no *_XN in this edk2 */
#define QCOM_CFG_ARM_ATTR_UNCACHED_UNBUFFERED_XN \
  ARM_MEMORY_REGION_ATTRIBUTE_UNCACHED_UNBUFFERED
#define QCOM_CFG_ARM_ATTR_NS_DEVICE      ARM_MEMORY_REGION_ATTRIBUTE_DEVICE

#include <FajitaCfg.h>

typedef struct {
  CONST CHAR8  *Label;
  UINT64       Base;
  UINT64       Size;
} FAJITA_MEM_REGION;

STATIC CONST FAJITA_MEM_REGION  mMemRegions[] = {
#define X(_label, _base, _size, _attr)  { _label, _base, _size },
  FAJITA_CFG_MEMMAP_LIST (X)
#undef X
};

typedef struct {
  CONST CHAR8  *Key;
  UINT32       Value;
} FAJITA_CFG_VALUE;

STATIC CONST FAJITA_CFG_VALUE  mCfgValues[] = {
  { "PSHoldOffset",     FAJITA_CFG_PSHOLD_OFFSET      },
  { "PSHoldSHFT",       FAJITA_CFG_PSHOLD_SHIFT       },
  { "DloadCookieAddr",  FAJITA_CFG_DLOAD_COOKIE_ADDR  },
  { "DloadCookieValue", FAJITA_CFG_DLOAD_COOKIE_VALUE },
  { "EDLCookieAddr",    FAJITA_CFG_EDL_COOKIE_ADDR    },
  { "SharedIMEMBaseAddr", FAJITA_CFG_SHARED_IMEM_BASE },
};

STATIC
ARM_MEMORY_REGION_ATTRIBUTES
CacheAttrByName (
  IN CONST CHAR8  *Label
  )
{
#define X(_label, _base, _size, _attr)                          \
  if (AsciiStrCmp (Label, _label) == 0) { return _attr; }
  FAJITA_CFG_MEMMAP_LIST (X)
#undef X
  return ARM_MEMORY_REGION_ATTRIBUTE_WRITE_BACK;
}

STATIC
EFI_MEMORY_TYPE
MemoryTypeByName (
  IN CONST CHAR8  *Label
  )
{
  //
  // The cfg marks the reserved carve-outs (Display Reserved, SMEM, ABOOT FV,
  // MLVM, Kernel) with "Reserv"; everything else is firmware-owned.
  //
  if ((AsciiStrCmp (Label, "Display Reserved") == 0) ||
      (AsciiStrCmp (Label, "SMEM") == 0) ||
      (AsciiStrCmp (Label, "ABOOT FV") == 0) ||
      (AsciiStrCmp (Label, "MLVM") == 0) ||
      (AsciiStrCmp (Label, "Kernel") == 0))
  {
    return EfiReservedMemoryType;
  }

  return EfiBootServicesData;
}

/**
  Get memory region info by region name.

  @param  RegionName     ASCII label, as spelled in uefiplat.cfg [MemoryMap]
  @param  MemoryRegion   Receives base / size / attributes

  @retval EFI_SUCCESS    Found
  @retval EFI_NOT_FOUND  No such label
**/
EFI_STATUS
EFIAPI
GetMemRegionInfoByName (
  IN  CHAR8         *RegionName,
  OUT MemRegionInfo *MemoryRegion
  )
{
  UINTN  Index;

  if ((RegionName == NULL) || (MemoryRegion == NULL)) {
    return EFI_INVALID_PARAMETER;
  }

  for (Index = 0; Index < ARRAY_SIZE (mMemRegions); Index++) {
    if (AsciiStrCmp (RegionName, mMemRegions[Index].Label) == 0) {
      ZeroMem (MemoryRegion, sizeof (*MemoryRegion));
      AsciiStrnCpyS (
        MemoryRegion->Name,
        sizeof (MemoryRegion->Name),
        mMemRegions[Index].Label,
        sizeof (MemoryRegion->Name) - 1
        );
      MemoryRegion->MemBase         = mMemRegions[Index].Base;
      MemoryRegion->MemSize         = mMemRegions[Index].Size;
      MemoryRegion->BuildHobOption  = AddMem;
      MemoryRegion->ResourceType    = EFI_RESOURCE_SYSTEM_MEMORY;
      MemoryRegion->ResourceAttribute =
        EFI_RESOURCE_ATTRIBUTE_PRESENT | EFI_RESOURCE_ATTRIBUTE_INITIALIZED |
        EFI_RESOURCE_ATTRIBUTE_TESTED  | EFI_RESOURCE_ATTRIBUTE_UNCACHEABLE |
        EFI_RESOURCE_ATTRIBUTE_WRITE_COMBINEABLE |
        EFI_RESOURCE_ATTRIBUTE_WRITE_THROUGH_CACHEABLE |
        EFI_RESOURCE_ATTRIBUTE_WRITE_BACK_CACHEABLE;
      MemoryRegion->MemoryType      = MemoryTypeByName (RegionName);
      MemoryRegion->CacheAttributes = CacheAttrByName (RegionName);
      return EFI_SUCCESS;
    }
  }

  DEBUG ((DEBUG_ERROR, "QcomUefiCfgLib: region \"%a\" not found\n", RegionName));
  return EFI_NOT_FOUND;
}

/**
  Get config value as UINT32.

  @param  Key    Parameter name
  @param  Value  Receives the value

  @retval EFI_SUCCESS    Found
  @retval EFI_NOT_FOUND  No such key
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

  for (Index = 0; Index < ARRAY_SIZE (mCfgValues); Index++) {
    if (AsciiStrCmp (Key, mCfgValues[Index].Key) == 0) {
      *Value = mCfgValues[Index].Value;
      return EFI_SUCCESS;
    }
  }

  return EFI_NOT_FOUND;
}

/**
  Get config value as UINT64.

  @param  Key    Parameter name
  @param  Value  Receives the value
**/
EFI_STATUS
GetConfigValue64 (
  IN     CHAR8   *Key,
  IN OUT UINT64  *Value
  )
{
  EFI_STATUS  Status;
  UINT32      Value32;

  if (Value == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  Status = GetConfigValue (Key, &Value32);
  if (!EFI_ERROR (Status)) {
    *Value = Value32;
  }

  return Status;
}

/**
  Get a config string.  fajita's cfg carries no string parameters that the
  firmware consumes, so this always reports "not found".

  @param  Key          Parameter name
  @param  Value        Receives the string
  @param  ValBuffSize  In: buffer size.  Out: bytes written.
**/
EFI_STATUS
GetConfigString (
  IN     CHAR8  *Key,
  IN OUT CHAR8  *Value,
  IN OUT UINTN  *ValBuffSize
  )
{
  if ((Key == NULL) || (Value == NULL) || (ValBuffSize == NULL)) {
    return EFI_INVALID_PARAMETER;
  }

  return EFI_NOT_FOUND;
}

/**
  Get a config value from a caller-supplied ConfigPair table.

  @param  Key           Parameter name
  @param  Value         Receives the value
  @param  ConfigTblPtr  Table to search
  @param  ConfigCnt     Number of entries
**/
EFI_STATUS
GetConfigValFromTable (
  IN     CHAR8       *Key,
  IN OUT UINT32      *Value,
  IN     ConfigPair  *ConfigTblPtr,
  IN     UINTN       ConfigCnt
  )
{
  UINTN  Index;

  if ((Key == NULL) || (Value == NULL) || (ConfigTblPtr == NULL)) {
    return EFI_INVALID_PARAMETER;
  }

  for (Index = 0; Index < ConfigCnt; Index++) {
    if ((ConfigTblPtr[Index].Key != NULL) &&
        (AsciiStrCmp (Key, ConfigTblPtr[Index].Key) == 0))
    {
      // Values in the table are ASCII decimal or 0x-prefixed hex.
      if ((ConfigTblPtr[Index].Value[0] == '0') &&
          ((ConfigTblPtr[Index].Value[1] == 'x') ||
           (ConfigTblPtr[Index].Value[1] == 'X')))
      {
        *Value = (UINT32)AsciiStrHexToUintn (ConfigTblPtr[Index].Value);
      } else {
        *Value = (UINT32)AsciiStrDecimalToUintn (ConfigTblPtr[Index].Value);
      }

      return EFI_SUCCESS;
    }
  }

  return EFI_NOT_FOUND;
}
