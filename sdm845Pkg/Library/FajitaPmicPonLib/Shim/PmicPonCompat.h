/** @file
  PmicPonCompat.h - forced-include header for the vendored PON sources.

  pm_pon.c and pm_version.c call memset() but do not include <string.h> (their
  original build environment provided it implicitly).  EDK2 has no libc, so
  the prototypes are injected with -include and the bodies live in
  FajitaPmicPon.c.

  Copyright (c) Qualcomm Technologies, Inc. and/or its subsidiaries.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#ifndef FAJITA_PMIC_PON_COMPAT_H_
#define FAJITA_PMIC_PON_COMPAT_H_

#include <Base.h>

void *
memset (
  void   *Dst,
  int    Val,
  UINTN  Len
  );

void *
memcpy (
  void        *Dst,
  CONST VOID  *Src,
  UINTN       Len
  );

#endif // FAJITA_PMIC_PON_COMPAT_H_
