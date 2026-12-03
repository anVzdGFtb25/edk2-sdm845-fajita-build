/** @file EfiFileLib.c

  Minimal EfiFileLib instance.

  Why this file exists: QcomUtilsLib (a dependency of ChargerLib) calls
  EfiOpen()/EfiReadAllocatePool()/EfiClose() and includes
  <Library/EfiFileLib.h>.  The header is still shipped by EmbeddedPkg, but the
  library instance was deleted from edk2 together with IntelFrameworkPkg's Ebl
  stack (the original resolved "fsN:\path", "Fv#:..." and TFTP names through
  EblNetworkLib).  boot_images ships a copy under
  xbl2nd/EmbeddedPkg/Library/EfiFileLib, but it cannot be built here because it
  includes EblNetworkLib.h, which no longer exists in edk2 or edk2-platforms.

  This instance implements the file-system half of the contract -- the only half
  the charger stack can reach -- on plain EFI_SIMPLE_FILE_SYSTEM.  The
  firmware-volume / TFTP name forms return NULL with a debug message; nothing in
  the charger path uses them.

  Copyright (c) 2026, OpenCode. All rights reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>

#include <Guid/FileInfo.h>
#include <Protocol/SimpleFileSystem.h>

#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/EfiFileLib.h>

#define MAX_FILE_NAME_CHARS  512

/**
  Strip an optional "fsN:" volume designator and normalise to a backslash
  rooted UTF-16 path in FileName.
**/
STATIC
VOID
PathToUnicode (
  IN  CONST CHAR8  *PathName,
  OUT CHAR16       *FileName,
  IN  UINTN        FileNameChars
  )
{
  CONST CHAR8  *Path;
  CONST CHAR8  *Colon;
  UINTN        Index;

  Path  = PathName;
  Colon = AsciiStrStr (PathName, ":");
  if ((Colon != NULL) && (Colon - PathName <= 4)) {
    Path = Colon + 1;
  }

  Index = 0;
  if ((Path[0] != '\\') && (Path[0] != '/')) {
    FileName[Index++] = L'\\';
  }

  for ( ; (Path[0] != '\0') && (Index + 1 < FileNameChars); Path++) {
    FileName[Index++] = (CHAR16)((Path[0] == '/') ? '\\' : Path[0]);
  }

  FileName[Index] = L'\0';
}

/**
  Try to open `PathName` on every simple file system in the system.
**/
STATIC
EFI_FILE *
OpenOnAnyVolume (
  IN  CONST CHAR8  *PathName
  )
{
  EFI_STATUS                       Status;
  EFI_HANDLE                       *Handles;
  UINTN                            HandleCount;
  UINTN                            Index;
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL  *Fs;
  EFI_FILE                         *Root;
  EFI_FILE                         *File;
  CHAR16                           FileName[MAX_FILE_NAME_CHARS];

  PathToUnicode (PathName, FileName, ARRAY_SIZE (FileName));

  Handles = NULL;
  Status  = gBS->LocateHandleBuffer (
                   ByProtocol,
                   &gEfiSimpleFileSystemProtocolGuid,
                   NULL,
                   &HandleCount,
                   &Handles
                   );
  if (EFI_ERROR (Status)) {
    return NULL;
  }

  File = NULL;
  for (Index = 0; Index < HandleCount; Index++) {
    Status = gBS->HandleProtocol (Handles[Index], &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Fs);
    if (EFI_ERROR (Status)) {
      continue;
    }

    Status = Fs->OpenVolume (Fs, &Root);
    if (EFI_ERROR (Status)) {
      continue;
    }

    Status = Root->Open (Root, &File, FileName, EFI_FILE_MODE_READ, 0);
    if (EFI_ERROR (Status)) {
      File = NULL;
    }

    Root->Close (Root);
    if (File != NULL) {
      break;
    }
  }

  FreePool (Handles);
  return File;
}

