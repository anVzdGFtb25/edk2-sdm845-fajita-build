/** @file
  Fajita (OnePlus 6T) ResetSystemLib: PS_HOLD only.

  Why this is not a 1:1 copy of Qualcomm's ResetSystemLib/Win any more:

  Qualcomm's library programs the PMIC PON reset type through SPMI at reset
  time.  On fajita the PON reset type is already programmed once per boot at
  BDS (FajitaPonReportDxe writes 0x85A = NORMAL_SHUTDOWN, 0x85B = RESET_EN and
  verifies it on screen), and the PON registers live in the PMIC battery
  domain, so they survive from BDS until the node is actually powered off.

  By the time Windows asks for a reset its own Qualcomm drivers (PIL /
  subsystem / charger) are running and may own the PMIC arbiter.  A runtime
  SPMI transaction then either fails or stalls; with the "stop on failure"
  rule that is a hang, the watchdog resets the SoC, and the boot ROM enters
  EDL (9008).  That is exactly the symptom we kept hitting.

  The runtime path therefore does not touch SPMI at all.  It only does what
  Qualcomm's TargetResetLib/TargetPowerOff() does after PmicShutdown():

      clear the IMEM download cookie / disable SDI   (SCM, msm-poweroff.c)
      drop PS_HOLD                                   (SCM + MMIO)

  Copyright (c) 2026, OpenCode. All rights reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Library/ArmSmcLib.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/IoLib.h>
#include <Library/ResetSystemLib.h>

//
// SCM
//
#define SCM_SIP_FNID(s, c) \
  (0x02000000U | ((((s) & 0xFFU) << 8) | ((c) & 0xFFU)))

#define SCM_SVC_BOOT                 0x1U
#define SCM_SVC_IO                   0x5U
#define SCM_SVC_PWR                  0x9U
#define SCM_IO_WRITE                 0x2U
#define SCM_DLOAD_CMD                0x10U
#define SCM_WDOG_DEBUG_BOOT_PART     0x9U
#define SCM_IO_DEASSERT_PS_HOLD      0x2U

#define SCM_ARGS_1  0x1U
#define SCM_ARGS_2  0x2U

//
// sdm845 / fajita addresses (arch/arm64/boot/dts/qcom/sdm845.dtsi)
//
#define IMEM_BASE        0x146BF000U
#define TCSR_BOOT_MISC   0x01FD3000U
#define PS_HOLD_BASE     0x0C264000U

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

  Without this the XBL that comes up after the PMIC reset can take the
  forced-download path and the boot ROM ends up in EDL.
**/
STATIC
VOID
FajitaClearDloadModeAndSdi (
  VOID
  )
{
  UINT64  Status;

  MmioWrite32 (IMEM_BASE, 0);
  MmioWrite32 (IMEM_BASE + 4, 0);

  Status = ScmSipCall (
             SCM_SIP_FNID (SCM_SVC_IO, SCM_IO_WRITE),
             IMEM_BASE,
             0,
             SCM_ARGS_2
             );
  if (Status != 0) {
    DEBUG ((DEBUG_ERROR, "FajitaReset: SCM IO write failed (0x%lx)\n", Status));
  }

  MmioWrite32 (TCSR_BOOT_MISC, 0);

  Status = ScmSipCall (
             SCM_SIP_FNID (SCM_SVC_BOOT, SCM_DLOAD_CMD),
             0,
             0,
             SCM_ARGS_2
             );
  if (Status != 0) {
    DEBUG ((DEBUG_ERROR, "FajitaReset: SCM dload cmd failed (0x%lx)\n", Status));
  }

  ScmSipCall (
    SCM_SIP_FNID (SCM_SVC_BOOT, SCM_WDOG_DEBUG_BOOT_PART),
    1,
    0,
    SCM_ARGS_2
    );
}

/**
  clear the download cookie, then deassert PS_HOLD.

  The PMIC performs the power-off / reset immediately according to the PON
  reset type that BDS programmed, so nothing after this is ever reached.
**/
STATIC
VOID
FajitaDropPSHold (
  VOID
  )
{
  //
  // DIAGNOSTIC BUILD (qcom-diag-noop): stop here on purpose so we can tell
  // whether Windows ever reaches this library at all.
  //
  // After a shutdown / restart attempt:
  //   - phone stays black and USB enumerates NOTHING  -> we were called
  //   - phone re-enumerates as QDLoader 9008 (COMxx)  -> we were never called
  //
  CpuDeadLoop ();

  FajitaClearDloadModeAndSdi ();

  ScmSipCall (
    SCM_SIP_FNID (SCM_SVC_PWR, SCM_IO_DEASSERT_PS_HOLD),
    0,
    0,
    SCM_ARGS_1
    );

  MmioWrite32 (PS_HOLD_BASE, 0);

  FajitaBusyWait (PSHOLD_WAIT_SPINS);

  DEBUG ((DEBUG_ERROR, "FajitaReset: PS_HOLD dropped but the SoC is still alive\n"));
}

VOID
EFIAPI
ResetShutdown (
  VOID
  )
{
  FajitaDropPSHold ();
  CpuDeadLoop ();
}

VOID
EFIAPI
ResetCold (
  VOID
  )
{
  FajitaDropPSHold ();
  CpuDeadLoop ();
}

VOID
EFIAPI
ResetWarm (
  VOID
  )
{
  FajitaDropPSHold ();
  CpuDeadLoop ();
}

VOID
EFIAPI
ResetPlatformSpecific (
  IN UINTN  DataSize,
  IN VOID   *ResetData OPTIONAL
  )
{
  FajitaDropPSHold ();
  CpuDeadLoop ();
}
