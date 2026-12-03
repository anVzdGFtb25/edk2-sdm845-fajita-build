/** @file
  Minimal replacements for the few Qualcomm PmicLib headers/functions that do
  not exist in our EDK2 tree.  Everything else under QcomPkg/ is copied
  verbatim from boot_images/QcomPkg.

  These headers are intentionally tiny: they only provide the symbols the
  vendored PON sources reference.  The function bodies live in
  FajitaPmicPon.c (the other half of the shim).

  Copyright (c) Qualcomm Technologies, Inc. and/or its subsidiaries.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#ifndef FAJITA_PMIC_PON_BARE_METAL_INFO_H_
#define FAJITA_PMIC_PON_BARE_METAL_INFO_H_

/* Replaces Library/PmicLib/pmic_devices/common/src/bare_metal_info.h.
   pm_comm.h only needs PM_MAX_REGS and the register typedefs; the original
   header also drags in DALSys.h, which is not part of EDK2. */

#define PM_MAX_REGS  0xFFFF

typedef unsigned short  pm_register_address_type;
typedef unsigned char   pm_register_data_type;
typedef unsigned char   pm_register_mask_type;

#endif // FAJITA_PMIC_PON_BARE_METAL_INFO_H_
