/** @file
  Empty stand-in for Include/api/dal/DALSys.h.

  pm_version.c includes it for historical reasons but calls nothing from DAL.
  Pulling in the real header would drag the whole Qualcomm DAL type tree into
  EDK2 for no benefit.

  Copyright (c) Qualcomm Technologies, Inc. and/or its subsidiaries.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#ifndef FAJITA_PMIC_PON_DALSYS_H_
#define FAJITA_PMIC_PON_DALSYS_H_

#include "com_dtypes.h"

/*
  Shim only: pm_pon_wdog.c calls DALSYS_BusyWait() to satisfy the PMIC sleep
  clock delays (WAIT_FOR_SLEEP_CLK_CYCLE).  The prototype below is the one from
  boot_images/QcomPkg/Include/api/dal/DALSys.h (line 665); the body lives in
  FajitaPmicPon.c and maps to ArmArchTimerLib MicroSecondDelay() through
  pm_busy_wait().
*/
void
DALSYS_BusyWait (
  uint32  pause_time_us
  );

#endif // FAJITA_PMIC_PON_DALSYS_H_
