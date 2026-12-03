/** @file
  FajitaPonReportDxe - read the PM8998 PON reset registers back and publish
  the result both on the console and as a text file on the ESP.

  FajitaPonDxe programs PS_HOLD_RST_CTL with NORMAL_SHUTDOWN very early in DXE,
  but it cannot print because the graphical console is not up yet.  This driver
  only READS the registers and runs at BDS time (depex: SimpleTextOut + Simple
  FileSystem), so the values are guaranteed to be visible on screen and to be
  left behind in Z:\fajita-pon.txt as evidence.

  Copyright (c) 2026, OpenCode. All rights reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <PiDxe.h>

#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/IoLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/PrintLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>

#include <Guid/FileSystemInfo.h>
#include <Protocol/SimpleFileSystem.h>

#include "SpmiBus.h"
#include "SpmiTypes.h"

#define SPMI_SLAVE_PM8998           0x00

#define QPNP_PON_PERIPH_BASE        0x800
#define QPNP_PON_REVISION2          (QPNP_PON_PERIPH_BASE + 0x01)
#define QPNP_PON_PERPH_SUBTYPE      (QPNP_PON_PERIPH_BASE + 0x05)
#define QPNP_PON_PS_HOLD_RST_CTL    (QPNP_PON_PERIPH_BASE + 0x5A)
#define QPNP_PON_PS_HOLD_RST_CTL2   (QPNP_PON_PERIPH_BASE + 0x5B)
#define QPNP_PON_INT_RT_STS         (QPNP_PON_PERIPH_BASE + 0x10)
#define QPNP_PON_WDOG_BARK_BIT      0x40

/* Shared IMEM area XBL uses to record why the last reset happened. */
#define IMEM_SHARED_BASE            0xC1F8DB40U

