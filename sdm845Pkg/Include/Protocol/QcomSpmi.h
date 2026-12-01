#ifndef __QCOM_SPMI_PROTOCOL_H__
#define __QCOM_SPMI_PROTOCOL_H__

//
// Qualcomm SPMI protocol, as installed by the prebuilt SPMI DXE binary
// (sdm845Pkg/Binary/845/SPMI/SPMI.efi).
//
// Recovered from PmicDxe.efi:
//   gBS->LocateProtocol (&gQcomSpmiProtocolGuid, NULL, &Spmi);
//   Spmi->Read  (Spmi, SlaveId, 0, Offset, Buffer, Length, &LengthRead);
//   Spmi->Write (Spmi, SlaveId, 0, Offset, Buffer, Length);
//
// SlaveId is the packed SPMI address byte (bus << 4 | USID), so 0x00 is
// PM8998 (USID 0) and 0x02 is PMI8998 (USID 2) on the single SDM845 SPMI bus.
// Offset is the flat 16-bit register offset inside that slave's peripheral
// space, e.g. 0x85A for PM8998 PON PS_HOLD_RST_CTL (PON base 0x800 + 0x5A).
//

#define QCOM_SPMI_PROTOCOL_GUID                                       \
  {                                                                   \
    0xfa5f306b, 0xf47d, 0x4ac4,                                       \
    {                                                                 \
      0xa4, 0x7d, 0x88, 0x2f, 0x82, 0x04, 0xec, 0x30                  \
    }                                                                 \
  }

#define QCOM_SPMI_REVISION  0x00010000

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
  IN QCOM_SPMI_PROTOCOL  *This,
  IN UINT32              SlaveId,
  IN UINT32              Flags,
  IN UINT32              RegisterOffset,
  IN UINT8               *Buffer,
  IN UINT32              Length
  );

//
// Only the first three members are used here.  The prebuilt driver exposes
// three more entries after Write; they are not needed by this module.
//
struct _QCOM_SPMI_PROTOCOL {
  UINT32           Revision;
  QCOM_SPMI_READ   Read;
  QCOM_SPMI_WRITE  Write;
};

extern EFI_GUID  gQcomSpmiProtocolGuid;

#endif
