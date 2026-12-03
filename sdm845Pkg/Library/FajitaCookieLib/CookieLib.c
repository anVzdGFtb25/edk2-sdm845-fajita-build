/*********************************************************************
 * @file CookieLib.c
 *
 * @brief Cookie support
 *
 * Copyright (c) 2016 by Qualcomm Technologies, Inc. All Rights Reserved.
 *
 *********************************************************************/
/*=======================================================================
                        Edit History

 when       who     what, where, why
 --------   ----    ---------------------------------------------------
 09/26/16   vk      Cleanup to make it baselib
 08/11/16   bh      Initial revision.

========================================================================*/

#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/DebugLib.h>
#include <Library/IoLib.h>

#include <Library/TzRuntimeLib.h>
#include <Library/CookieLib.h>

/*
  FAJITA PORT SHIM -- the only non-verbatim part of this file.

  Qualcomm's CookieLib reads DloadCookieAddr / DloadCookieValue out of
  uefiplat.cfg at runtime through UefiCfgLib::GetConfigValue().  Our sdm845
  UEFI build has no UefiCfgLib, so the values are frozen here, copied from

    QcomPkg/SDM845Pkg/Devices/OnePlus/enchilada/uefiplat.cfg
        DloadCookieAddr  = 0x01FD3000
        DloadCookieValue = 0x10

  uefiplat.cfg has no EDLCookieAddr, so ClearEDLCookie()/SetEDLCookie() keep
  using the QcomPkg/QcomPkg.dec defaults of PcdEDLCookieAddr /
  PcdEDLCookieSize / PcdEDLCookie0 -- which is exactly what the original code
  falls back to when GetConfigValue() fails:

    gQcomTokenSpaceGuid.PcdEDLCookieAddr|0x066BFFE0
    gQcomTokenSpaceGuid.PcdEDLCookieSize|12
    gQcomTokenSpaceGuid.PcdEDLCookie0|0x322A4F99

  Everything else in this file is byte-for-byte the Qualcomm source.
*/
#define DLOAD_COOKIE_ADDR   0x01FD3000
#define DLOAD_COOKIE_VALUE  0x10
#define EDL_COOKIE_ADDR     0x066BFFE0
#define EDL_COOKIE_SIZE     12
#define EDL_COOKIE0         0x322A4F99

STATIC
EFI_STATUS
GetConfigValue (
  IN  CONST CHAR8  *Name,
  OUT UINT32       *Value
  )
{
  if (AsciiStrCmp (Name, "DloadCookieAddr") == 0) {
    *Value = DLOAD_COOKIE_ADDR;
  } else if (AsciiStrCmp (Name, "DloadCookieValue") == 0) {
    *Value = DLOAD_COOKIE_VALUE;
  } else if (AsciiStrCmp (Name, "EDLCookieAddr") == 0) {
    *Value = EDL_COOKIE_ADDR;
  } else {
    *Value = 0;
    return EFI_NOT_FOUND;
  }

  return EFI_SUCCESS;
}

EFI_STATUS
EFIAPI
SetDLOADCookie(VOID)
{
  EFI_STATUS Status = EFI_SUCCESS;
  UINT32 mDloadCookieAddr = 0;
  UINT32 mDloadCookieValue = 0;
  UINT64 DloadCookieInfo[2];

  Status = GetConfigValue ("DloadCookieAddr", &mDloadCookieAddr);
  if ((Status != EFI_SUCCESS) || (mDloadCookieAddr == 0))
  {
    DEBUG ((EFI_D_ERROR, "DloadCookieAddr not found in uefiplat.cfg\r\n"));
    return Status;
  }

  Status = GetConfigValue ("DloadCookieValue", &mDloadCookieValue);
  if ((Status != EFI_SUCCESS) || (mDloadCookieValue == 0))
  {
    DEBUG ((EFI_D_ERROR, "DloadCookieValue not found in uefiplat.cfg\r\n"));
    return Status;
  }

/* For SW that supports new SCM call, we have the cookie size set to 0 */
  DloadCookieInfo[0] = mDloadCookieAddr;
  DloadCookieInfo[1] = mDloadCookieValue;
  Status = TzFastcall (TZ_IO_ACCESS_WRITE_ID, TZ_IO_ACCESS_WRITE_ID_PARAM_ID, DloadCookieInfo, 2);
  if (Status != EFI_SUCCESS)
  {
    DEBUG(( EFI_D_ERROR, "TzFastcall() failed for TZ_IO_ACCESS_WRITE_ID, Status = (0x%x)\r\n", Status));
  } 
  return Status;
}

EFI_STATUS
EFIAPI
ClearDLOADCookie(VOID)
{
  EFI_STATUS Status = EFI_SUCCESS;
  UINT32 mDloadCookieAddr = 0;
  UINT64 DloadCookieInfo[2];
    
  Status = GetConfigValue ("DloadCookieAddr", &mDloadCookieAddr);
  if ((Status != EFI_SUCCESS) || (mDloadCookieAddr == 0))
  {
    DEBUG ((EFI_D_ERROR, "DloadCookieAddr not found in uefiplat.cfg\r\n"));
    return Status;
  }
   
 /* For SW that supports new SCM call, we have the cookie size set to 0 */
  DloadCookieInfo[0] = mDloadCookieAddr;
  DloadCookieInfo[1] = 0x0;
  Status = TzFastcall (TZ_IO_ACCESS_WRITE_ID, TZ_IO_ACCESS_WRITE_ID_PARAM_ID, DloadCookieInfo, 2);
  if (Status != EFI_SUCCESS)
  {
    DEBUG(( EFI_D_ERROR, "TzFastcall() failed for TZ_IO_ACCESS_WRITE_ID, Status = (0x%x)\r\n", Status));
  }

  return Status;
}

