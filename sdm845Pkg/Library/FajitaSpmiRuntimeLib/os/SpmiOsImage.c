/** @file
  Fajita SPMI OS glue for UEFI.

  Adapted verbatim from Qualcomm boot_images
  QcomPkg/Library/SPMILib/src/platform/os/xbl/SpmiOsImage.c, with the
  platform PCDs replaced by the fixed SDM845 PMIC arbiter window described
  in the fajita device tree (qcom,spmi@c440000 / arb base 0x0C400000).

  Copyright (c) Qualcomm Technologies, Inc. and/or its subsidiaries.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <PiDxe.h>
#include <Library/BaseLib.h>
#include <Library/DebugLib.h>
#include <Library/IoLib.h>
#include <Library/TimerLib.h>
#include <Library/UefiBootServicesTableLib.h>

#include "SpmiOs.h"
#include "SpmiBus_Os.h"
#include "SpmiTypes.h"
#include "SpmiBusCfg.h"
#include "PmicArb.h"
#include "TimetickUEFI.h"

/* PMIC arbiter window as described by the fajita DTS: */
/*   qcom,spmi@c440000  core   0xc440000 size 0x1100    */
/*                       chnls  0xc600000 size 0x2000000 */
/*                       cnfg   0xc40a000 size 0x26000   */
#define QCOM_SPMI_ARB_BASE_PHYSICAL   0x0C400000U
//
// SPMIMemoryMapSize in Qualcomm's SDM845 tree is 0x2800 **pages**
// (QcomPkg/SDM845Pkg/Common/Common.dsc.inc:170).  SPMIRuntime.c does
// SetMemorySpaceAttributes(..., EFI_PAGE_SIZE * mapSize, ...), so this value
// must stay in pages: 0x2800 * 4 KB = 0x02800000 (40 MB), which covers the
// channel block at +0x200000 and the observer block at +0x02200000.
//
#define QCOM_SPMI_ARB_MAP_SIZE        0x2800U

extern SpmiInfo *pSpmiBlockInfo;

STATIC UINTN  gPmicArbSpmiVirtualAddress = 0;

STATIC
Spmi_Result
SpmiOs_GetPmicArbBaseAddr (
  OUT void **Addr
  )
{
  UINTN  AddrInt;

  if (gPmicArbSpmiVirtualAddress == 0) {
    SpmiBus_OsGetCoreBaseAddress (0, &AddrInt);
  } else {
    AddrInt = gPmicArbSpmiVirtualAddress;
  }

  *Addr = (void *)AddrInt;
  return SPMI_SUCCESS;
}

Spmi_Result
SpmiOs_Init (
  OUT SpmiInfo **ppSpmiInfo
  )
{
  Spmi_Result  Result;

  Result = SpmiOs_GetPmicArbBaseAddr ((void **)&pSpmiBlockInfo->devices[0].baseAddrs);
  if (Result != SPMI_SUCCESS) {
    return Result;
  }

  *ppSpmiInfo = pSpmiBlockInfo;
  return SPMI_SUCCESS;
}

boolean
SpmiOs_HandleTransactionError (
  IN SpmiDevInfo  *pDev,
  IN Spmi_Result  *Result,
  IN PmicArbCmd   Cmd,
  IN uint8        SlaveId,
  IN uint16       Address,
  IN uint8        Tries
  )
{
  boolean      Retry = FALSE;

  //
  // SDM845 (config/hoya/845/SpmiBlock.c) sets .dynamicChannelMode = FALSE and
  // uses a fully static periph->channel map, so this retry path is never taken
  // on this target; it is kept only for parity with Qualcomm's SpmiOsImage.c.
  //
  if (pDev->dynamicChannelMode && (*Result == SPMI_FAILURE_CHANNEL_NOT_FOUND)) {
    Spmi_Result            CfgResult;
    SpmiBusCfg_ChannelCfg  ChanCfg;
    uint8                  Periph = (uint8)REG_ADDR_TO_PERIPH_ID (Address);

    ChanCfg.slaveId        = SlaveId;
    ChanCfg.periphId       = Periph;
    ChanCfg.periphOwnerMask = (uint16)pSpmiBlockInfo->owner;
    ChanCfg.irqOwnerMask   = 0;

    if ((CfgResult = SpmiBusCfg_ConfigureChannels ((uint8)pDev->uDevIdx, &ChanCfg, 1)) != SPMI_SUCCESS) {
      *Result = CfgResult;
    } else {
      Retry = TRUE;
    }
  }

  return Retry;
}

