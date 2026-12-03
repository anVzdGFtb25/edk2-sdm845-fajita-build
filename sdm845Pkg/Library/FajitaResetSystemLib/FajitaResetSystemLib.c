/** @file
  Fajita (OnePlus 6T) ResetSystemLib.

  This is a 1:1 port of Qualcomm's own UEFI implementation,
  boot_images/QcomPkg/Library/ResetSystemLib/Win/ResetSystemLib.c:

      EfiResetShutdown          -> PmicReset (PM_PON_RESET_CFG_NORMAL_SHUTDOWN)
      EfiResetCold              -> PmicReset (PM_PON_RESET_CFG_HARD_RESET)
      EfiResetWarm              -> PmicReset (PM_PON_RESET_CFG_WARM_RESET)
      EfiResetPlatformSpecific  -> PmicReset (PM_PON_RESET_CFG_HARD_RESET)

  and in every case the last action is MmioWrite32 (PS_HOLD, 0) followed by a
  dead loop.  There is deliberately no PSCI call: Qualcomm's library does not
  use PSCI, and on fajita a PSCI SYSTEM_RESET left the boot ROM in download
  mode (the phone rebooted into EDL / 9008).

  The PMIC PON registers are written at runtime through Qualcomm's SPMI engine
  (QcomPkg SPMILib + SPMIRuntimeLib), which SPMIRuntimeLibInitialize() has
  marked as EFI_MEMORY_RUNTIME.  Writing the reset type at reset time is
  mandatory because the type differs per reset reason and PON state is
  volatile.

  Two steps are additionally taken from the Android kernel's do_msm_poweroff()
  / do_msm_restart() (msm-poweroff.c), which Qualcomm's Windows library does
  not need but fajita does, because our XBL treats a stale IMEM download cookie
  as a request to enter EDL:

      set_dload_mode (0)      - clear the IMEM download cookie
      scm_disable_sdi ()      - SCM BOOT / WDOG_DEBUG_BOOT_PART

  Both are now the vendored Qualcomm implementations instead of hand-written
  SCM sequences: ClearDLOADCookie() from QcomPkg CookieLib.c (TZ_IO_ACCESS_WRITE
  of 0 to DloadCookieAddr = TCSR_BOOT_MISC_DETECT) and SDIDisable() from
  QcomPkg SDILib.c (TZ_CONFIG_HW_FOR_RAM_DUMP).

  Copyright (c) 2026, OpenCode. All rights reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Library/ArmSmcLib.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/CookieLib.h>
#include <Library/DebugLib.h>
#include <Library/FajitaHwioShim.h>
#include <Library/IoLib.h>
#include <Library/ResetSystemLib.h>
#include <Library/SDILib.h>

#include "SpmiBus.h"
#include "SpmiTypes.h"
#include "FajitaPmicPon.h"

#include <FajitaPlatformConfig.h>

//
// SCM
//
#define SCM_SIP_FNID(s, c) \
  (0x02000000U | ((((s) & 0xFFU) << 8) | ((c) & 0xFFU)))

#define SCM_SVC_PWR                  0x9U
#define SCM_IO_DISABLE_PMIC_ARBITER  0x1U
#define SCM_IO_DEASSERT_PS_HOLD      0x2U

#define SCM_ARGS_1  0x1U

//
// Runtime-safe busy wait (no boot services, no timer library).
//
#define PSHOLD_WAIT_SPINS  0x20000000ULL

STATIC
VOID
FajitaBusyWait (
  IN UINT64  Spins
  )
{
  volatile UINT64  Count;

  Count = 0;
  while (Count < Spins) {
    Count++;
  }
}

STATIC
UINT64
ScmSipCall (
  IN UINT32  FnId,
  IN UINT64  Arg0,
  IN UINT64  Arg1,
  IN UINT64  ArgInfo
  )
{
  ARM_SMC_ARGS  Args;

  ZeroMem (&Args, sizeof (Args));
  Args.Arg0 = FnId;
  Args.Arg1 = Arg0;
  Args.Arg2 = Arg1;
  Args.Arg6 = ArgInfo;
  ArmCallSmc (&Args);
  return Args.Arg0;
}

/**
  set_dload_mode(0) + scm_disable_sdi() from msm-poweroff.c.

  Thin wrapper around the vendored Qualcomm libraries: ClearDLOADCookie()
  (QcomPkg CookieLib.c) and SDIDisable() (QcomPkg SDILib.c).
**/
STATIC
VOID
FajitaClearDloadModeAndSdi (
  VOID
  )
{
  EFI_STATUS  Status;

  Status = ClearDLOADCookie ();
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "FajitaReset: ClearDLOADCookie failed (0x%lx)\n", Status));
  }

  Status = SDIDisable ();
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "FajitaReset: SDIDisable failed (0x%lx)\n", Status));
  }
}