EFI_STATUS
EFIAPI
ClearDLOADCookieRuntime(
  UINTN mDloadCookieAddr
  )
{
  EFI_STATUS Status = EFI_SUCCESS;
  UINT64 DloadCookieInfo[2];  

  if (mDloadCookieAddr == 0)
    return EFI_INVALID_PARAMETER;
 
  /* For SW that supports new SCM call, we have the cookie size set to 0 */
  DloadCookieInfo[0] = mDloadCookieAddr;
  DloadCookieInfo[1] = 0x0;
  Status = TzFastcall (TZ_IO_ACCESS_WRITE_ID, TZ_IO_ACCESS_WRITE_ID_PARAM_ID, DloadCookieInfo, 2);
  if (Status != EFI_SUCCESS)
  {
    DEBUG(( EFI_D_ERROR, "TzFastcall() failed for TZ_IO_ACCESS_WRITE_ID, Status = (0x%x)\r\n", Status));
  }

  return Status;
}

BOOLEAN
EFIAPI
IsDLOADCookieSet ( VOID )
{
  EFI_STATUS Status = EFI_SUCCESS;
  UINT32 mDloadCookieAddr = 0;
  UINT64 DloadCookieInfo[2] = {0};


  Status = GetConfigValue ("DloadCookieAddr", &mDloadCookieAddr);
  if ((Status != EFI_SUCCESS) || (mDloadCookieAddr == 0))
  {
    DEBUG ((EFI_D_ERROR, "DloadCookieAddr not found in uefiplat.cfg\r\n"));
    return FALSE;
  }

  /* Only check the bits indicated by the cookie */
  /*Bits 20 to 23 are reserved for XBL dload cookies */
  DloadCookieInfo[0] = mDloadCookieAddr;
  Status = TzFastcall (TZ_IO_ACCESS_READ_ID, TZ_IO_ACCESS_READ_ID_PARAM_ID, DloadCookieInfo, 1);
  if (Status != EFI_SUCCESS)
  {
   DEBUG(( EFI_D_ERROR, "TzFastcall() failed for TZ_IO_ACCESS_WRITE_ID, Status = (0x%x)\r\n", Status));
  }

  if ( DloadCookieInfo[0] & DLOAD_MODE_BIT_MASK)
  {
    return TRUE;
  }
  else
  {
    return FALSE;
  }
   
}


EFI_STATUS
EFIAPI
SetEDLCookie(VOID)
{
  EFI_STATUS Status = EFI_SUCCESS;
  UINT32 mEDLCookieAddr = 0;
  UINT64 EDLCookieValue[2];

  Status = GetConfigValue ("DloadCookieAddr", &mEDLCookieAddr);
  if ((Status != EFI_SUCCESS) || (mEDLCookieAddr == 0))
  {
    DEBUG ((EFI_D_WARN, "EDLCookieAddr not found in uefiplat.cfg. Using PcdEDLCookieAddr.\r\n"));
    mEDLCookieAddr = EDL_COOKIE_ADDR;
  }
  
  EDLCookieValue[0] = mEDLCookieAddr;
  EDLCookieValue[1] = 0x1;
  Status = TzFastcall (TZ_IO_ACCESS_WRITE_ID, TZ_IO_ACCESS_WRITE_ID_PARAM_ID, EDLCookieValue, 2);
  if (Status != EFI_SUCCESS)
  {
    DEBUG(( EFI_D_ERROR, "TzFastcall() failed for TZ_IO_ACCESS_WRITE_ID, Status = (0x%x)\r\n", Status));
  }
  return Status;
}

EFI_STATUS
EFIAPI
ClearEDLCookie(VOID)
{
  EFI_STATUS Status = EFI_SUCCESS;
  UINT32 mEDLCookieAddr = 0;
  UINT64 PcdEDLCookie[2];
  
  Status = GetConfigValue ("EDLCookieAddr", &mEDLCookieAddr);
  if ((Status != EFI_SUCCESS) || (mEDLCookieAddr == 0))
  {
    DEBUG ((EFI_D_WARN, "EDLCookieAddr not found in uefiplat.cfg. Using PcdEDLCookieAddr.\r\n"));
    mEDLCookieAddr = EDL_COOKIE_ADDR;
  }

  if(EDL_COOKIE_SIZE == 4) {
    /* Only clear the bit indicated by the cookie */
    PcdEDLCookie[0] = MmioRead32(mEDLCookieAddr) & ~EDL_COOKIE0;
    PcdEDLCookie[1] = 0;
    Status = TzFastcall (TZ_FORCE_DLOAD_ID, TZ_FORCE_DLOAD_ID_PARAM_ID, PcdEDLCookie, 2);
    if (Status != EFI_SUCCESS)
    {
      DEBUG(( EFI_D_ERROR, "TzFastcall() failed for TZ_IO_ACCESS_WRITE_ID, Status = (0x%x)\r\n", Status));
    }
  }
  else {
    /* Clear the cookies */
    MmioWrite32(mEDLCookieAddr, 0);
    MmioWrite32(mEDLCookieAddr + 4, 0);
    MmioWrite32(mEDLCookieAddr + 8, 0);
  }

  return Status;
}

