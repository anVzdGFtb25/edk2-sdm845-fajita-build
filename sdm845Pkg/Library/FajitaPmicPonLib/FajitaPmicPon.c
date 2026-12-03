/** @file
  FajitaPmicPon.c - the EDK2/SPMI glue for the vendored Qualcomm PON code.

  The files under QcomPkg/ are copied byte-for-byte from
  boot_images/QcomPkg and are not modified.  Everything that Qualcomm's build
  environment provided but ours does not is implemented here:

    - pm_busy_wait()        -> ArmArchTimerLib MicroSecondDelay()
    - pm_utils_get_upper_idx()  (same algorithm as pm_utils.c)
    - pm_target_information_get_specific_info() -> empty descriptor

  memset()/memcpy() prototypes are injected by Shim/PmicPonCompat.h; the
  implementations come from ArmPkg/CompilerIntrinsicsLib, which every EDK2
  module already links.

  SPMI itself is NOT shimmed here: the vendored pm_comm_spmi_lite.c already
  implements pm_comm_read_byte()/pm_comm_write_byte()/... on top of
  SpmiBus_ReadLong()/SpmiBus_WriteLong(), which is exactly the seam the port
  needs.  Slave IDs are Qualcomm SPMI slave indices (PM8998 = 0, PMI8998 = 2)
  and, for bus 0, spmiEncodeVSid(0, sid) == sid, so the values pass through
  unchanged.

  Copyright (c) Qualcomm Technologies, Inc. and/or its subsidiaries.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/TimerLib.h>

#include "FajitaPmicPon.h"
#include "pm_app_pon.h"
#include "pm_err_flags.h"
#include "pm_pon.h"
#include "pm_sbl_boot.h"
#include "pm_target_information.h"
#include "pm_utils.h"

/* fajita has PM8998 as PMIC device 0 (SID 0); PMI8998 is device 1 (SID 2). */
#define FAJITA_PON_PMIC_INDEX  0

/**
  pm_busy_wait() from Library/PmicLib/utils/src/pm_utils_core.c.
**/
pm_err_flag_type
pm_busy_wait (
  uint32  uS
  )
{
  UINT64  Elapsed;

  Elapsed = MicroSecondDelay (uS);
  if (Elapsed < uS) {
    return PM_ERR_FLAG_INVALID_PARAMETER;
  }

  return PM_ERR_FLAG_SUCCESS;
}

/**
  pm_utils_get_upper_idx() from Library/PmicLib/utils/src/pm_utils.c
  (copied verbatim; only the CORE_VERIFY is replaced by an ASSERT).
**/
uint8
pm_utils_get_upper_idx (
  uint32  data_value,
  uint32  *data_list,
  uint8   list_count
  )
{
  uint8  idx = 0;

  if ((data_list == NULL) || (list_count == 0)) {
    ASSERT (FALSE);
    return 0;
  }

  for (idx = 0; idx < list_count - 1; idx++) {
    if (data_value <= data_list[idx]) {
      break;
    }
  }

  return idx;
}

/**
  The original reads the SBL PON descriptor from the DAL config database.  We
  do not use pm_app_pon_reset_init(), and pm_app_pon_pshold_cfg() never calls
  this, so a zeroed descriptor keeps the linker happy without inventing target
  data.
**/
void *
pm_target_information_get_specific_info (
  uint32  prop_id
  )
{
  static pm_sbl_pon_specific_data_type  PonSpecificData;

  (void)prop_id;
  return &PonSpecificData;
}

/**
  pm_pon_init(): detects the PMIC(s) and initialises the PON driver.
**/
EFI_STATUS
EFIAPI
FajitaPmicPonInit (
  VOID
  )
{
  pm_err_flag_type  Err;

  Err = pm_pon_init ();
  if (Err != PM_ERR_FLAG_SUCCESS) {
    DEBUG ((DEBUG_ERROR, "FajitaPmicPon: pm_pon_init() = %d\n", Err));
    return EFI_DEVICE_ERROR;
  }

  return EFI_SUCCESS;
}

/**
  pm_pon_ps_hold_cfg(): disable reset, wait 10 sleep clock cycles, program the
  reset type, re-enable reset.  Cfg is a PM_PON_RESET_CFG_* value.
**/
EFI_STATUS
EFIAPI
FajitaPmicPonPowerOff (
  IN UINT32  Cfg
  )
{
  pm_err_flag_type  Err;

  if (Cfg >= (UINT32)PM_PON_RESET_CFG_INVALID) {
    return EFI_INVALID_PARAMETER;
  }

  Err = pm_pon_ps_hold_cfg (
          FAJITA_PON_PMIC_INDEX,
          (pm_pon_reset_cfg_type)Cfg
          );
  if (Err != PM_ERR_FLAG_SUCCESS) {
    DEBUG ((DEBUG_ERROR, "FajitaPmicPon: pm_pon_ps_hold_cfg(0x%x) = %d\n", Cfg, Err));
    return EFI_DEVICE_ERROR;
  }

  return EFI_SUCCESS;
}
