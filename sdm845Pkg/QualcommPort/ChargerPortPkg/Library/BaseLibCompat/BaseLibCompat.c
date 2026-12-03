/** @file BaseLibCompat.c

  The deprecated BaseLib string routines that edk2 deleted but Qualcomm's
  charger stack still calls.

  edk2 master's BaseLib.h only keeps the bounded `...S` variants; the old
  unbounded StrCpy / StrnCpy / StrCat / StrnCat and their Ascii equivalents,
  plus AsciiStrToUnicodeStr / UnicodeStrToAsciiStr, were removed.  boot_images'
  edk2 fork still had them, so the Qualcomm sources call them freely:

    AsciiStrnCpy   ChargerLibDisplay.c, QcomLib/CmdLine.c
    AsciiStrCpy    QcomChargerPlatform.c, QcomLib.c, QcomBaseLib.c,
                   QcomUtilsLib/Menu.c
    AsciiStrCat    QcomUtilsLib/Menu.c
    StrCpy         GuidedFvLib.c
    StrnCpy        MuslLib/QcomString.c
    AsciiStrToUnicodeStr
                   ChargerLibCommon.c, GuidedFvLib.c, QcomLib/BitmapUtils.c,
                   QcomLib/DebugFvLoader.c, QcomUtilsLib/Menu.c,
                   QcomUtilsLib/QcomUtils.c

  Rather than rewriting ~15 call sites (and guessing a destination size at each
  one), the deleted functions are restored here with their original contract:
  copy/append including the NUL, return Destination.  Same semantics the
  Qualcomm code was written against, so no behaviour changes.

  Linked as "NULL|..." into the charger modules only.

  Copyright (c) 2026, OpenCode. All rights reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>

#include <Library/BaseLib.h>

CHAR16 *
EFIAPI
StrCpy (
  OUT CHAR16        *Destination,
  IN  CONST CHAR16  *Source
  )
{
  CHAR16  *Dest;

  Dest = Destination;
  while ((*Dest++ = *Source++) != L'\0') {
  }

  return Destination;
}

CHAR16 *
EFIAPI
StrnCpy (
  OUT CHAR16        *Destination,
  IN  CONST CHAR16  *Source,
  IN  UINTN         Length
  )
{
  CHAR16  *Dest;

  if (Length == 0) {
    return Destination;
  }

  Dest = Destination;
  while (((*Dest++ = *Source++) != L'\0') && (--Length != 0)) {
  }

  while (Length-- != 0) {
    *Dest++ = L'\0';
  }

  return Destination;
}

CHAR16 *
EFIAPI
StrCat (
  IN OUT CHAR16        *Destination,
  IN     CONST CHAR16  *Source
  )
{
  StrCpy (Destination + StrLen (Destination), Source);
  return Destination;
}

CHAR16 *
EFIAPI
StrnCat (
  IN OUT CHAR16        *Destination,
  IN     CONST CHAR16  *Source,
  IN     UINTN         Length
  )
{
  StrnCpy (Destination + StrLen (Destination), Source, Length);
  return Destination;
}

CHAR8 *
EFIAPI
AsciiStrCpy (
  OUT CHAR8        *Destination,
  IN  CONST CHAR8  *Source
  )
{
  CHAR8  *Dest;

  Dest = Destination;
  while ((*Dest++ = *Source++) != '\0') {
  }

  return Destination;
}

CHAR8 *
EFIAPI
AsciiStrnCpy (
  OUT CHAR8        *Destination,
  IN  CONST CHAR8  *Source,
  IN  UINTN        Length
  )
{
  CHAR8  *Dest;

  if (Length == 0) {
    return Destination;
  }

  Dest = Destination;
  while (((*Dest++ = *Source++) != '\0') && (--Length != 0)) {
  }

  while (Length-- != 0) {
    *Dest++ = '\0';
  }

  return Destination;
}

CHAR8 *
EFIAPI
AsciiStrCat (
  IN OUT CHAR8        *Destination,
  IN     CONST CHAR8  *Source
  )
{
  AsciiStrCpy (Destination + AsciiStrLen (Destination), Source);
  return Destination;
}

CHAR8 *
EFIAPI
AsciiStrnCat (
  IN OUT CHAR8        *Destination,
  IN     CONST CHAR8  *Source,
  IN     UINTN        Length
  )
{
  AsciiStrnCpy (Destination + AsciiStrLen (Destination), Source, Length);
  return Destination;
}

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

CHAR8 *
EFIAPI
UnicodeStrToAsciiStr (
  IN  CONST CHAR16  *Source,
  OUT CHAR8         *Destination
  )
{
  CHAR8  *Dest;

  Dest = Destination;
  while (*Source != L'\0') {
    *Dest++ = (CHAR8)*Source++;
  }

  *Dest = '\0';
  return Destination;
}
