/** @file QcomDisplayStubLib.c

  EDK2 port glue: compile-only stubs for the two Qualcomm libraries that the
  display stack references but that this firmware does not host yet.

  QcomLib   - only five FAT helpers are reached, and only from the debug-log /
              splash-from-partition paths of MDPLib (DisplayUtils.c).  The
              display bring-up path does not use them.  Vendoring the real
              QcomLib pulls in GuidedFvLib, the FAT stack and the secure-boot
              code (209 KB + deps), which is not justified for five unused
              helpers yet.

  NpaApiLib - the display stack issues clock / bus votes through npa_*.  The
              real NpaApiLib needs DALFwkLib + DALModEnvLib (the whole DAL
              framework).  These stubs accept the votes and do nothing, so the
              sequence completes; clock rates stay whatever ABL left behind.
              THIS IS COMPILE-ONLY: no vote is actually applied.

  Both are intentionally loud in the debug log so a device test that depends
  on them is obvious.

  Not Qualcomm code.  Copyright (c) 2026, OpenCode.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/DebugLib.h>
#include <Library/QcomLib.h>
#include <Library/npa.h>

/* ------------------------------------------------------------------------ */
/* QcomLib: the five FAT helpers reached by MDPLib/DisplayUtils.c            */
/* ------------------------------------------------------------------------ */

/**
  Mount a FAT partition.  STUB: not implemented.

  @param  PartitionLabel  GPT partition label

  @retval EFI_UNSUPPORTED always
**/
EFI_STATUS
MountFatPartition (
  CHAR16  *PartitionLabel
  )
{
  DEBUG ((DEBUG_WARN, "QcomDisplayStubLib: MountFatPartition(%s) not implemented\n", PartitionLabel));
  return EFI_UNSUPPORTED;
}

/**
  Get a file size.  STUB: not implemented.

  @retval EFI_UNSUPPORTED always
**/
EFI_STATUS
GetFileSize (
  IN  CHAR16    *Path,
  IN  EFI_GUID  *RootDeviceType,
  IN  EFI_GUID  *PartitionType,
  IN  CHAR16    *PartitionLabel,
  IN  BOOLEAN   SelectNonRemovable,
  IN  CHAR8     *VolumeName,
  OUT UINT32    *FileSize
  )
{
  DEBUG ((DEBUG_WARN, "QcomDisplayStubLib: GetFileSize not implemented\n"));
  return EFI_UNSUPPORTED;
}

/**
  Read a file.  STUB: not implemented.

  @retval EFI_UNSUPPORTED always
**/
EFI_STATUS
ReadFile (
  IN     CHAR16    *Path,
  IN     EFI_GUID  *RootDeviceType,
  IN     EFI_GUID  *PartitionType,
  IN     CHAR16    *PartitionLabel,
  IN     BOOLEAN   SelectNonRemovable,
  IN     CHAR8     *VolumeName,
  IN OUT UINTN     *BytesToRead,
  IN     UINT64    ReadOffset,
  OUT    UINT8     *FileBuffer,
  IN     UINT32    FileBufferSize
  )
{
  DEBUG ((DEBUG_WARN, "QcomDisplayStubLib: ReadFile not implemented\n"));
  return EFI_UNSUPPORTED;
}

/**
  Write a file.  STUB: not implemented.

  @retval EFI_UNSUPPORTED always
**/
EFI_STATUS
WriteFile (
  IN     CHAR16    *Path,
  IN     EFI_GUID  *RootDeviceType,
  IN     EFI_GUID  *PartitionType,
  IN     CHAR16    *PartitionLabel,
  IN     BOOLEAN   SelectNonRemovable,
  IN     CHAR8     *VolumeName,
  IN OUT UINTN     *BytesToWrite,
  IN     UINT64    WriteOffset,
  OUT    UINT8     *FileBuffer,
  IN     UINT32    FileBufferSize
  )
{
  DEBUG ((DEBUG_WARN, "QcomDisplayStubLib: WriteFile not implemented\n"));
  return EFI_UNSUPPORTED;
}