EFI_OPEN_FILE *
EFIAPI
EfiOpen (
  IN  CHAR8                *PathName,
  IN  CONST UINT64         OpenMode,
  IN  CONST EFI_SECTION_TYPE  SectionType
  )
{
  EFI_OPEN_FILE  *OpenFile;
  EFI_FILE       *File;

  if (PathName == NULL) {
    return NULL;
  }

  if (SectionType != 0) {
    DEBUG ((DEBUG_WARN, "%a: FV section opens are unsupported (%a)\n", __FUNCTION__, PathName));
    return NULL;
  }

  if ((OpenMode & EFI_FILE_MODE_READ) == 0) {
    DEBUG ((DEBUG_WARN, "%a: only read mode is supported (%a)\n", __FUNCTION__, PathName));
    return NULL;
  }

  File = OpenOnAnyVolume (PathName);
  if (File == NULL) {
    DEBUG ((DEBUG_WARN, "%a: %a not found\n", __FUNCTION__, PathName));
    return NULL;
  }

  OpenFile = AllocateZeroPool (sizeof (*OpenFile));
  if (OpenFile == NULL) {
    File->Close (File);
    return NULL;
  }

  OpenFile->Version         = 0x00010000;
  OpenFile->Type            = EfiOpenFileSystem;
  OpenFile->FsFileHandle    = File;
  OpenFile->FileName        = AllocateCopyPool (AsciiStrSize (PathName), PathName);
  OpenFile->CurrentPosition = 0;

  return OpenFile;
}

EFI_STATUS
EFIAPI
EfiClose (
  IN  EFI_OPEN_FILE  *Stream
  )
{
  if (Stream == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  if (Stream->FsFileHandle != NULL) {
    Stream->FsFileHandle->Close (Stream->FsFileHandle);
  }

  if (Stream->FileName != NULL) {
    FreePool (Stream->FileName);
  }

  if (Stream->Buffer != NULL) {
    FreePool (Stream->Buffer);
  }

  FreePool (Stream);

  return EFI_SUCCESS;
}

EFI_STATUS
EFIAPI
EfiRead (
  IN  EFI_OPEN_FILE  *Stream,
  OUT VOID           *Buffer,
  OUT UINTN          *BufferSize
  )
{
  EFI_STATUS  Status;

  if ((Stream == NULL) || (Stream->FsFileHandle == NULL) ||
      (Buffer == NULL) || (BufferSize == NULL)) {
    return EFI_INVALID_PARAMETER;
  }

  Status = Stream->FsFileHandle->Read (Stream->FsFileHandle, BufferSize, Buffer);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Stream->CurrentPosition += *BufferSize;
  return EFI_SUCCESS;
}

EFI_STATUS
EFIAPI
EfiReadAllocatePool (
  IN  EFI_OPEN_FILE  *Stream,
  OUT VOID           **Buffer,
  OUT UINTN          *BufferSize
  )
{
  EFI_STATUS     Status;
  EFI_FILE_INFO  *FileInfo;
  UINTN          InfoSize;
  UINTN          ReadSize;
  VOID           *Data;

  if ((Stream == NULL) || (Stream->FsFileHandle == NULL) ||
      (Buffer == NULL) || (BufferSize == NULL)) {
    return EFI_INVALID_PARAMETER;
  }

  InfoSize = 0;
  Status   = Stream->FsFileHandle->GetInfo (Stream->FsFileHandle, &gEfiFileInfoGuid, &InfoSize, NULL);
  if (Status != EFI_BUFFER_TOO_SMALL) {
    return Status;
  }

  FileInfo = AllocatePool (InfoSize);
  if (FileInfo == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }

  Status = Stream->FsFileHandle->GetInfo (Stream->FsFileHandle, &gEfiFileInfoGuid, &InfoSize, FileInfo);
  if (EFI_ERROR (Status)) {
    FreePool (FileInfo);
    return Status;
  }

  ReadSize = (UINTN)FileInfo->FileSize;
  FreePool (FileInfo);

  Data = AllocatePool (ReadSize);
  if (Data == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }

  Status = Stream->FsFileHandle->Read (Stream->FsFileHandle, &ReadSize, Data);
  if (EFI_ERROR (Status) && (Status != EFI_END_OF_FILE)) {
    FreePool (Data);
    return Status;
  }

  Stream->CurrentPosition += ReadSize;
  *Buffer     = Data;
  *BufferSize = ReadSize;
  return EFI_SUCCESS;
}
