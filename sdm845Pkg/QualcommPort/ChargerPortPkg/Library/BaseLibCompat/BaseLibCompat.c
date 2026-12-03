/** @file BaseLibCompat.c

  AsciiStrToUnicodeStr(), which edk2 deleted.

  Qualcomm's charger stack calls the old unbounded AsciiStrToUnicodeStr() in six
  places (ChargerLibCommon.c, GuidedFvLib.c, QcomLib/BitmapUtils.c,
  QcomLib/DebugFvLoader.c, QcomUtilsLib/Menu.c, QcomUtilsLib/QcomUtils.c).
  edk2 only ships the bounded AsciiStrToUnicodeStrS() now, and the call sites
  pass buffers whose size is not written down at the call, so rather than guess
  a length the deleted function is restored here -- same contract as the edk2
  version it replaces: copy until the NUL and return Destination.

  Linked as "NULL|..." into the charger modules only.

  Copyright (c) 2026, OpenCode. All rights reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>

#include <Library/BaseLib.h>

/**
  Convert an ASCII string to a Unicode (UTF-16) string, unbounded.

  @param  Source       The ASCII string to convert.
  @param  Destination  The Unicode buffer to write to; must be big enough.

  @return Destination.

**/
CHAR16 *
EFIAPI
AsciiStrToUnicodeStr (
  IN  CONST CHAR8  *Source,
  OUT CHAR16       *Destination
  )
{
  CHAR16  *Dest;

  Dest = Destination;
  while (*Source != '\0') {
    *Dest++ = (CHAR16)(UINT8)*Source++;
  }

  *Dest = L'\0';
  return Destination;
}
