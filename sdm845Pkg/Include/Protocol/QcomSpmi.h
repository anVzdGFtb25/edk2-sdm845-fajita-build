#ifndef __QCOM_SPMI_PROTOCOL_H__
#define __QCOM_SPMI_PROTOCOL_H__

//
// Qualcomm SPMI protocol.
//
// This is the UEFI protocol originally installed by the prebuilt DXE binary
// (sdm845Pkg/Binary/845/SPMI/SPMI.efi, source: QcomPkg/Drivers/SPMIDxe).
// On this platform it is now installed by
// sdm845Pkg/Drivers/FajitaSpmiDxe on top of the vendored Qualcomm SPMILib
// (sdm845Pkg/Library/FajitaSpmiRuntimeLib).
//
// The layout must stay binary-identical to Qualcomm's EFI_QCOM_SPMI_PROTOCOL
// (boot_images/QcomPkg/Include/Protocol/EFISPMI.h):
//
//   UINT64 Revision;                  // SPMI_DXE_REVISION = 0x00010000
//   SPMI_READLONG                  ReadLong;
//   SPMI_WRITELONG                 WriteLong;
//   SPMI_READMODIFYWRITELONGBYTE   ReadModifyWriteLongByte;
//   SPMI_COMMAND                   Command;
//   SPMI_READLONGDEBUG             ReadLongDebug;
//   SPMI_WRITELONGDEBUG            WriteLongDebug;
//
// Revision stays UINT64 here so the padding before the first pointer cannot
// depend on the compiler: 0x00010000 occupies the low half and the high half
// is zero, which is what the prebuilt driver emitted as well.
//
// Arguments, as used by the in-tree consumers (PmicDxe -> SPMIApiLib,
// CrashDumpDxe -> direct LocateProtocol):
//
//   SlaveId        packed SPMI address byte, (bus << 4) | USID.  0x00 is
//                  PM8998 (USID 0), 0x02 is PMI8998 (USID 2).
//   Flags          0 = SPMI_ACCESS_PRIORITY_LOW, 1 = HIGH.  Every in-tree
//                  caller passes 0; the value is forwarded to the library as
//                  its Spmi_AccessPriority argument.
//   RegisterOffset flat 16-bit register offset inside the slave's peripheral
//                  space, e.g. 0x85A for PM8998 PON PS_HOLD_RST_CTL
//                  (PON base 0x800 + 0x5A).
//
// All six members return EFI_SUCCESS on success (SPMI_SUCCESS is 0 as well, so
// existing callers that compare against SPMI_SUCCESS/SPMI_BUS_SUCCESS keep
// working); failures are mapped to EFI_TIMEOUT / EFI_DEVICE_ERROR.
//

#define QCOM_SPMI_PROTOCOL_GUID                                       \
  {                                                                   \
    0xfa5f306b, 0xf47d, 0x4ac4,                                       \
    {                                                                 \
      0xa4, 0x7d, 0x88, 0x2f, 0x82, 0x04, 0xec, 0x30                  \
    }                                                                 \
  }

#define QCOM_SPMI_REVISION  0x00010000ULL

typedef struct _QCOM_SPMI_PROTOCOL QCOM_SPMI_PROTOCOL;

typedef
EFI_STATUS
(EFIAPI *QCOM_SPMI_READ)(
  IN  QCOM_SPMI_PROTOCOL  *This,
  IN  UINT32              SlaveId,
  IN  UINT32              Flags,
  IN  UINT32              RegisterOffset,
  OUT UINT8               *Buffer,
  IN  UINT32              Length,
  OUT UINT32              *LengthRead
  );

typedef
EFI_STATUS
(EFIAPI *QCOM_SPMI_WRITE)(
  IN  QCOM_SPMI_PROTOCOL  *This,
  IN  UINT32              SlaveId,
  IN  UINT32              Flags,
  IN  UINT32              RegisterOffset,
  IN  UINT8               *Buffer,
  IN  UINT32              Length
  );

typedef
EFI_STATUS
(EFIAPI *QCOM_SPMI_READMODIFYWRITELONGBYTE)(
  IN  QCOM_SPMI_PROTOCOL  *This,
  IN  UINT32              SlaveId,
  IN  UINT32              Flags,
  IN  UINT32              RegisterOffset,
  IN  UINT32              WriteData,
  IN  UINT32              Mask,
  OUT UINT8               *DataWritten
  );

typedef
EFI_STATUS
(EFIAPI *QCOM_SPMI_COMMAND)(
  IN  QCOM_SPMI_PROTOCOL  *This,
  IN  UINT32              SlaveId,
  IN  UINT32              Flags,
  IN  UINT32              Command
  );

typedef
EFI_STATUS
(EFIAPI *QCOM_SPMI_READLONGDEBUG)(
  IN  QCOM_SPMI_PROTOCOL  *This,
  IN  UINT32              SlaveId,
  IN  UINT32              Flags,
  IN  UINT32              RegisterOffset,
  OUT UINT8               *Buffer,
  IN  UINT32              Length
  );

typedef
EFI_STATUS
(EFIAPI *QCOM_SPMI_WRITELONGDEBUG)(
  IN  QCOM_SPMI_PROTOCOL  *This,
  IN  UINT32              SlaveId,
  IN  UINT32              Flags,
  IN  UINT32              RegisterOffset,
  IN  UINT8               *Buffer,
  IN  UINT32              Length
  );

struct _QCOM_SPMI_PROTOCOL {
  UINT64                            Revision;
  QCOM_SPMI_READ                    Read;
  QCOM_SPMI_WRITE                   Write;
  QCOM_SPMI_READMODIFYWRITELONGBYTE ReadModifyWriteLongByte;
  QCOM_SPMI_COMMAND                 Command;
  QCOM_SPMI_READLONGDEBUG           ReadLongDebug;
  QCOM_SPMI_WRITELONGDEBUG          WriteLongDebug;
};

extern EFI_GUID  gQcomSpmiProtocolGuid;

#endif
