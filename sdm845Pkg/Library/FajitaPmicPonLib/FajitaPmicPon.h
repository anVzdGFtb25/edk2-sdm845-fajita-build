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

#endif // FAJITA_PMIC_PON_H_