/**
  The shared tail of Qualcomm's LibResetSystem(): program the PON reset type,
  then drop PS_HOLD.  The PMIC performs the reset/power-off immediately, so
  nothing after this should be reached.
**/
STATIC
VOID
FajitaPonReset (
  IN UINT8  ResetType
  )
{
  EFI_STATUS   Status;
  Spmi_Result  SpmiStatus;
  UINT8        *PSHold;

  SpmiStatus = SpmiBus_Init ();
  if (SpmiStatus == SPMI_SUCCESS) {
    //
    // Qualcomm pm_pon_ps_hold_cfg(): disable reset, wait 10 sleep clock
    // cycles, write the reset type, re-enable reset.
    //
    Status = FajitaPmicPonPowerOff (ResetType);
  } else {
    Status = EFI_DEVICE_ERROR;
  }

  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "FajitaReset: PON write failed (%r)\n", Status));
  }

  FajitaClearDloadModeAndSdi ();

  //
  // halt_spmi_pmic_arbiter(): no SPMI transaction may be in flight while
  // PS_HOLD is dropped.
  //
  ScmSipCall (
    SCM_SIP_FNID (SCM_SVC_PWR, SCM_IO_DISABLE_PMIC_ARBITER),
    0,
    0,
    SCM_ARGS_1
    );

  //
  // deassert_ps_hold(): write the PSHOLD register.  Qualcomm gets the address
  // from HWIOProtocol->MapRegion("+PSHOLD") in LibInitializeResetSystem();
  // FajitaHwioShim answers the same call with PcdPsHoldAddress, which comes
  // from uefiplat-fajita.cfg [RegisterMap] "PSHOLD".
  //
  ScmSipCall (
    SCM_SIP_FNID (SCM_SVC_PWR, SCM_IO_DEASSERT_PS_HOLD),
    0,
    0,
    SCM_ARGS_1
    );

  PSHold = NULL;
  Status = FajitaHwioMapRegion ("+PSHOLD", &PSHold);
  if (EFI_ERROR (Status) || (PSHold == NULL)) {
    DEBUG ((DEBUG_ERROR, "FajitaReset: MapRegion(\"+PSHOLD\") = %r\n", Status));
  } else {
    MmioWrite32 ((UINTN)PSHold, 0 << FAJITA_PSHOLD_SHIFT);
  }

  FajitaBusyWait (PSHOLD_WAIT_SPINS);

  DEBUG ((DEBUG_ERROR, "FajitaReset: reset has failed\n"));
}

VOID
EFIAPI
ResetShutdown (
  VOID
  )
{
  FajitaPonReset (PM_PON_RESET_CFG_NORMAL_SHUTDOWN);
  CpuDeadLoop ();
}

VOID
EFIAPI
ResetCold (
  VOID
  )
{
  FajitaPonReset (PM_PON_RESET_CFG_HARD_RESET);
  CpuDeadLoop ();
}

VOID
EFIAPI
ResetWarm (
  VOID
  )
{
  //
  // Factory 2021 ResetRuntimeDxe.efi (work\artifacts\reset_dump.c) maps
  // EfiResetWarm -> WARM_RESET (0x01) and EfiResetCold -> HARD_RESET (0x07).
  // Keeping them distinct preserves the PON tri-state reading (0x01 = warm/POR,
  // 0x07 = hard reset).  EDL is only requested by the PlatformSpecific("EDL")
  // path that writes the TCSR cookie, which we do not implement.
  //
  FajitaPonReset (PM_PON_RESET_CFG_WARM_RESET);
  CpuDeadLoop ();
}

VOID
EFIAPI
ResetPlatformSpecific (
  IN UINTN  DataSize,
  IN VOID   *ResetData OPTIONAL
  )
{
  FajitaPonReset (PM_PON_RESET_CFG_HARD_RESET);
  CpuDeadLoop ();
}
