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
// Reset breadcrumb.  Five words at the end of the shared IMEM page (offset
// 0x7F0, i.e. NOT the IMEM cookie / reboot-reason words at 0x000 and 0x65C)
// record how far the runtime reset path got before the machine went down.
// The next boot's FajitaPonReportDxe reads them back:
//   offset 0x00  magic 0x0F6A1E90
//   offset 0x04  version (1)
//   offset 0x08  stage
//   offset 0x0C  extra (ResetType / status)
//   offset 0x10  ~magic
// The page is marked EFI_MEMORY_RUNTIME by FajitaPonDxe, so these writes are
// legal after ExitBootServices.  They are plain MMIO stores: a failed write is
// irrelevant and must never change the reset behaviour.
//
#define FAJITA_BREADCRUMB_BASE   (IMEM_BASE + 0x7F0)
#define FAJITA_BREADCRUMB_MAGIC  0x0F6A1E90U

//
// Entry code, kept in a separate word because stage 1 (written by
// FajitaPonReset immediately afterwards) would overwrite the stage field.
// 0x11 Shutdown, 0x12 Cold, 0x13 Warm, 0x14 PlatformSpecific.
//
#define FAJITA_BREADCRUMB_ENTRY   (FAJITA_BREADCRUMB_BASE + 0x14)

//
// PM8998 PON (SPMI USID 0, qcom,power-on@800)
//
#define SPMI_SLAVE_PM8998        0x00U
#define QPNP_PON_PS_HOLD_RST_CTL  0x85AU
#define QPNP_PON_PS_HOLD_RST_CTL2 0x85BU
#define QPNP_PON_RESET_EN         0x80U
#define QPNP_PON_POWER_OFF_MASK   0x0FU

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

/**
  Record one stage of the reset path in the IMEM breadcrumb.  Intentionally
  best-effort: no status is checked and no control flow depends on it.
**/
STATIC
VOID
FajitaBreadcrumb (
  IN UINT32  Stage,
  IN UINT32  Extra
  )
{
  MmioWrite32 (FAJITA_BREADCRUMB_BASE + 0x00, FAJITA_BREADCRUMB_MAGIC);
  MmioWrite32 (FAJITA_BREADCRUMB_BASE + 0x04, 1);          // version
  MmioWrite32 (FAJITA_BREADCRUMB_BASE + 0x08, Stage);
  MmioWrite32 (FAJITA_BREADCRUMB_BASE + 0x0C, Extra);
  MmioWrite32 (FAJITA_BREADCRUMB_BASE + 0x10, ~FAJITA_BREADCRUMB_MAGIC);
}