void
SpmiOs_Wait (
  IN uint32 MicroSeconds
  )
{
  MicroSecondDelay (MicroSeconds);
}

Spmi_Result
SpmiOs_Malloc (
  IN  uint32  Size,
  OUT void    **Buf
  )
{
  return SPMI_FAILURE_FUNCTIONALITY_NOT_SUPPORTED;
}

Spmi_Result
SpmiOs_Free (
  IN void  *Buf
  )
{
  return SPMI_FAILURE_FUNCTIONALITY_NOT_SUPPORTED;
}

Spmi_Result
SpmiOs_RegisterISR (
  IN SpmiDevInfo     *pDev,
  IN SpmiOs_IsrPtr   Isr
  )
{
  return SPMI_FAILURE_FUNCTIONALITY_NOT_SUPPORTED;
}

SpmiOs_ClkStatus
SpmiOs_GetSerialClkState (
  IN SpmiDevInfo  *pDev
  )
{
  return SPMI_CLK_STATUS_NOT_SUPPORTED;
}

SpmiOs_ClkStatus
SpmiOs_GetAhbClkState (
  IN SpmiDevInfo  *pDev
  )
{
  return SPMI_CLK_STATUS_NOT_SUPPORTED;
}

uint64
SpmiOs_GetTimeTick (
  VOID
  )
{
  static BOOLEAN        TimetickInitialized = FALSE;
  Timetick_time_64Type  Ticks;

  //
  // Qualcomm's SpmiOs_GetTimeTick() is a thin wrapper around the platform
  // timer.  Modules that never call Timetick_RunTimeInit() (e.g. FajitaPonDxe)
  // still need QTimerBase programmed, so do the one-time Timetick_Init() here.
  // In the SPMI runtime driver Timetick_RunTimeInit() has already run, and
  // Timetick_Init() becomes a no-op once QTimerBaseRunTime is set.
  //
  if (!TimetickInitialized) {
    if (Timetick_Init () != EFI_SUCCESS) {
      return (uint64)GetPerformanceCounter ();
    }

    TimetickInitialized = TRUE;
  }

  if (Timetick_GetCount (TIMETICK_QTIMER, &Ticks) != EFI_SUCCESS) {
    return (uint64)GetPerformanceCounter ();
  }

  return (uint64)Ticks;
}

Spmi_Result
SpmiBus_OsGetCoreBaseAddress (
  IN  uint32  CoreIndex,
  OUT UINTN   *Address
  )
{
  if (Address == NULL) {
    return SPMI_FAILURE_INVALID_PARAMETER;
  }

  switch (CoreIndex) {
    case 0:
      *Address = QCOM_SPMI_ARB_BASE_PHYSICAL;
      break;
    default:
      return SPMI_FAILURE_INVALID_BUS_ID;
  }

  return SPMI_BUS_SUCCESS;
}

Spmi_Result
SpmiBus_OsSetCoreBaseAddress (
  IN uint32  CoreIndex,
  IN UINTN   Address
  )
{
  switch (CoreIndex) {
    case 0:
      gPmicArbSpmiVirtualAddress = Address;
      break;
    default:
      return SPMI_FAILURE_INVALID_BUS_ID;
  }

  return SPMI_BUS_SUCCESS;
}

Spmi_Result
SpmiBus_OsGetCoreMemoryMapSize (
  IN  uint32  CoreIndex,
  OUT uint32  *MemMapSize
  )
{
  if (MemMapSize == NULL) {
    return SPMI_FAILURE_INVALID_PARAMETER;
  }

  switch (CoreIndex) {
    case 0:
      *MemMapSize = QCOM_SPMI_ARB_MAP_SIZE;
      break;
    default:
      return SPMI_FAILURE_INVALID_BUS_ID;
  }

  return SPMI_BUS_SUCCESS;
}
