/** @file UncachedMemoryAllocationLib.c

  Compatibility shim for UncachedMemoryAllocationLib.

  Qualcomm's charger/thermal libraries (FuseControlLib, QcomLib's
  DebugFvLoader, GuidedFvLib's FvPIL/ElfParser) allocate their working buffers
  with ArmPkg's UncachedMemoryAllocationLib.  Upstream edk2 removed that library
  (and its header) from ArmPkg, so it no longer exists in the edk2 revision this
  tree builds against.

  The public header shipped next to this file is the *verbatim* copy from the
  edk2 fork that boot_images ships (ArmPkg/Include/Library/
  UncachedMemoryAllocationLib.h).  This .c re-implements the same contract with
  the same mechanism the original used -- ordinary EFI page allocation followed
  by gDS->SetMemorySpaceAttributes(..., EFI_MEMORY_WC) -- so that Qualcomm's
  callers behave identically without a single line of their code changing.

  Only UncachedAllocateAlignedPool() is actually reachable from the charger
  stack; the rest of the API is provided because the header declares it.

  Copyright (c) 2026, OpenCode. All rights reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>

#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/DxeServicesTableLib.h>
#include <Library/UncachedMemoryAllocationLib.h>

//
// Bookkeeping node: the original library kept an RB tree of allocations so it
// could undo the WC attribute and know the page count on free.  A singly linked
// list is sufficient here (a handful of allocations at boot).
//
typedef struct _UNCACHED_ALLOCATION {
  EFI_PHYSICAL_ADDRESS            Base;
  UINTN                           Pages;
  struct _UNCACHED_ALLOCATION     *Next;
} UNCACHED_ALLOCATION;

STATIC UNCACHED_ALLOCATION  *mUncachedList = NULL;

STATIC
VOID
TrackAllocation (
  IN EFI_PHYSICAL_ADDRESS  Base,
  IN UINTN                 Pages
  )
{
  UNCACHED_ALLOCATION  *Node;

  Node = AllocatePool (sizeof (*Node));
  if (Node == NULL) {
    return;
  }

  Node->Base = Base;
  Node->Pages = Pages;
  Node->Next = mUncachedList;
  mUncachedList = Node;
}

STATIC
BOOLEAN
UntrackAllocation (
  IN  EFI_PHYSICAL_ADDRESS  Base,
  OUT UINTN                 *Pages
  )
{
  UNCACHED_ALLOCATION  *Node;
  UNCACHED_ALLOCATION  **Link;

  for (Link = &mUncachedList; *Link != NULL; Link = &(*Link)->Next) {
    Node = *Link;
    if (Node->Base == Base) {
      *Link = Node->Next;
      *Pages = Node->Pages;
      FreePool (Node);
      return TRUE;
    }
  }

  return FALSE;
}

STATIC
VOID *
AllocPages (
  IN EFI_ALLOCATE_TYPE     Type,
  IN EFI_MEMORY_TYPE       MemoryType,
  IN UINTN                 Pages,
  IN UINTN                 Alignment
  )
{
  EFI_STATUS             Status;
  EFI_PHYSICAL_ADDRESS   Memory;
  EFI_GCD_MEMORY_SPACE_DESCRIPTOR  Descriptor;

  if ((Pages == 0) || (Alignment > EFI_PAGE_SIZE)) {
    return NULL;
  }

  Memory = (Type == AllocateMaxAddress) ? (EFI_PHYSICAL_ADDRESS)(UINTN)-1 : 0;
  Status = gBS->AllocatePages (Type, MemoryType, Pages, &Memory);
  if (EFI_ERROR (Status)) {
    return NULL;
  }

  Status = gDS->GetMemorySpaceDescriptor (Memory, &Descriptor);
  if (EFI_ERROR (Status)) {
    gBS->FreePages (Memory, Pages);
    return NULL;
  }

  Status = gDS->SetMemorySpaceAttributes (
                 Memory,
                 EFI_PAGES_TO_SIZE (Pages),
                 Descriptor.Attributes | EFI_MEMORY_WC
                 );
  if (EFI_ERROR (Status)) {
    gBS->FreePages (Memory, Pages);
    return NULL;
  }

  TrackAllocation (Memory, Pages);
  return (VOID *)(UINTN)Memory;
}

STATIC
VOID
FreeAllocedPages (
  IN VOID   *Buffer
  )
{
  EFI_PHYSICAL_ADDRESS  Memory;
  UINTN                 Pages;

  if (Buffer == NULL) {
    return;
  }

  Memory = (EFI_PHYSICAL_ADDRESS)(UINTN)Buffer;
  if (!UntrackAllocation (Memory, &Pages)) {
    DEBUG ((DEBUG_WARN, "%a: %p was not allocated here\n", __FUNCTION__, Buffer));
    return;
  }

  gDS->SetMemorySpaceAttributes (Memory, EFI_PAGES_TO_SIZE (Pages), EFI_MEMORY_WB);
  gBS->FreePages (Memory, Pages);
}

VOID *
EFIAPI
UncachedAllocatePages (
  IN UINTN  Pages
  )
{
  return AllocPages (AllocateAnyPages, EfiBootServicesData, Pages, 0);
}

VOID *
EFIAPI
UncachedAllocateRuntimePages (
  IN UINTN  Pages
  )
{
  return AllocPages (AllocateAnyPages, EfiRuntimeServicesData, Pages, 0);
}

VOID *
EFIAPI
UncachedAllocateReservedPages (
  IN UINTN  Pages
  )
{
  return AllocPages (AllocateAnyPages, EfiReservedMemoryType, Pages, 0);
}

VOID
EFIAPI
UncachedFreePages (
  IN VOID   *Buffer,
  IN UINTN  Pages
  )
{
  (VOID)Pages;
  FreeAllocedPages (Buffer);
}

VOID *
EFIAPI
UncachedAllocateAlignedPages (
  IN UINTN  Pages,
  IN UINTN  Alignment
  )
{
  return AllocPages (AllocateAnyPages, EfiBootServicesData, Pages, Alignment);
}

VOID *
EFIAPI
UncachedAllocateAlignedRuntimePages (
  IN UINTN  Pages,
  IN UINTN  Alignment
  )
{
  return AllocPages (AllocateAnyPages, EfiRuntimeServicesData, Pages, Alignment);
}

VOID *
EFIAPI
UncachedAllocateAlignedReservedPages (
  IN UINTN  Pages,
  IN UINTN  Alignment
  )
{
  return AllocPages (AllocateAnyPages, EfiReservedMemoryType, Pages, Alignment);
}

VOID
EFIAPI
UncachedFreeAlignedPages (
  IN VOID   *Buffer,
  IN UINTN  Pages
  )
{
  (VOID)Pages;
  FreeAllocedPages (Buffer);
}

STATIC
VOID *
AllocPool (
  IN UINTN  AllocationSize,
  IN UINTN  Alignment,
  IN BOOLEAN  Zero,
  IN BOOLEAN  Copy,
  IN VOID   *Buffer OPTIONAL
  )
{
  VOID   *RetVal;
  UINTN  Pages;

  if (AllocationSize == 0) {
    return NULL;
  }

  Pages = EFI_SIZE_TO_PAGES (AllocationSize + ((Alignment > 1) ? Alignment : 0));
  RetVal = AllocPages (AllocateAnyPages, EfiBootServicesData, Pages, Alignment);
  if (RetVal == NULL) {
    return NULL;
  }

  if (Zero) {
    ZeroMem (RetVal, EFI_PAGES_TO_SIZE (Pages));
  }

  if (Copy && (Buffer != NULL)) {
    CopyMem (RetVal, Buffer, AllocationSize);
  }

  return RetVal;
}

VOID *
EFIAPI
UncachedAllocatePool (
  IN UINTN  AllocationSize
  )
{
  return AllocPool (AllocationSize, 0, FALSE, FALSE, NULL);
}

VOID *
EFIAPI
UncachedAllocateAlignedPool (
  IN UINTN  AllocationSize,
  IN UINTN  Alignment
  )
{
  return AllocPool (AllocationSize, Alignment, FALSE, FALSE, NULL);
}

VOID *
EFIAPI
UncachedAllocateZeroPool (
  IN UINTN  AllocationSize
  )
{
  return AllocPool (AllocationSize, 0, TRUE, FALSE, NULL);
}

VOID *
EFIAPI
UncachedAllocateAlignedZeroPool (
  IN UINTN  AllocationSize,
  IN UINTN  Alignment
  )
{
  return AllocPool (AllocationSize, Alignment, TRUE, FALSE, NULL);
}

VOID *
EFIAPI
UncachedAllocateCopyPool (
  IN UINTN       AllocationSize,
  IN CONST VOID  *Buffer
  )
{
  return AllocPool (AllocationSize, 0, FALSE, TRUE, (VOID *)Buffer);
}

VOID *
EFIAPI
UncachedAllocateAlignedCopyPool (
  IN UINTN       AllocationSize,
  IN CONST VOID  *Buffer,
  IN UINTN       Alignment
  )
{
  return AllocPool (AllocationSize, Alignment, FALSE, TRUE, (VOID *)Buffer);
}

VOID
EFIAPI
UncachedFreePool (
  IN VOID  *Buffer
  )
{
  FreeAllocedPages (Buffer);
}

VOID
EFIAPI
UncachedFreeAlignedPool (
  IN VOID  *Buffer
  )
{
  FreeAllocedPages (Buffer);
}

VOID *
EFIAPI
UncachedSafeFreePool (
  IN VOID  *Buffer
  )
{
  if (Buffer != NULL) {
    FreeAllocedPages (Buffer);
  }
}
