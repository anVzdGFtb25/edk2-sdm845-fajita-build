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

#include "SpmiBus.h"
#include "SpmiTypes.h"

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
#define SCM_IO_DISABLE_PMIC_ARBITER  0x1U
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
// PM8998 PON (SPMI USID 0, qcom,power-on@800)
//
#define SPMI_SLAVE_PM8998        0x00U
#define QPNP_PON_PS_HOLD_RST_CTL  0x85AU
#define QPNP_PON_PS_HOLD_RST_CTL2 0x85BU
#define QPNP_PON_RESET_EN         0x80U

//
// pm_pon.c :: pon_reset_cfg_val[]
//
#define PM_PON_RESET_CFG_WARM_RESET       0x01U
#define PM_PON_RESET_CFG_NORMAL_SHUTDOWN  0x04U
#define PM_PON_RESET_CFG_HARD_RESET       0x07U

//
// Runtime-safe busy waits (no boot services, no timer library).
//
#define PSHOLD_WAIT_SPINS  0x20000000ULL
#define PON_STEP_SPINS     0x00040000ULL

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

STATIC
EFI_STATUS
FajitaPonWrite8 (
  IN UINT32  Offset,
  IN UINT8   Value
  )
{
  Spmi_Result  Result;

  Result = SpmiBus_WriteLong (
             (uint32)spmiEncodeVSid (0, SPMI_SLAVE_PM8998),
             SPMI_ACCESS_PRIORITY_LOW,
             Offset,
             &Value,
             1
             );
  return (Result == SPMI_SUCCESS) ? EFI_SUCCESS : EFI_DEVICE_ERROR;
}

/**
  pm_pon_ps_hold_cfg(): disable reset, wait 10 sleep clock cycles, write the
  reset type, re-enable reset.  Exactly Qualcomm's byte sequence.
**/
STATIC
EFI_STATUS
FajitaPonSetResetType (
  IN UINT8  ResetType
  )
{
  EFI_STATUS  Status;

  Status = FajitaPonWrite8 (QPNP_PON_PS_HOLD_RST_CTL2, 0x00);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  FajitaBusyWait (PON_STEP_SPINS); // >= 305 us (WAIT_FOR_SLEEP_CLK_CYCLE(10))

  Status = FajitaPonWrite8 (QPNP_PON_PS_HOLD_RST_CTL, ResetType);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  return FajitaPonWrite8 (QPNP_PON_PS_HOLD_RST_CTL2, QPNP_PON_RESET_EN);
}

/**
  set_dload_mode(0) + scm_disable_sdi() from msm-poweroff.c.
**/
STATIC
VOID
FajitaClearDloadModeAndSdi (
  VOID
  )
{
  UINT64  Status;
  UINT32  TcsrValue;

  TcsrValue = MmioRead32 (TCSR_BOOT_MISC);
  DEBUG ((DEBUG_ERROR, "FajitaReset: TCSR_BOOT_MISC (0x%08x) = 0x%08x\n", TCSR_BOOT_MISC, TcsrValue));

  //
  // QcomPkg CookieLib.c ClearDLOADCookie(): a single TZ_IO_ACCESS_WRITE of 0
  // to DloadCookieAddr (uefiplat.cfg: 0x01FD3000, i.e. TCSR_BOOT_MISC_DETECT).
  // Qualcomm deliberately does NOT touch the shared IMEM cookie here, so the
  // IMEM page is left alone.
  //
  Status = ScmSipCall (
             SCM_SIP_FNID (SCM_SVC_IO, SCM_IO_WRITE),
             TCSR_BOOT_MISC,
             0,
             SCM_ARGS_2
             );
  if (Status != 0) {
    DEBUG ((DEBUG_ERROR, "FajitaReset: ClearDLOADCookie TZ write failed (0x%lx)\n", Status));
  }

  //
  // Plain MMIO fallback on the same register (the 2021 ResetRuntimeDxe does the
  // TxFastcall only, but writing 0 is idempotent and removes any dependency on
  // TZ_IO_ACCESS_WRITE being available).
  //
  MmioWrite32 (TCSR_BOOT_MISC, 0);

  //
  // QcomPkg SDILib.c SDIDisable(): TZ_CONFIG_HW_FOR_RAM_DUMP with
  // disable_wd_dbg = 1, boot_partition_sel = 0.
  //
  Status = ScmSipCall (
             SCM_SIP_FNID (SCM_SVC_BOOT, SCM_WDOG_DEBUG_BOOT_PART),
             1,
             0,
             SCM_ARGS_2
             );
  if (Status != 0) {
    DEBUG ((DEBUG_ERROR, "FajitaReset: SDIDisable failed (0x%lx)\n", Status));
  }

  TcsrValue = MmioRead32 (TCSR_BOOT_MISC);
  DEBUG ((DEBUG_ERROR, "FajitaReset: TCSR_BOOT_MISC after clear = 0x%08x\n", TcsrValue));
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

  SpmiStatus = SpmiBus_Init ();
  if (SpmiStatus == SPMI_SUCCESS) {
    Status = FajitaPonSetResetType (ResetType);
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
  // deassert_ps_hold()
  //
  ScmSipCall (
    SCM_SIP_FNID (SCM_SVC_PWR, SCM_IO_DEASSERT_PS_HOLD),
    0,
    0,
    SCM_ARGS_1
    );

  MmioWrite32 (PS_HOLD_BASE, 0);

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
