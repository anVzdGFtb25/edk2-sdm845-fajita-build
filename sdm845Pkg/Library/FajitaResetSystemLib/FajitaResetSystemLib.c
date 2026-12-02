/** @file
  Fajita (OnePlus 6T) ResetSystemLib.

  Port of the Android kernel's power-off path
    drivers/power/reset/msm-poweroff.c :: do_msm_poweroff()
  from OnePlusOSS/android_kernel_oneplus_sdm845, branch oneplus/SDM845_R_11.0.

  Background:

  * The stock ArmSmcPsciResetSystemLib issues PSCI SYSTEM_OFF, which on this
    platform leaves the IMEM download cookie armed, so the boot ROM lands in
    EDL (9008) and the phone looks bricked.
  * A port that deasserted PS_HOLD without programming the PMIC PON block made
    it worse: the PM8998 PON still had its default PS_HOLD reset type (hard
    reset), so a PS_HOLD deassert reset the SoC, and XBL treated that abnormal
    reset as a crash and armed EDL.
  * qpnp_pon_reset_config() needs SPMI, which is a boot-services-only protocol,
    so it is done by FajitaPonDxe in DXE.  This runtime library performs the
    remaining, runtime-safe steps of do_msm_poweroff().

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
// Framebuffer used as a runtime diagnostic: the colour left on screen proves
// which reset path Windows actually invoked.  PcdMipiFrameBufferAddress =
// 0x9D400000, 1080x2340, 32 bpp (fajita.dsc).
//
#define FB_BASE          0x9D400000U
#define FB_WIDTH         1080U
#define FB_MARK_ROWS     400U
#define FB_COLOR_RED     0x00FF0000U
#define FB_COLOR_GREEN   0x0000FF00U
#define FB_COLOR_BLUE    0x000000FFU
#define FB_COLOR_WHITE   0x00FFFFFFU

//
// PSCI (ArmStdSmc)
//
#define PSCI_SYSTEM_RESET  0x84000009U

//
// Qualcomm's Win ResetSystemLib waits in a plain count loop at runtime instead
// of calling a timer library ("Delay loop required for proper reset/shutdown"),
// because no boot service or timer dependency may be used after
// ExitBootServices.  ~1-2 s is enough to prove that the PMIC did not cut
// power.
//
#define PSHOLD_WAIT_SPINS  0x20000000ULL

/**
  Runtime-safe busy wait (no Boot Services, no timer library).
**/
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
  Paint the top rows of the framebuffer with a solid colour.

  Used as a runtime marker: the colour that stays on screen after a reset
  tells us which ResetSystemLib entry point Windows really called.  A handful
  of rows is enough to be seen and keeps the write burst small.
**/
STATIC
VOID
FajitaMarkScreen (
  IN UINT32  Color
  )
{
  volatile UINT32  *FrameBuffer;
  UINTN            Index;
  UINTN            Count;

  FrameBuffer = (volatile UINT32 *)(UINTN)FB_BASE;
  Count       = (UINTN)FB_WIDTH * FB_MARK_ROWS;
  for (Index = 0; Index < Count; Index++) {
    FrameBuffer[Index] = Color;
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

  Faithful port of do_msm_poweroff() (msm-poweroff.c):

    1. set_dload_mode(0)              - clear the IMEM download cookie
    2. scm_disable_sdi()              - SCM BOOT / WDOG_DEBUG_BOOT_PART
    3. qpnp_pon_system_pwr_off(SHUTDOWN)
                                      - already programmed at DXE boot by
                                        FajitaPonDxe (SPMI is boot-services
                                        only), so nothing to do here
    4. halt_spmi_pmic_arbiter()       - SCM PWR / IO_DISABLE_PMIC_ARBITER
    5. deassert_ps_hold()             - SCM PWR / IO_DEASSERT_PS_HOLD and then
                                        a direct write of 0 to PS_HOLD; the
                                        PMIC now performs a real power-off
    6. msleep(10000)
**/

/**
  Clear the IMEM download cookie and disable SDI.

  Every reset path must do this, not only the shutdown path: a stale download
  cookie makes the boot ROM enter Sahara/EDL on the next boot, which is exactly
  what happened when a warm reset (Windows "restart") was issued without it.

  Mirrors set_dload_mode(0) and scm_disable_sdi() from msm-poweroff.c.
**/
STATIC
VOID
FajitaClearDloadModeAndSdi (
  VOID
  )
{
  UINT64  Status;

  //
  // set_dload_mode(0): clear the IMEM download cookie so the boot ROM does not
  // choose EDL.  Use the TZ IO-write SCM call first (as the SDM845WP
  // ResetRuntimeDxe does) and fall back to a direct MMIO write.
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
    MmioWrite32 (TCSR_BOOT_MISC, 0);
  }

  //
  // scm_disable_sdi()
  //
  ScmSipCall (
    SCM_SIP_FNID (SCM_SVC_BOOT, SCM_WDOG_DEBUG_BOOT_PART),
    1,
    0,
    SCM_ARGS_2
    );
}

VOID
EFIAPI
ResetShutdown (
  VOID
  )
{
  DEBUG ((DEBUG_INFO, "FajitaReset: do_msm_poweroff()\n"));
  FajitaMarkScreen (FB_COLOR_RED);

  //
  // 1. set_dload_mode(0) + 2. scm_disable_sdi()
  //
  FajitaClearDloadModeAndSdi ();

  //
  // 4. halt_spmi_pmic_arbiter(): no SPMI transaction may be in flight while
  // PS_HOLD is dropped.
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

  MmioWrite32 (PS_HOLD_BASE, 0);

  //
  // 6. Wait for the PMIC to cut power.  This must not use any timer library or
  // boot service, because this code runs after ExitBootServices.
  //
  FajitaBusyWait (PSHOLD_WAIT_SPINS);

  DEBUG ((DEBUG_ERROR, "FajitaReset: Powering off has failed\n"));

  //
  // Last resort: a clean PSCI reset, i.e. the known-good reboot path.
  //
  PsciCall (PSCI_SYSTEM_RESET);
  CpuDeadLoop ();
}

VOID
EFIAPI
ResetCold (
  VOID
  )
{
  FajitaClearDloadModeAndSdi ();
  FajitaMarkScreen (FB_COLOR_GREEN);
  PsciCall (PSCI_SYSTEM_RESET);
  CpuDeadLoop ();
}

VOID
EFIAPI
ResetWarm (
  VOID
  )
{
  FajitaClearDloadModeAndSdi ();
  FajitaMarkScreen (FB_COLOR_BLUE);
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
  FajitaClearDloadModeAndSdi ();
  FajitaMarkScreen (FB_COLOR_WHITE);
  PsciCall (PSCI_SYSTEM_RESET);
  CpuDeadLoop ();
}
