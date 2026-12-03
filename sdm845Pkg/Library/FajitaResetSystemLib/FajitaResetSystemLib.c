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
#include <FajitaResetEvidence.h>
#include <Library/FajitaRuntimeMarkLib.h>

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
  Record "the reset is about to happen, and this is what it looked like" in
  shared IMEM (0x146BF000 + 0x7F0, see FajitaResetEvidence.h).

  This runs before anything touches the PMIC, so the values captured here are
  the state the boot chain will find after the reset:
  TCSR_BOOT_MISC_DETECT before ClearDLOADCookie(), and the PON reset type
  before FajitaPmicPonPowerOff() overwrites it.

  Both reads are read-only (MmioRead32 for TCSR, FajitaPmicPonReadPsHoldCfg ->
  pm_comm_read_byte for PON 0x85A/0x85B); nothing in the shutdown/reset
  sequence changes because of this function, and a failure here is only
  recorded, never returned.

  The write itself is gated on the IMEM page being EFI_MEMORY_RUNTIME: after
  ExitBootServices an unmapped write faults, and a fault here would hang the
  shutdown instead of performing it (FajitaRuntimeMarkLib marks the page in its
  constructor, long before this runs).
**/
STATIC
VOID
FajitaRecordResetEvidence (
  IN UINT32  ResetType
  )
{
  EFI_STATUS   Status;
  Spmi_Result  SpmiStatus;
  UINT32       Tcsr = 0xFFFFFFFFU;
  UINT32       PonCtl = 0xFFU;
  UINT32       PonCtl2 = 0xFFU;
  UINT32       BootSeq;
  UINT8        Ctl = 0xFFU;
  UINT8        Ctl2 = 0xFFU;

  if (!FajitaIsImemRuntimeMarked ()) {
    DEBUG ((
      DEBUG_WARN,
      "FajitaReset: IMEM 0x%08x not EFI_MEMORY_RUNTIME, reset evidence skipped\n",
      FAJITA_RESET_EVIDENCE_ADDRESS
      ));
    return;
  }

  //
  // TCSR_BOOT_MISC_DETECT: the dload/minidump cookie as the last boot left it.
  //
  if (FajitaIsTcsrRuntimeMarked ()) {
    Tcsr = MmioRead32 (FAJITA_DLOAD_COOKIE_ADDR);
  }

  //
  // PON 0x85A/0x85B before the reset type is programmed.  SpmiBus_Init() is
  // the same cache/clock setup FajitaPonReset() does for the write below; if
  // it fails the block keeps 0xFF ("not read").
  //
  SpmiStatus = SpmiBus_Init ();
  if (SpmiStatus == SPMI_SUCCESS) {
    Status = FajitaPmicPonReadPsHoldCfg (&Ctl, &Ctl2);
    if (!EFI_ERROR (Status)) {
      PonCtl  = Ctl;
      PonCtl2 = Ctl2;
    }
  }

  //
  // boot_seq is owned by FajitaPonReportDxe (it +1's it on every boot); the
  // reset path only preserves it.
  //
  BootSeq = MmioRead32 (FAJITA_RESET_EVIDENCE_ADDRESS + FAJITA_RESET_EVIDENCE_OFF_BOOT_SEQ);

  MmioWrite32 (FAJITA_RESET_EVIDENCE_ADDRESS + FAJITA_RESET_EVIDENCE_OFF_VERSION, FAJITA_RESET_EVIDENCE_VERSION);
  MmioWrite32 (FAJITA_RESET_EVIDENCE_ADDRESS + FAJITA_RESET_EVIDENCE_OFF_RESET_TYPE, ResetType);
  MmioWrite32 (FAJITA_RESET_EVIDENCE_ADDRESS + FAJITA_RESET_EVIDENCE_OFF_TCSR, Tcsr);
  MmioWrite32 (FAJITA_RESET_EVIDENCE_ADDRESS + FAJITA_RESET_EVIDENCE_OFF_PON_CTL, PonCtl);
  MmioWrite32 (FAJITA_RESET_EVIDENCE_ADDRESS + FAJITA_RESET_EVIDENCE_OFF_PON_CTL2, PonCtl2);
  MmioWrite32 (FAJITA_RESET_EVIDENCE_ADDRESS + FAJITA_RESET_EVIDENCE_OFF_BOOT_SEQ, BootSeq);
  MmioWrite32 (FAJITA_RESET_EVIDENCE_ADDRESS + FAJITA_RESET_EVIDENCE_OFF_MAGIC_INV, ~(UINT32)FAJITA_RESET_EVIDENCE_MAGIC);
  //
  // Magic last: a block interrupted half way through is not a valid block.
  //
  MmioWrite32 (FAJITA_RESET_EVIDENCE_ADDRESS + FAJITA_RESET_EVIDENCE_OFF_MAGIC, FAJITA_RESET_EVIDENCE_MAGIC);

  DEBUG ((
    DEBUG_ERROR,
    "FajitaReset: evidence @0x%08x type=%u(%a) TCSR=0x%08x 0x85A=0x%02x 0x85B=0x%02x boot_seq=%u\n",
    FAJITA_RESET_EVIDENCE_ADDRESS,
    ResetType,
    FajitaResetTypeName (ResetType),
    Tcsr,
    PonCtl,
    PonCtl2,
    BootSeq
    ));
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
  FajitaRecordResetEvidence (FAJITA_RESET_TYPE_SHUTDOWN);
  FajitaPonReset (PM_PON_RESET_CFG_NORMAL_SHUTDOWN);
  CpuDeadLoop ();
}

VOID
EFIAPI
ResetCold (
  VOID
  )
{
  FajitaRecordResetEvidence (FAJITA_RESET_TYPE_COLD);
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
  FajitaRecordResetEvidence (FAJITA_RESET_TYPE_WARM);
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
  FajitaRecordResetEvidence (FAJITA_RESET_TYPE_PLATFORM_SPECIFIC);
  FajitaPonReset (PM_PON_RESET_CFG_HARD_RESET);
  CpuDeadLoop ();
}