/**
  Record which ResetSystemLib entry point was used.  Separate word so that the
  stage written by FajitaPonReset() does not hide it.
**/
STATIC
VOID
FajitaBreadcrumbEntry (
  IN UINT32  Entry
  )
{
  MmioWrite32 (FAJITA_BREADCRUMB_ENTRY, Entry);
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

STATIC
EFI_STATUS
FajitaPonRead8 (
  IN  UINT32  Offset,
  OUT UINT8   *Value
  )
{
  Spmi_Result  Result;
  UINT32       BytesRead;

  *Value    = 0;
  BytesRead = 0;
  Result    = SpmiBus_ReadLong (
                (uint32)spmiEncodeVSid (0, SPMI_SLAVE_PM8998),
                SPMI_ACCESS_PRIORITY_LOW,
                Offset,
                Value,
                1,
                &BytesRead
                );
  return (Result == SPMI_SUCCESS) ? EFI_SUCCESS : EFI_DEVICE_ERROR;
}

/**
  pm_pon_ps_hold_cfg(): disable reset, wait 10 sleep clock cycles, write the
  reset type, re-enable reset.  Exactly Qualcomm's byte sequence, and then --
  like the C630 runtime driver's PmicReset() -- read the two registers back and
  fail if the PMIC did not accept the programming.
**/
STATIC
EFI_STATUS
FajitaPonSetResetType (
  IN UINT8  ResetType
  )
{
  EFI_STATUS  Status;
  UINT8       Ctl;
  UINT8       Ctl2;

  Status = FajitaPonWrite8 (QPNP_PON_PS_HOLD_RST_CTL2, 0x00);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  FajitaBusyWait (PON_STEP_SPINS); // >= 305 us (WAIT_FOR_SLEEP_CLK_CYCLE(10))

  Status = FajitaPonWrite8 (QPNP_PON_PS_HOLD_RST_CTL, ResetType);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Status = FajitaPonWrite8 (QPNP_PON_PS_HOLD_RST_CTL2, QPNP_PON_RESET_EN);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  //
  // Read back: PS_HOLD_RST_CTL low nibble must hold the reset type and
  // PS_HOLD_RST_CTL2 bit7 (RESET_EN) must be set.  Anything else means the
  // PMIC is still in its POR configuration (0x01 / 0x00).
  //
  Status = FajitaPonRead8 (QPNP_PON_PS_HOLD_RST_CTL, &Ctl);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Status = FajitaPonRead8 (QPNP_PON_PS_HOLD_RST_CTL2, &Ctl2);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  if (((Ctl & QPNP_PON_POWER_OFF_MASK) != (ResetType & QPNP_PON_POWER_OFF_MASK)) ||
      ((Ctl2 & QPNP_PON_RESET_EN) == 0))
  {
    return EFI_DEVICE_ERROR;
  }

  return EFI_SUCCESS;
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

  //
  // msm-poweroff.c set_dload_mode(0): the IMEM cookie is cleared with a plain
  // write first, then the SCM call is issued.  Qualcomm checks both, so the
  // memory write must not depend on the SCM call succeeding.
  //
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

  FajitaBreadcrumb (1, ResetType); // entered FajitaPonReset()

  //
  // C630 ResetRuntimeDxe order: clear the download cookie and disable SDI
  // FIRST, then program the PMIC, then drop PS_HOLD.
  //
  // If the SPMI bus or the PON programming fails we must NOT touch PS_HOLD:
  // a PS_HOLD deassert while the PON is still in its POR configuration
  // (0x85A = 0x01 / 0x85B = 0x00) makes the PMIC perform its default hard
  // reset with a stale state, and the XBL that comes up afterwards takes the
  // forced-download path -- that is the 9008 we keep landing in.  The C630
  // runtime driver stops dead in that case, and so do we.
  //
  FajitaClearDloadModeAndSdi ();
  FajitaBreadcrumb (2, 0); // dload cookie cleared, SDI disabled

  SpmiStatus = SpmiBus_Init ();
  if (SpmiStatus != SPMI_SUCCESS) {
    FajitaBreadcrumb (0xF3, (UINT32)SpmiStatus); // runtime SPMI init failed
    DEBUG ((
      DEBUG_ERROR,
      "FajitaReset: SpmiBus_Init failed (%d), stopping before PS_HOLD\n",
      SpmiStatus
      ));
    CpuDeadLoop ();
  }

  FajitaBreadcrumb (3, (UINT32)SpmiStatus); // SPMI bus up

  Status = FajitaPonSetResetType (ResetType);
  if (EFI_ERROR (Status)) {
    FajitaBreadcrumb (0xF4, (UINT32)Status); // PON write/verify failed
    DEBUG ((
      DEBUG_ERROR,
      "FajitaReset: PON programming failed (%r), stopping before PS_HOLD\n",
      Status
      ));
    CpuDeadLoop ();
  }

  FajitaBreadcrumb (4, 0); // PON reset type programmed and verified

  //
  // No halt_spmi_pmic_arbiter() here.  That step comes from the Android
  // kernel's msm-poweroff.c; Qualcomm's UEFI ResetSystemLib/Win and the C630
  // runtime driver both go straight from PmicReset() to PS_HOLD.
  //
  ScmSipCall (
    SCM_SIP_FNID (SCM_SVC_PWR, SCM_IO_DEASSERT_PS_HOLD),
    0,
    0,
    SCM_ARGS_1
    );

  MmioWrite32 (PS_HOLD_BASE, 0);

  FajitaBreadcrumb (5, 0); // PS_HOLD dropped; PMIC should cut power now

  FajitaBusyWait (PSHOLD_WAIT_SPINS);

  DEBUG ((DEBUG_ERROR, "FajitaReset: PS_HOLD dropped but the SoC is still alive\n"));
  CpuDeadLoop ();
}

VOID
EFIAPI
ResetShutdown (
  VOID
  )
{
  FajitaBreadcrumb (0x11, 0); // entry: EfiResetShutdown
  FajitaBreadcrumbEntry (0x11);
  FajitaPonReset (PM_PON_RESET_CFG_NORMAL_SHUTDOWN);
  CpuDeadLoop ();
}

VOID
EFIAPI
ResetCold (
  VOID
  )
{
  FajitaBreadcrumb (0x12, 0); // entry: EfiResetCold
  FajitaBreadcrumbEntry (0x12);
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
  // Qualcomm ResetSystemLib/Win: EfiResetWarm and EfiResetCold both use
  // HARD_RESET (0x07).  The Android variant's WARM_RESET (0x01) is exactly the
  // "warm reset + stale cookie" recipe that makes XBL enter EDL, so this must
  // follow the Windows/QcomPkg file.
  //
  FajitaBreadcrumb (0x13, 0); // entry: EfiResetWarm
  FajitaBreadcrumbEntry (0x13);
  FajitaPonReset (PM_PON_RESET_CFG_HARD_RESET);
  CpuDeadLoop ();
}

VOID
EFIAPI
ResetPlatformSpecific (
  IN UINTN  DataSize,
  IN VOID   *ResetData OPTIONAL
  )
{
  FajitaBreadcrumb (0x14, (UINT32)DataSize); // entry: EfiResetPlatformSpecific
  FajitaBreadcrumbEntry (0x14);
  FajitaPonReset (PM_PON_RESET_CFG_HARD_RESET);
  CpuDeadLoop ();
}
