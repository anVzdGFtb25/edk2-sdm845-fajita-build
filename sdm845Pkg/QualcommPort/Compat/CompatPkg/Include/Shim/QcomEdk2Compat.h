/** @file QcomEdk2Compat.h

  One header, injected with -include into the vendored Qualcomm modules, that
  bridges the gap between the edk2 revision this tree pins (5801910) and the
  edk2 fork the Qualcomm sources were written against.  No Qualcomm source is
  edited; nothing here is compiled into any other module.

  Contents:
    1. the BaseLib string helpers edk2 has since removed
       (AsciiStrnCpy / AsciiStrToUnicodeStr / StrCat)   -> QcomLegacyStrLib.h
    2. ARM_MEMORY_REGION_ATTRIBUTE_WRITE_BACK_XN, which ArmPkg dropped when it
       folded the XN bit into the normal WRITE_BACK attribute.

  Copyright (c) 2026, OpenCode. All rights reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#ifndef QCOM_EDK2_COMPAT_H_
#define QCOM_EDK2_COMPAT_H_

#include "QcomLegacyStrLib.h"

//
// ArmPkg's ARM_MEMORY_REGION_ATTRIBUTES has no *_XN members in this edk2
// revision; non-executable is implied for every non-code mapping now.  The one
// place the vendor code looks at it (DisplayDxe.c:1155, deciding whether the
// panel framebuffer is cacheable) treats WRITE_BACK and WRITE_BACK_XN the same
// way, so aliasing is behaviour-preserving.
//
#ifndef ARM_MEMORY_REGION_ATTRIBUTE_WRITE_BACK_XN
#define ARM_MEMORY_REGION_ATTRIBUTE_WRITE_BACK_XN  ARM_MEMORY_REGION_ATTRIBUTE_WRITE_BACK
#endif

#endif /* QCOM_EDK2_COMPAT_H_ */
