/** @file
  FajitaSpmiDxe - install the Qualcomm SPMI protocol on top of the vendored
  Qualcomm SPMILib.

  The SDM845 build used to pull a prebuilt DXE binary
  (sdm845Pkg/Binary/845/SPMI/SPMI.efi, source QcomPkg/Drivers/SPMIDxe) that
  linked Qualcomm's SPMILib, initialised the PMIC arbiter and installed
  gQcomSpmiProtocolGuid.  We already vendor the same library for
  FajitaPonReportDxe (BDS) and FajitaResetSystemLib (runtime), so this driver
  is the EDK2-side replacement: same protocol GUID, same interface layout,
  same initialisation order, no prebuilt blob.

  The protocol wrappers are a 1:1 port of QcomPkg/Drivers/SPMIDxe/SPMIDxe.c
  (TPL_CALLBACK bracketing included), except that the Spmi_Result returned by
  the library is mapped to an EFI_STATUS because the interface we publish is
  described in EFI terms.  SPMI_SUCCESS is 0 and so is EFI_SUCCESS, and none
  of the in-tree consumers compare against a specific error code - they only
  test "== SPMI_SUCCESS" - so the mapping is transparent to them.

  Copyright (c) 2026, OpenCode. All rights reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>

#include <Library/BaseLib.h>
#include <Library/DebugLib.h>
#include <Library/UefiBootServicesTableLib.h>

#include <Protocol/QcomSpmi.h>

#include "SpmiBus.h"
#include "SpmiTypes.h"

/**
  Map the SPMILib result type onto EFI_STATUS.

  SPMI_SUCCESS is 0 == EFI_SUCCESS.  Only the timeout is worth preserving,
  everything else is a device-side failure.
**/
STATIC
EFI_STATUS
SpmiResultToStatus (
  IN Spmi_Result  Result
  )
{
  switch (Result) {
    case SPMI_SUCCESS:
      return EFI_SUCCESS;
    case SPMI_FAILURE_TRANSACTION_TIMEOUT:
      return EFI_TIMEOUT;
    default:
      return EFI_DEVICE_ERROR;
  }
}

/**
  Convert the protocol's Flags argument into the library's access priority.

  Qualcomm's protocol takes the priority in this slot (EFISPMI.h: eAccessPriority)
  and every in-tree caller passes SPMI_ACCESS_PRIORITY_LOW (0).  Accept the
  documented HIGH value too and treat anything else as LOW instead of letting
  a bogus value index the arbiter's priority tables.
**/
STATIC
Spmi_AccessPriority
SpmiPriorityFromFlags (
  IN UINT32  Flags
  )
{
  if (Flags == (UINT32)SPMI_ACCESS_PRIORITY_HIGH) {
    return SPMI_ACCESS_PRIORITY_HIGH;
  }

  return SPMI_ACCESS_PRIORITY_LOW;
}

