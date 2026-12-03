/** @file
  FajitaPmicPon.h - public interface of the vendored Qualcomm PMIC PON library.

  FajitaPmicPonLib is a verbatim import of Qualcomm's PmicLib PON driver
  (pm_pon.c / pm_app_pon.c / pm_pon_target.c / pm_comm_spmi_lite.c) from
  boot_images/QcomPkg.  The two functions below are the only entry points the
  platform code needs; the reset type argument uses the original
  pm_pon_reset_cfg_type values (PM_PON_RESET_CFG_*).

  Copyright (c) Qualcomm Technologies, Inc. and/or its subsidiaries.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#ifndef FAJITA_PMIC_PON_H_
#define FAJITA_PMIC_PON_H_

#include <Uefi.h>

#include "pm_pon.h"

/**
  Detect the PMIC(s) and initialise the Qualcomm PON driver state.
  Equivalent to Qualcomm's pm_pon_init() (which itself calls pm_device_setup()).

  @retval EFI_SUCCESS       PON peripheral found and driver initialised.
  @retval EFI_DEVICE_ERROR  pm_pon_init() failed.
**/
EFI_STATUS
EFIAPI
FajitaPmicPonInit (
  VOID
  );

/**
  Program the PS_HOLD power-off/reset type on the primary PMIC (PM8998).
  Equivalent to pm_pon_ps_hold_cfg (PMIC_A_DEVICE_ID, Cfg).

  @param[in] Cfg  PM_PON_RESET_CFG_* value (WARM_RESET 0x01,
                  NORMAL_SHUTDOWN 0x04, HARD_RESET 0x07, ...).

  @retval EFI_SUCCESS            Register sequence completed.
  @retval EFI_INVALID_PARAMETER  Cfg is not a valid pm_pon_reset_cfg_type.
  @retval EFI_DEVICE_ERROR       SPMI transaction failed.
**/
EFI_STATUS
EFIAPI
FajitaPmicPonPowerOff (
  IN UINT32  Cfg
  );

/**
  Read the PS_HOLD reset configuration registers back (PM8998 PON 0x85A /
  0x85B) through Qualcomm's SPMI byte-read helper.  Read-only: no register
  write, no state change.  Kept as a plain read-only helper; nothing in the
  qcom-evidence-safe image calls it any more (it existed for the reset
  evidence block, which is gone).

  FajitaSpmiLib must already be initialised (SpmiBus_Init()).

  @param[out] Ctl   PON 0x85A (PS_HOLD_RESET_CTL, low nibble = reset type).
  @param[out] Ctl2  PON 0x85B (PS_HOLD_RESET_CTL2, bit7 = RESET_EN).

  @retval EFI_SUCCESS       Both registers were read.
  @retval EFI_DEVICE_ERROR  An SPMI transaction failed (outputs untouched).
**/
EFI_STATUS
EFIAPI
FajitaPmicPonReadPsHoldCfg (
  OUT UINT8  *Ctl,
  OUT UINT8  *Ctl2
  );

/**
  Configure the PON PMIC watchdog (bark/bite) through Qualcomm's
  pm_pon_wdog_cfg() (pm_pon_wdog.c).

  No timer or reset-type value is invented here: the bark S1 timer, the bite
  S2 timer and the reset type are read back from the PMIC (PON 0x854 / 0x855 /
  0x856) -- i.e. whatever the vendor boot chain / PMIC POR already programmed
  -- and re-applied through the vendor API, which also preserves the existing
  reset-enable state (0x857 bit7) instead of forcing the watchdog on.

  @retval EFI_SUCCESS         pm_pon_wdog_cfg() completed.
  @retval EFI_UNSUPPORTED     The register reset type has no
                              pm_pon_reset_cfg_type equivalent; nothing written.
  @retval EFI_DEVICE_ERROR    SPMI transaction failed (registers or cfg).
**/
EFI_STATUS
EFIAPI
FajitaPmicPonWdogInit (
  VOID
  );

/**
  Format the PON reason set as CRLF-terminated ASCII lines:

    POFF_REASON1 / POFF_REASON2 / S3_RESET_REASON / WARM_RESET_REASON /
    ON_REASON

  Reads them with Qualcomm's pm_pon_get_all_pon_reasons(),
  pm_pon_get_warm_reset_reason() and pm_pon_get_stage3_reset_reason()
  (pm_pon.c) -- read-only, no register writes.

  @param[out] Buffer      Destination for the ASCII text (always NUL-terminated
                          on success).
  @param[in]  BufferSize  Size of Buffer in bytes.

  @return Number of bytes written, not counting the terminating NUL; 0 if
          Buffer is NULL / too small.
**/
UINTN
EFIAPI
FajitaPmicPonReasonsText (
  OUT CHAR8  *Buffer,
  IN  UINTN  BufferSize
  );

/**
  Print the PON reason set (POFF_REASON1 / S3_RESET_REASON /
  WARM_RESET_REASON / ON_REASON, one line each) with DEBUG().  This is the
  library-side entry point; FajitaPonReportDxe calls FajitaPmicPonReasonsText()
  as well, because that is what ends up on the screen and in \fajita-pon.txt.
**/
VOID
EFIAPI
FajitaPmicPonDumpReasons (
  VOID
  );

#endif // FAJITA_PMIC_PON_H_