/**
  Delete a file.  STUB: not implemented.

  @retval EFI_UNSUPPORTED always
**/
EFI_STATUS
DeleteFile (
  IN CHAR16    *Path,
  IN EFI_GUID  *RootDeviceType,
  IN EFI_GUID  *PartitionType,
  IN CHAR16    *PartitionLabel,
  IN BOOLEAN   SelectNonRemovable,
  IN CHAR8     *VolumeName
  )
{
  DEBUG ((DEBUG_WARN, "QcomDisplayStubLib: DeleteFile not implemented\n"));
  return EFI_UNSUPPORTED;
}

/* ------------------------------------------------------------------------ */
/* NpaApiLib: clock / bus votes.  STUB: accepted and ignored.                */
/* ------------------------------------------------------------------------ */

STATIC UINT8  mDummyNpaClient;

/**
  Create a synchronous NPA client.  STUB: hands back a dummy handle.

  @return A non-NULL dummy handle.
**/
npa_client_handle
npa_create_sync_client_ex (
  const char       *resource_name,
  const char       *client_name,
  npa_client_type   client_type,
  unsigned int      client_value,
  void             *client_ref
  )
{
  DEBUG ((DEBUG_WARN, "QcomDisplayStubLib: NPA vote for \"%a\" ignored (stub)\n", resource_name));
  return (npa_client_handle)&mDummyNpaClient;
}

/**
  Issue a scalar request.  STUB: ignored.
**/
void
npa_issue_scalar_request (
  npa_client_handle   client,
  npa_resource_state  state
  )
{
}

/**
  Issue a vector request.  STUB: ignored.
**/
void
npa_issue_vector_request (
  npa_client_handle    client,
  unsigned int         num_elems,
  npa_resource_state  *vector
  )
{
}

/**
  Complete a request.  STUB: ignored.
**/
void
npa_complete_request (
  npa_client_handle  client
  )
{
}

/* ------------------------------------------------------------------------ */
/* Boot-path helpers reached from MDPLib (debug / ULog / splash code paths).  */
/* All compile-only stubs; none of them is on the display bring-up path.      */
/* ------------------------------------------------------------------------ */

/**
  Is this a retail (production-mode) unit?  STUB: answers "not retail".

  @retval FALSE always
**/
BOOLEAN
IsInRetailMode (
  VOID
  )
{
  return FALSE;
}

/**
  Highest DDR bank bit, from the SMEM RAM partition table.  STUB: not
  available.  MDPLib only logs a warning when this fails (MDPSystem.c:927).

  @param  HighBankBit  Unchanged on failure

  @retval EFI_NOT_FOUND always
**/
EFI_STATUS
GetHighestBankBit (
  IN OUT UINT8  *HighBankBit
  )
{
  DEBUG ((DEBUG_WARN, "QcomDisplayStubLib: GetHighestBankBit not implemented\n"));
  return EFI_NOT_FOUND;
}

/**
  Load a file out of a GUIDed FV.  STUB: not implemented.

  @retval EFI_UNSUPPORTED always
**/
EFI_STATUS
LoadFileFromGuidedFv (
  EFI_GUID   *FvGuid,
  CHAR8      *FileName,
  OUT UINT8  **FileBuffer,
  OUT UINTN  *FileSize
  )
{
  DEBUG ((DEBUG_WARN, "QcomDisplayStubLib: LoadFileFromGuidedFv not implemented\n"));
  return EFI_UNSUPPORTED;
}

/**
  Boot device probe.  STUB: this platform boots from UFS.

  @retval TRUE
**/
BOOLEAN
boot_from_ufs (
  VOID
  )
{
  return TRUE;
}

/**
  Boot device probe.  STUB.

  @retval FALSE
**/
BOOLEAN
boot_from_emmc (
  VOID
  )
{
  return FALSE;
}