/**
  QCOM_SPMI_PROTOCOL.Read - read Len bytes starting at RegisterOffset.
**/
STATIC
EFI_STATUS
EFIAPI
FajitaSpmiRead (
  IN  QCOM_SPMI_PROTOCOL  *This,
  IN  UINT32              SlaveId,
  IN  UINT32              Flags,
  IN  UINT32              RegisterOffset,
  OUT UINT8               *Buffer,
  IN  UINT32              Length,
  OUT UINT32              *LengthRead
  )
{
  EFI_TPL      PreviousTpl;
  Spmi_Result  Result;
  UINT32       BytesRead;

  if (This == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  BytesRead = 0;

  PreviousTpl = gBS->RaiseTPL (TPL_CALLBACK);
  Result      = SpmiBus_ReadLong (
                  SlaveId,
                  SpmiPriorityFromFlags (Flags),
                  RegisterOffset,
                  Buffer,
                  Length,
                  &BytesRead
                  );
  gBS->RestoreTPL (PreviousTpl);

  if (LengthRead != NULL) {
    *LengthRead = BytesRead;
  }

  return SpmiResultToStatus (Result);
}

/**
  QCOM_SPMI_PROTOCOL.Write - write Len bytes starting at RegisterOffset.
**/
STATIC
EFI_STATUS
EFIAPI
FajitaSpmiWrite (
  IN QCOM_SPMI_PROTOCOL  *This,
  IN UINT32              SlaveId,
  IN UINT32              Flags,
  IN UINT32              RegisterOffset,
  IN UINT8               *Buffer,
  IN UINT32              Length
  )
{
  EFI_TPL      PreviousTpl;
  Spmi_Result  Result;

  if (This == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  PreviousTpl = gBS->RaiseTPL (TPL_CALLBACK);
  Result      = SpmiBus_WriteLong (
                  SlaveId,
                  SpmiPriorityFromFlags (Flags),
                  RegisterOffset,
                  Buffer,
                  Length
                  );
  gBS->RestoreTPL (PreviousTpl);

  return SpmiResultToStatus (Result);
}

/**
  QCOM_SPMI_PROTOCOL.ReadModifyWriteLongByte.
**/
STATIC
EFI_STATUS
EFIAPI
FajitaSpmiReadModifyWriteLongByte (
  IN  QCOM_SPMI_PROTOCOL  *This,
  IN  UINT32              SlaveId,
  IN  UINT32              Flags,
  IN  UINT32              RegisterOffset,
  IN  UINT32              WriteData,
  IN  UINT32              Mask,
  OUT UINT8               *DataWritten
  )
{
  EFI_TPL      PreviousTpl;
  Spmi_Result  Result;
  UINT8        Written;

  if (This == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  Written     = 0;
  PreviousTpl = gBS->RaiseTPL (TPL_CALLBACK);
  Result      = SpmiBus_ReadModifyWriteLongByte (
                  SlaveId,
                  SpmiPriorityFromFlags (Flags),
                  RegisterOffset,
                  WriteData,
                  Mask,
                  &Written
                  );
  gBS->RestoreTPL (PreviousTpl);

  if (DataWritten != NULL) {
    *DataWritten = Written;
  }

  return SpmiResultToStatus (Result);
}

/**
  QCOM_SPMI_PROTOCOL.Command - SPMI reset/sleep/shutdown/wakeup.
**/
STATIC
EFI_STATUS
EFIAPI
FajitaSpmiCommand (
  IN QCOM_SPMI_PROTOCOL  *This,
  IN UINT32              SlaveId,
  IN UINT32              Flags,
  IN UINT32              Command
  )
{
  EFI_TPL      PreviousTpl;
  Spmi_Result  Result;

  if (This == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  PreviousTpl = gBS->RaiseTPL (TPL_CALLBACK);
  Result      = SpmiBus_Command (
                  SlaveId,
                  SpmiPriorityFromFlags (Flags),
                  (Spmi_Command)Command
                  );
  gBS->RestoreTPL (PreviousTpl);

  return SpmiResultToStatus (Result);
}

/**
  QCOM_SPMI_PROTOCOL.ReadLongDebug - read through the QDSS debug channel.

  pm_comm_spmi_lite.c uses this as an optional fast path and falls back to
  ReadLong when it fails, so it must exist even though the vendored library's
  XBL configuration normally has no debug channel.
**/
STATIC
EFI_STATUS
EFIAPI
FajitaSpmiReadLongDebug (
  IN  QCOM_SPMI_PROTOCOL  *This,
  IN  UINT32              SlaveId,
  IN  UINT32              Flags,
  IN  UINT32              RegisterOffset,
  OUT UINT8               *Buffer,
  IN  UINT32              Length
  )
{
  EFI_TPL      PreviousTpl;
  Spmi_Result  Result;

  if (This == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  PreviousTpl = gBS->RaiseTPL (TPL_CALLBACK);
  Result      = SpmiBus_ReadLongDebug (
                  (uint8)SlaveId,
                  SpmiPriorityFromFlags (Flags),
                  (uint16)RegisterOffset,
                  Buffer,
                  Length
                  );
  gBS->RestoreTPL (PreviousTpl);

  return SpmiResultToStatus (Result);
}

/**
  QCOM_SPMI_PROTOCOL.WriteLongDebug - write through the QDSS debug channel.
**/
STATIC
EFI_STATUS
EFIAPI
FajitaSpmiWriteLongDebug (
  IN QCOM_SPMI_PROTOCOL  *This,
  IN UINT32              SlaveId,
  IN UINT32              Flags,
  IN UINT32              RegisterOffset,
  IN UINT8               *Buffer,
  IN UINT32              Length
  )
{
  EFI_TPL      PreviousTpl;
  Spmi_Result  Result;

  if (This == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  PreviousTpl = gBS->RaiseTPL (TPL_CALLBACK);
  Result      = SpmiBus_WriteLongDebug (
                  (uint8)SlaveId,
                  SpmiPriorityFromFlags (Flags),
                  (uint16)RegisterOffset,
                  Buffer,
                  Length
                  );
  gBS->RestoreTPL (PreviousTpl);

  return SpmiResultToStatus (Result);
}

//
// The published interface.  Static storage, so the handle stays valid for the
// lifetime of the firmware (PmicDxe keeps a raw pointer to it).
//
STATIC QCOM_SPMI_PROTOCOL  mSpmiProtocol = {
  QCOM_SPMI_REVISION,
  FajitaSpmiRead,
  FajitaSpmiWrite,
  FajitaSpmiReadModifyWriteLongByte,
  FajitaSpmiCommand,
  FajitaSpmiReadLongDebug,
  FajitaSpmiWriteLongDebug
};

/**
  FajitaSpmiDxe entry point.

  Brings the PMIC arbiter up exactly where the prebuilt SPMI.efi used to do it
  (APRIORI DXE, before PmicDxe) and installs the protocol.  If the bus cannot
  be initialised the protocol is not installed, so PmicDxe's dependency is
  never satisfied instead of the driver touching a dead bus: that mirrors
  QcomPkg/Drivers/SPMIDxe/SPMIDxe.c.
**/
EFI_STATUS
EFIAPI
FajitaSpmiDxeInitialize (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  Spmi_Result  Result;

  Result = SpmiBus_Init ();
  if (Result != SPMI_SUCCESS) {
    DEBUG ((
      DEBUG_ERROR,
      "FajitaSpmiDxe: SpmiBus_Init failed (%d), gQcomSpmiProtocolGuid not installed\n",
      Result
      ));
    return EFI_DEVICE_ERROR;
  }

  DEBUG ((
    DEBUG_INFO,
    "FajitaSpmiDxe: SPMI bus initialised, installing gQcomSpmiProtocolGuid\n"
    ));

  return gBS->InstallMultipleProtocolInterfaces (
                &ImageHandle,
                &gQcomSpmiProtocolGuid,
                &mSpmiProtocol,
                NULL
                );
}
