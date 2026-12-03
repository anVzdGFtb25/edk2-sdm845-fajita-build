/** @file
  Minimal replacement for Library/PmicLib/utils/inc/pm_utils.h.

  The original header pulls in DDIAdc.h -> DALSys.h (Qualcomm DAL), which has
  no EDK2 counterpart.  The PON sources only use the two helpers declared
  below; their bodies are in FajitaPmicPon.c.

  Copyright (c) Qualcomm Technologies, Inc. and/or its subsidiaries.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#ifndef FAJITA_PMIC_PON_PM_UTILS_H_
#define FAJITA_PMIC_PON_PM_UTILS_H_

#include "com_dtypes.h"
#include "pm_err_flags.h"

#define PON_PERPH_RB_SPARE_DEVICE_INIT_MASK  0x10
#define PON_PERPH_RB_SPARE_DRIVER_INIT_MASK  0x20

typedef enum
{
  PM_IMG_IS_LOADER,
  PM_IMG_IS_CORE,
  PM_IMG_INVALID,
} pm_img_type;

pm_err_flag_type
pm_busy_wait (
  uint32  uS
  );

uint8
pm_utils_get_upper_idx (
  uint32  data_value,
  uint32  *data_list,
  uint8   list_count
  );

#endif // FAJITA_PMIC_PON_PM_UTILS_H_
