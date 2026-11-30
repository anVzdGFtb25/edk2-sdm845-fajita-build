/** @file
  Fajita (OnePlus 6T) ResetSystemLib.

  Strict port of the Android kernel's power-off path:
    drivers/power/reset/msm-poweroff.c :: do_msm_poweroff()
  from OnePlusOSS/android_kernel_oneplus_sdm845, branch oneplus/SDM845_R_11.0.

  The stock ArmSmcPsciResetSystemLib issues PSCI SYSTEM_OFF, which on this
  platform leaves the IMEM download cookie armed and the PMIC PS_HOLD line
  asserted, so the SoC resets instead of powering off and the boot ROM lands
  in EDL (9008).  This library performs the same steps the Android kernel does.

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
#include <Library/TimerLib.h>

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

//
// scm_desc.arginfo for 1 / 2 SCM_VAL arguments (see kernel scm.h SCM_ARGS).
//
#define SCM_ARGS_1  0x1U
#define SCM_ARGS_2  0x2U

//
// sdm845 / fajita addresses (arch/arm64/boot/dts/qcom/sdm845.dtsi)
//   qcom,msm-imem@146bf000
//   restart@10ac000 -> "pshold-base" = 0xC264000, "tcsr-boot-misc-detect" = 0x1FD3000
//
#define IMEM_BASE        0x146BF000U
#define TCSR_BOOT_MISC   0x01FD3000U
#define PSHOLD_REG       0x0C264000U

//
// PSCI (ArmStdSmc)
//
#define PSCI_SYSTEM_OFF    0x84000008U
#define PSCI_SYSTEM_RESET  0x84000009U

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
VOID
PsciCall (
  IN UINT32  Function
  )
{
  ARM_SMC_ARGS  Args;

  ZeroMem (&Args, sizeof (Args));
  Args.Arg0 = Function;
  ArmCallSmc (&Args);
}

/**
  Shutdown the system.

  Mirrors do_msm_poweroff():
    set_dload_mode(0);
    scm_disable_sdi();
    qpnp_pon_system_pwr_off(PON_POWER_OFF_SHUTDOWN);   <- no SPMI driver in UEFI
    halt_spmi_pmic_arbiter();
    deassert_ps_hold();
    msleep(10000);
**/
VOID
EFIAPI
ResetShutdown (
  VOID
  )
{
  UINT64  Status;

  DEBUG ((DEBUG_INFO, "FajitaReset: do_msm_poweroff sequence\n"));

  //
  // 1. set_dload_mode(0): clear the IMEM download cookie so that even an
  //    unexpected reset does not make the boot ROM enter EDL.
  //
  //    The C630/SDM845WP ResetRuntimeDxe clears it through the TZ IO-write
  //    SCM call (SVC 0x05 / cmd 0x02) using the address from uefiplat.cfg;
  //    do the same on the IMEM download cookie and fall back to a direct
  //    MMIO write when the call is unsupported.
  //
  Status = ScmSipCall (
             SCM_SIP_FNID (SCM_SVC_IO, SCM_IO_WRITE),
             IMEM_BASE,
             0,
             SCM_ARGS_2
             );
  if (Status != 0) {
    MmioWrite32 (IMEM_BASE, 0);
    MmioWrite32 (IMEM_BASE + 4, 0);
  }

  Status = ScmSipCall (
             SCM_SIP_FNID (SCM_SVC_BOOT, SCM_DLOAD_CMD),
             0,
             0,
             SCM_ARGS_2
             );
  if (Status != 0) {
    // Kernel fallback: scm_io_write(tcsr_boot_misc_detect, 0)
    MmioWrite32 (TCSR_BOOT_MISC, 0);
  }

  //
  // 2. scm_disable_sdi()
  //
  ScmSipCall (
    SCM_SIP_FNID (SCM_SVC_BOOT, SCM_WDOG_DEBUG_BOOT_PART),
    1,
    0,
    SCM_ARGS_2
    );

  //
  // 3. qpnp_pon_system_pwr_off(PON_POWER_OFF_SHUTDOWN)
  //    Requires SPMI/PMIC access which this UEFI build does not have.
  //    PS_HOLD deassert below is the functional power cut.
  //

  //
  // 4. halt_spmi_pmic_arbiter()
  //
  ScmSipCall (
    SCM_SIP_FNID (SCM_SVC_PWR, SCM_IO_DISABLE_PMIC_ARBITER),
    0,
    0,
    SCM_ARGS_1
    );

  //
  // 5. deassert_ps_hold()
  //
  ScmSipCall (
    SCM_SIP_FNID (SCM_SVC_PWR, SCM_IO_DEASSERT_PS_HOLD),
    0,
    0,
    SCM_ARGS_1
    );
  MmioWrite32 (PSHOLD_REG, 0);

  //
  // 6. msleep(10000); kernel then reports "Powering off has failed".
  //    Fall back to PSCI SYSTEM_OFF as the very last resort.
  //
  MicroSecondDelay (10000000);
  DEBUG ((DEBUG_ERROR, "FajitaReset: power off failed, PSCI SYSTEM_OFF\n"));
  PsciCall (PSCI_SYSTEM_OFF);

  CpuDeadLoop ();
}

VOID
EFIAPI
ResetCold (
  VOID
  )
{
  PsciCall (PSCI_SYSTEM_RESET);
  CpuDeadLoop ();
}

VOID
EFIAPI
ResetWarm (
  VOID
  )
{
  PsciCall (PSCI_SYSTEM_RESET);
  CpuDeadLoop ();
}

VOID
EFIAPI
ResetPlatformSpecific (
  IN UINTN  DataSize,
  IN VOID   *ResetData OPTIONAL
  )
{
  PsciCall (PSCI_SYSTEM_RESET);
  CpuDeadLoop ();
}
