/** @file SerialPortExtLib.c

  SerialPortFlush(), which Qualcomm's SerialPortLib provides but edk2's
  SerialPortLib class does not.

  ChargerLibCommon.c calls SerialPortFlush() right before a forced shutdown to
  make sure the last debug lines reached the UART.  Our SerialPortLib instances
  (QcomGeniSerialPortLib / FrameBufferSerialPortLib) write synchronously, so
  there is nothing buffered to drain and returning 0 is the correct answer.

  Linked as "NULL|..." into the charger modules only.

  Copyright (c) 2026, OpenCode. All rights reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>

#include <Library/BaseLib.h>
#include <Library/SerialPortLib.h>

/**
  Flush the output buffer.

  @return 0.
**/
UINTN
EFIAPI
SerialPortFlush (
  VOID
  )
{
  return 0;
}

/**
  Drain the input buffer.

  @return 0.
**/
UINTN
EFIAPI
SerialPortDrain (
  VOID
  )
{
  return 0;
}