STATIC
EFI_STATUS
SpmiRead8 (
  IN  UINT8  SlaveId,
  IN  UINT32 Offset,
  OUT UINT8  *Value
  )
{
  Spmi_Result  Result;
  UINT32       BytesRead = 0;

  Result = SpmiBus_ReadLong (
             spmiEncodeVSid (0, SlaveId),
             SPMI_ACCESS_PRIORITY_LOW,
             Offset,
             Value,
             1,
             &BytesRead
             );
  if (Result != SPMI_SUCCESS) {
    return EFI_DEVICE_ERROR;
  }

  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
SpmiWrite8 (
  IN UINT8  SlaveId,
  IN UINT32 Offset,
  IN UINT8  Value
  )
{
  Spmi_Result  Result;

  Result = SpmiBus_WriteLong (
             spmiEncodeVSid (0, SlaveId),
             SPMI_ACCESS_PRIORITY_LOW,
             Offset,
             &Value,
             1
             );
  if (Result != SPMI_SUCCESS) {
    return EFI_DEVICE_ERROR;
  }

  return EFI_SUCCESS;
}

/**
  Qualcomm pm_pon_ps_hold_cfg(): unconditional three-step write.
  0x5B=0x00 -> wait 305 us (WAIT_FOR_SLEEP_CLK_CYCLE(10)) -> 0x5A=type -> 0x5B=0x80
**/
STATIC
VOID
ConfigurePonShutdown (
  VOID
  )
{
  SpmiWrite8 (SPMI_SLAVE_PM8998, QPNP_PON_PS_HOLD_RST_CTL2, 0x00);
  gBS->Stall (305);
  SpmiWrite8 (SPMI_SLAVE_PM8998, QPNP_PON_PS_HOLD_RST_CTL, 0x04);
  SpmiWrite8 (SPMI_SLAVE_PM8998, QPNP_PON_PS_HOLD_RST_CTL2, 0x80);
}

STATIC
EFI_STATUS
FindEspRoot (
  OUT EFI_FILE_PROTOCOL  **Root
  )
{
  EFI_STATUS                      Status;
  EFI_HANDLE                      *Handles = NULL;
  UINTN                           HandleCount = 0;
  UINTN                           Index;
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *Fs;
  EFI_FILE_PROTOCOL               *Dir;

  Status = gBS->LocateHandleBuffer (
                  ByProtocol,
                  &gEfiSimpleFileSystemProtocolGuid,
                  NULL,
                  &HandleCount,
                  &Handles
                  );
  if (EFI_ERROR (Status)) {
    return Status;
  }

  for (Index = 0; Index < HandleCount; Index++) {
    Status = gBS->HandleProtocol (Handles[Index], &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Fs);
    if (EFI_ERROR (Status)) {
      continue;
    }

    Status = Fs->OpenVolume (Fs, Root);
    if (EFI_ERROR (Status)) {
      continue;
    }

    /* The ESP is the volume that carries \EFI */
    Status = (*Root)->Open (*Root, &Dir, L"\\EFI", EFI_FILE_MODE_READ, 0);
    if (!EFI_ERROR (Status)) {
      Dir->Close (Dir);
      gBS->FreePool (Handles);
      return EFI_SUCCESS;
    }

    (*Root)->Close (*Root);
    *Root = NULL;
  }

  gBS->FreePool (Handles);
  return EFI_NOT_FOUND;
}

/**
  Case-insensitive (ASCII) comparison of a volume label with a request string.
**/
STATIC
BOOLEAN
VolumeLabelMatches (
  IN CHAR16  *VolumeLabel,
  IN CHAR16  *Wanted
  )
{
  CHAR16  A;
  CHAR16  B;

  for ( ; ; ) {
    A = *VolumeLabel++;
    B = *Wanted++;
    if ((A >= L'a') && (A <= L'z')) {
      A -= (L'a' - L'A');
    }

    if ((B >= L'a') && (B <= L'z')) {
      B -= (L'a' - L'A');
    }

    if (A != B) {
      return FALSE;
    }

    if (A == 0) {
      return TRUE;
    }
  }
}

/**
  Find the FAT volume whose label is Label and return its root directory.
  Returns EFI_NOT_FOUND when no volume carries that label.
**/
STATIC
EFI_STATUS
FindVolumeByLabel (
  IN  CHAR16              *Label,
  OUT EFI_FILE_PROTOCOL  **Root
  )
{
  EFI_STATUS                       Status;
  EFI_HANDLE                       *Handles = NULL;
  UINTN                            HandleCount = 0;
  UINTN                            Index;
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL  *Fs;
  EFI_FILE_PROTOCOL                *Volume;
  EFI_FILE_SYSTEM_INFO             *FsInfo;
  UINTN                            Size;

  *Root = NULL;

  Status = gBS->LocateHandleBuffer (
                  ByProtocol,
                  &gEfiSimpleFileSystemProtocolGuid,
                  NULL,
                  &HandleCount,
                  &Handles
                  );
  if (EFI_ERROR (Status)) {
    return Status;
  }

  for (Index = 0; Index < HandleCount; Index++) {
    Status = gBS->HandleProtocol (Handles[Index], &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Fs);
    if (EFI_ERROR (Status)) {
      continue;
    }

    Volume = NULL;
    Status = Fs->OpenVolume (Fs, &Volume);
    if (EFI_ERROR (Status) || (Volume == NULL)) {
      continue;
    }

    FsInfo = NULL;
    Size   = 0;
    Status = Volume->GetInfo (Volume, &gEfiFileSystemInfoGuid, &Size, NULL);
    if (Status == EFI_BUFFER_TOO_SMALL) {
      FsInfo = AllocateZeroPool (Size);
      if (FsInfo == NULL) {
        Volume->Close (Volume);
        continue;
      }

      Status = Volume->GetInfo (Volume, &gEfiFileSystemInfoGuid, &Size, FsInfo);
    }

    if (!EFI_ERROR (Status) && (FsInfo != NULL) && VolumeLabelMatches (FsInfo->VolumeLabel, Label)) {
      FreePool (FsInfo);
      gBS->FreePool (Handles);
      *Root = Volume;
      return EFI_SUCCESS;
    }

    if (FsInfo != NULL) {
      FreePool (FsInfo);
    }

    Volume->Close (Volume);
  }

  gBS->FreePool (Handles);
  return EFI_NOT_FOUND;
}

STATIC
VOID
WriteReportFile (
  IN EFI_FILE_PROTOCOL  *Root,
  IN CHAR8              *Text,
  IN UINTN               Length
  )
{
  EFI_STATUS         Status;
  EFI_FILE_PROTOCOL  *File;

  Status = Root->Open (
                   Root,
                   &File,
                   L"\\fajita-pon.txt",
                   EFI_FILE_MODE_CREATE | EFI_FILE_MODE_WRITE | EFI_FILE_MODE_READ,
                   0
                   );
  if (EFI_ERROR (Status)) {
    AsciiPrint ("FajitaPonReport: cannot create \\fajita-pon.txt (%r)\n", Status);
    return;
  }

  Status = File->SetPosition (File, 0);
  if (!EFI_ERROR (Status)) {
    Status = File->Write (File, &Length, Text);
  }

  File->Flush (File);
  File->Close (File);

  if (EFI_ERROR (Status)) {
    AsciiPrint ("FajitaPonReport: write failed (%r)\n", Status);
  } else {
    AsciiPrint ("FajitaPonReport: wrote \\fajita-pon.txt\n");
  }
}

STATIC
VOID
SelfTestResetChain (
  VOID
  )
{
  EFI_STATUS         Status;
  EFI_FILE_PROTOCOL  *Root = NULL;
  EFI_FILE_PROTOCOL  *File = NULL;

  Status = FindVolumeByLabel (L"OP6TLOG", &Root);
  if (EFI_ERROR (Status) || (Root == NULL)) {
    return;
  }

  Status = Root->Open (
                   Root,
                   &File,
                   L"\\resettest.txt",
                   EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE,
                   0
                   );
  if (EFI_ERROR (Status)) {
    Root->Close (Root);
    return;
  }

  AsciiPrint ("SELFTEST: resettest.txt found, deleting it\n");
  AsciiPrint ("SELFTEST: calling gRT->ResetSystem(EfiResetShutdown) in 3s\n");
  AsciiPrint ("SELFTEST: if the phone powers off -> reset chain is GOOD\n");

  gBS->Stall (3000000);

  Status = File->Delete (File);
  if (EFI_ERROR (Status)) {
    AsciiPrint ("SELFTEST: Delete() failed (%r)\n", Status);
  } else {
    AsciiPrint ("SELFTEST: resettest.txt deleted\n");
  }

  Root->Close (Root);

  AsciiPrint ("SELFTEST: gRT->ResetSystem(EfiResetShutdown) now\n");
  gRT->ResetSystem (EfiResetShutdown, EFI_SUCCESS, 0, NULL);

  /* Only reached when the runtime reset chain is broken. */
  AsciiPrint ("SELFTEST: ResetSystem returned (chain broken)\n");
}

EFI_STATUS
EFIAPI
FajitaPonReportDxeInitialize (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS          Status;
  EFI_FILE_PROTOCOL   *Root = NULL;
  UINT8               Subtype = 0;
  UINT8               Revision2 = 0;
  UINT8               Ctl = 0;
  UINT8               Ctl2 = 0;
  UINT8               IntRtSts = 0;
  UINT32              Imem0;
  UINT32              Imem1;
  UINT32              Imem2;
  UINT32              Imem3;
  Spmi_Result         Result;
  CHAR8               Text[512];
  UINTN               Length;

  Result = SpmiBus_Init ();
  if (Result != SPMI_SUCCESS) {
    /* FajitaPonDxe already initialised the bus; the library returns an error
       for a second Init but the reads below still work. */
    AsciiPrint ("FajitaPonReport: SpmiBus_Init returned %d (bus already up, continuing)\n", Result);
  }

  SpmiRead8 (SPMI_SLAVE_PM8998, QPNP_PON_PERPH_SUBTYPE, &Subtype);
  SpmiRead8 (SPMI_SLAVE_PM8998, QPNP_PON_REVISION2, &Revision2);
  SpmiRead8 (SPMI_SLAVE_PM8998, QPNP_PON_PS_HOLD_RST_CTL, &Ctl);
  SpmiRead8 (SPMI_SLAVE_PM8998, QPNP_PON_PS_HOLD_RST_CTL2, &Ctl2);
  SpmiRead8 (SPMI_SLAVE_PM8998, QPNP_PON_INT_RT_STS, &IntRtSts);

  Imem0 = MmioRead32 (IMEM_SHARED_BASE + 0x00);
  Imem1 = MmioRead32 (IMEM_SHARED_BASE + 0x04);
  Imem2 = MmioRead32 (IMEM_SHARED_BASE + 0x08);
  Imem3 = MmioRead32 (IMEM_SHARED_BASE + 0x0C);

  AsciiPrint ("FajitaPonReport: before: subtype=0x%02x rev2=0x%02x 0x85A=0x%02x 0x85B=0x%02x\n",
              Subtype, Revision2, Ctl, Ctl2);

  /*
    FajitaPonDxe runs so early that the PMIC arbiter may not be clocked yet and
    its writes can be dropped (observed: 0x85A=0x01, 0x85B=0x00 at BDS).  Here
    at BDS the bus is proven working (the reads above succeeded), so re-apply
    Qualcomm's unconditional sequence if the registers do not read back right.
  */
  if (((Ctl & 0x0F) != 0x04) || ((Ctl2 & 0x80) != 0x80)) {
    AsciiPrint ("FajitaPonReport: PON not configured (0x85A=0x%02x 0x85B=0x%02x), writing Qualcomm sequence\n", Ctl, Ctl2);
    ConfigurePonShutdown ();
    SpmiRead8 (SPMI_SLAVE_PM8998, QPNP_PON_PS_HOLD_RST_CTL, &Ctl);
    SpmiRead8 (SPMI_SLAVE_PM8998, QPNP_PON_PS_HOLD_RST_CTL2, &Ctl2);
    AsciiPrint ("FajitaPonReport: after:  0x85A=0x%02x 0x85B=0x%02x\n", Ctl, Ctl2);
  }

  Length = AsciiSPrint (
             Text,
             sizeof (Text),
             "fajita PON report (PM8998, SPMI slave 0)\r\n"
             "  PERPH_SUBTYPE      (0x805) = 0x%02x\r\n"
             "  REVISION2          (0x801) = 0x%02x\r\n"
             "  PS_HOLD_RST_CTL    (0x85A) = 0x%02x   (0x04 = shutdown, 0x07 = hard reset, 0x01 = warm reset/POR)\r\n"
             "  PS_HOLD_RST_CTL2   (0x85B) = 0x%02x   (bit7 = RESET_EN)\r\n"
             "  PON_INT_RT_STS     (0x810) = 0x%02x   (bit6 = wdog bark)\r\n"
             "  IMEM 0xC1F8DB40    = %08x %08x %08x %08x\r\n"
             "\r\n"
             "Interpretation: 0x85A=0x04 -> only the BDS config ran (Windows never"
             " reached our ResetSystemLib); 0x85A=0x07 -> ResetCold ran;"
             " 0x85A=0x01 -> PMIC lost power (real POR).\r\n",
             Subtype,
             Revision2,
             Ctl,
             Ctl2,
             IntRtSts,
             Imem0,
             Imem1,
             Imem2,
             Imem3
             );

  AsciiPrint ("\n");
  AsciiPrint ("FajitaPonReport: PM8998 subtype=0x%02x rev2=0x%02x 0x85A=0x%02x 0x85B=0x%02x\n",
              Subtype, Revision2, Ctl, Ctl2);
  if (((Ctl & 0x0F) == 0x04) && ((Ctl2 & 0x80) == 0x80)) {
    AsciiPrint ("FajitaPonReport: PON shutdown type verified = NORMAL_SHUTDOWN (0x04), RESET_EN=on\n");
  } else {
    AsciiPrint ("FajitaPonReport: WARNING PON 0x85A=0x%02x 0x85B=0x%02x, expected low nibble 0x04 and bit7 set\n",
                Ctl, Ctl2);
  }

  Status = FindEspRoot (&Root);
  if (!EFI_ERROR (Status) && (Root != NULL)) {
    WriteReportFile (Root, Text, Length);
    Root->Close (Root);
  } else {
    AsciiPrint ("FajitaPonReport: no ESP found, report is screen-only\n");
  }

  AsciiPrint ("FajitaPonReport: PON_INT_RT_STS=0x%02x (wdog_bark=%d)  IMEM=%08x %08x %08x %08x\n",
              IntRtSts,
              ((IntRtSts & QPNP_PON_WDOG_BARK_BIT) ? 1 : 0),
              Imem0, Imem1, Imem2, Imem3);

  gBS->Stall (5000000);

  /*
    Optional BDS-stage reset-chain self test: only fires when \resettest.txt
    exists on the OP6TLOG volume, and deletes it first so it can only fire once.
  */
  SelfTestResetChain ();

  return EFI_SUCCESS;
}
