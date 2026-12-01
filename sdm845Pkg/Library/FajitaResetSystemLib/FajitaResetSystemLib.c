/** @file
  Fajita (OnePlus 6T) ResetSystemLib.

  Port of the Android kernel's power-off path
    drivers/power/reset/msm-poweroff.c :: do_msm_poweroff()
  from OnePlusOSS/android_kernel_oneplus_sdm845, branch oneplus/SDM845_R_11.0.

  Findings so far:

  * The stock ArmSmcPsciResetSystemLib issues PSCI SYSTEM_OFF, which on this
    platform leaves the IMEM download cookie armed, so the boot ROM lands in
    EDL (9008) and the phone looks bricked.
  * A first port that also deasserted PS_HOLD made it worse in a different way:
    the PM8998 PON peripheral still has its default PS_HOLD reset type
    (hard reset), because qpnp_pon_reset_config() -- which programs
    PON_PS_HOLD_RST_CTL / PON_PS_HOLD_RST_CTL2 -- was not ported.  A PS_HOLD
    deassert therefore resets the SoC instead of powering it down, and XBL
    treats the abnormal reset as a crash and arms EDL for the next boot.

  Until the PMIC PON power-off type can be programmed (needs SPMI access from
  UEFI), EfiResetShutdown deliberately falls back to a *clean* PSCI reset that
  mirrors the known-good "reboot" path, after clearing the download cookies.
  The user-visible effect is that "shutdown" reboots the phone instead of
  dropping it into EDL.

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

#define SCM_ARGS_1  0x1U
#define SCM_ARGS_2  0x2U

//
// sdm845 / fajita addresses (arch/arm64/boot/dts/qcom/sdm845.dtsi)
//
#define IMEM_BASE        0x146BF000U
#define TCSR_BOOT_MISC   0x01FD3000U

//
// PSCI (ArmStdSmc)
//
#define PSCI_SYSTEM_RESET  0x84000009U

//
// Diagnostics: paint the display so the user can tell how far the shutdown
// path got.  The frame buffer address is the fajita UEFI default
// (gQcomTokenSpaceGuid.PcdMipiFrameBufferAddress).
//
#define FB_BASE    0x9D400000U
#define FB_WIDTH   1080U
#define FB_HEIGHT  2340U

STATIC
VOID
FbFill (
  IN UINT32  Color
  )
{
  volatile UINT32  *Fb;
  UINTN            I;

  Fb = (volatile UINT32 *)(UINTN)FB_BASE;
  for (I = 0; I < (UINTN)FB_WIDTH * FB_HEIGHT; I++) {
    Fb[I] = Color;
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

  Stage 1 (visible: magenta screen) confirms this code was reached.
  Then the IMEM download cookies are cleared (TZ IO write + SCM BOOT/DLOAD).
  Stage 2 (visible: yellow screen) then performs a clean PSCI SYSTEM_RESET,
  the same path that the working "reboot" uses.
**/
VOID
EFIAPI
ResetShutdown (
  VOID
  )
{
  UINT64  Status;

  DEBUG ((DEBUG_INFO, "FajitaReset: shutdown -> safe reboot\n"));

  //
  // Stage marker 1: magenta.
  //
  FbFill (0x00FF00FF);
  MicroSecondDelay (3000000);

  //
  // set_dload_mode(0): clear the IMEM download cookie so the boot ROM does
  // not choose EDL.  Use the TZ IO-write SCM call first (as the SDM845WP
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

  //
  // Stage marker 2: yellow.
  //
  FbFill (0x00FFFF00);
  MicroSecondDelay (1000000);

  //
  // Clean reboot: identical to the "restart" path that is known to work.
  //
  PsciCall (PSCI_SYSTEM_RESET);

  DEBUG ((DEBUG_ERROR, "FajitaReset: PSCI SYSTEM_RESET returned\n"));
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
