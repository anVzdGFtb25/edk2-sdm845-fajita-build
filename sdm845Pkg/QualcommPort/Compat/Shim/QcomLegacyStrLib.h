/** @file QcomLegacyStrLib.h

  EDK2 port shim: restore the three BaseLib string helpers that upstream edk2
  has removed, because the vendored Qualcomm display stack still calls them.

    AsciiStrnCpy          (removed; only AsciiStrnCpyS is left)
    AsciiStrToUnicodeStr  (removed; only AsciiStrToUnicodeStrS is left)
    StrCat                (removed; only StrCatS is left)

  The *S variants need a destination size, which the legacy callers do not
  know, so they cannot be used as a drop-in.  These are re-implementations of
  the *old* BaseLib contracts (unbounded copy / concatenate), i.e. exactly the
  behaviour the Qualcomm sources were written against.

  Injected with "-include" for the vendor modules only (see their .inf
  [BuildOptions]); no Qualcomm source is edited and no edk2 file is touched.

  Copyright (c) 2026, OpenCode. All rights reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#ifndef QCOM_LEGACY_STR_LIB_H_
#define QCOM_LEGACY_STR_LIB_H_

#include <Uefi.h>
#include <Library/BaseLib.h>

/**
  Copies one Null-terminated ASCII string to another.

  This is the pre-2018 BaseLib AsciiStrnCpy(): copies at most Length bytes,
  always NUL-terminates if Length != 0, returns Destination.

  @param  Destination  A pointer to a Null-terminated ASCII string.
  @param  Source       A pointer to a Null-terminated ASCII string.
  @param  Length       The number of ASCII characters to copy.

  @return Destination
**/
STATIC
inline
CHAR8 *
EFIAPI
QcomLegacyAsciiStrnCpy (
  OUT CHAR8        *Destination,
  IN  CONST CHAR8  *Source,
  IN  UINTN        Length
  )
{
  CHAR8  *ReturnValue;

  ReturnValue = Destination;
  if (Length == 0) {
    return Destination;
  }

  while ((*Destination++ = *Source++) != 0) {
    if (--Length == 0) {
      *Destination = '\0';
      break;
    }
  }

  return ReturnValue;
}

/**
  Concatenates one Null-terminated Unicode string to another.

  Pre-2018 BaseLib StrCat() contract: unbounded, returns Destination.

  @param  Destination  A pointer to a Null-terminated Unicode string.
  @param  Source       A pointer to a Null-terminated Unicode string.

  @return Destination
**/
STATIC
inline
CHAR16 *
EFIAPI
QcomLegacyStrCat (
  IN OUT CHAR16        *Destination,
  IN     CONST CHAR16  *Source
  )
{
  CHAR16  *ReturnValue;

  ReturnValue = Destination;
  while (*Destination != L'\0') {
    Destination++;
  }

  while ((*Destination++ = *Source++) != L'\0') {
  }

  return ReturnValue;
}

/**
  Converts one Null-terminated ASCII string to a Null-terminated Unicode string.

  Pre-2018 BaseLib AsciiStrToUnicodeStr() contract: unbounded, returns
  Destination.

  @param  Source       A pointer to a Null-terminated ASCII string.
  @param  Destination  A pointer to a Null-terminated Unicode string.

  @return Destination
**/
STATIC
inline
CHAR16 *
EFIAPI
QcomLegacyAsciiStrToUnicodeStr (
  IN  CONST CHAR8  *Source,
  OUT CHAR16       *Destination
  )
{
  CHAR16  *ReturnValue;

  ReturnValue = Destination;
  while (*Source != '\0') {
    *(Destination++) = (CHAR16)(UINT8)(*(Source++));
  }

  *Destination = L'\0';
  return ReturnValue;
}

//
// Expose them under the names the Qualcomm sources use.  The macros are only
// active in translation units that get this header via -include, i.e. the
// vendor display modules; nothing else in the tree sees them.
//
#define AsciiStrnCpy          QcomLegacyAsciiStrnCpy
#define AsciiStrToUnicodeStr  QcomLegacyAsciiStrToUnicodeStr
#define StrCat                QcomLegacyStrCat

#endif /* QCOM_LEGACY_STR_LIB_H_ */
