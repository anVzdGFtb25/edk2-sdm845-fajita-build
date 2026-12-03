/** @file
  Minimal replacement for Library/PmicLib/framework/inc/pm_config_sbl.h.

  pm_version.c only uses pm_pdm_chip_info_type from that header.  The original
  also includes the SBL/PDM auto-generated configuration headers, which are
  not part of this build.

  Copyright (c) Qualcomm Technologies, Inc. and/or its subsidiaries.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#ifndef FAJITA_PMIC_PON_PM_CONFIG_SBL_H_
#define FAJITA_PMIC_PON_PM_CONFIG_SBL_H_

#include "com_dtypes.h"

typedef struct
{
  uint32  pdmChipRevision;
} pm_pdm_chip_info_type;

#endif // FAJITA_PMIC_PON_PM_CONFIG_SBL_H_
