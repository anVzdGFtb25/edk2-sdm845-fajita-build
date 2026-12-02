/** @file TimetickRunTime.c

  Minimal substitute for Qualcomm's Timetick_RunTimeInit(), which lives in
  boot_images/QcomPkg/Library/TimetickRunTimeLib and is not part of this tree.

  Qualcomm calls it from SPMIRuntimeLibInitialize() to convert the performance
  counter to a runtime-safe form so that SPMI polling loops keep working after
  ExitBootServices().  Our SPMI OS glue (os/SpmiOsImage.c) reads the ARM generic
  counter through GetPerformanceCounter()/MicroSecondDelay(), both of which are
  runtime-safe on AArch64, so no conversion is required here.

  Copyright (c) 2026, OpenCode. All rights reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>

EFI_STATUS
Timetick_RunTimeInit (
  VOID
  )
{
  return 0;
}
