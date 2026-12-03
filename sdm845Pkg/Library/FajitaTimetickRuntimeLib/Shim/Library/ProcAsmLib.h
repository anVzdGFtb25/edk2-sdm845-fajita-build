/** @file
  ProcAsmLib.h - the single assembly helper TimetickUEFI.c needs.

  Qualcomm's QcomPkg/Library/ProcLib/ProcAsmLib.S implements WriteCNTKCTL()
  as "msr cntkctl_el1, x0".  ArmPkg's ArmLib exports exactly the same thing
  as ArmWriteCntkCtl(), so map the name instead of vendoring the whole
  ProcLib assembly file.

  This is the only non-verbatim piece of the Timetick import.

  Copyright (c) Qualcomm Technologies, Inc. and/or its subsidiaries.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#ifndef FAJITA_PROC_ASM_LIB_H_
#define FAJITA_PROC_ASM_LIB_H_

#include <Uefi.h>
#include <Library/ArmLib.h>

#define WriteCNTKCTL(Val)  ArmWriteCntkCtl ((UINTN)(Val))

#endif // FAJITA_PROC_ASM_LIB_H_
