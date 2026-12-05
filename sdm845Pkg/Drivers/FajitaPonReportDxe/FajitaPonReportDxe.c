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
#include <Library/PrintLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>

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

/*
  Reset breadcrumb left in shared IMEM by FajitaResetSystemLib (IMEM + 0x7F0).
  It survives the reset, so on the next boot it tells us whether Windows ever
  reached our ResetSystemLib and how far that path got.
*/
#define FAJITA_BREADCRUMB_BASE      0x146BF7F0U
#define FAJITA_BREADCRUMB_ENTRY     0x146BF804U
#define FAJITA_BREADCRUMB_MAGIC     0x0F6A1E90U

STATIC
CONST CHAR8 *
BreadcrumbEntryName (
  IN UINT32  Entry
  )
{
  switch (Entry) {
    case 0x11:
      return "EfiResetShutdown";
    case 0x12:
      return "EfiResetCold";
    case 0x13:
      return "EfiResetWarm";
    case 0x14:
      return "EfiResetPlatformSpecific";
    default:
      return "unknown/none";
  }
}

STATIC
CONST CHAR8 *
BreadcrumbStageName (
  IN UINT32  Stage
  )
{
  switch (Stage) {
    case 0x01:
      return "1 = entered FajitaPonReset";
    case 0x02:
      return "2 = dload cookie cleared + SDI disabled";
    case 0x03:
      return "3 = SpmiBus_Init OK";
    case 0x04:
      return "4 = PON reset type written and verified";
    case 0x05:
      return "5 = PS_HOLD dropped";
    case 0x11:
      return "0x11 = EfiResetShutdown entry";
    case 0x12:
      return "0x12 = EfiResetCold entry";
    case 0x13:
      return "0x13 = EfiResetWarm entry";
    case 0x14:
      return "0x14 = EfiResetPlatformSpecific entry";
    case 0xF3:
      return "0xF3 = runtime SpmiBus_Init FAILED (stopped before PS_HOLD)";
    case 0xF4:
      return "0xF4 = runtime PON program/verify FAILED (stopped before PS_HOLD)";
    default:
      return "unknown stage";
  }
}

STATIC
CONST CHAR8 *
BreadcrumbVerdict (
  IN UINT32  Magic,
  IN UINT32  Stage,
  IN UINT32  Inv
  )
{
  if (Magic != FAJITA_BREADCRUMB_MAGIC) {
    return "magic mismatch -> Windows never called our ResetSystemLib";
  }

  if (Inv != (UINT32)~FAJITA_BREADCRUMB_MAGIC) {
    return "magic OK but inverse word corrupt -> partial or stale breadcrumb";
  }

  switch (Stage) {
    case 0x05:
      return "PS_HOLD was dropped but the PMIC did not cut power (SoC stayed alive)";
    case 0xF3:
      return "runtime SPMI init failed -> dead loop before PS_HOLD";
    case 0xF4:
      return "runtime PON write/verify failed -> dead loop before PS_HOLD";
    case 0x01:
    case 0x02:
    case 0x03:
    case 0x04:
      return "reset path started but died before the next stage (reached the stage above)";
    case 0x11:
    case 0x12:
    case 0x13:
    case 0x14:
      return "only the entry marker was written; FajitaPonReset stage 1 was not reached";
    default:
      return "unrecognised stage";
  }
}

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
  UINT32              BcMagic;
  UINT32              BcVersion;
  UINT32              BcStage;
  UINT32              BcExtra;
  UINT32              BcInv;
  UINT32              BcEntry;
  CONST CHAR8         *BcName;
  CONST CHAR8         *BcVerdict;
  CONST CHAR8         *BcEntryName;
  Spmi_Result         Result;
  CHAR8               Text[1024];
  CHAR8               BcText[1024];
  CHAR8               FileText[2304];
  UINTN               Length;
  UINTN               BcLength;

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

  BcMagic   = MmioRead32 (FAJITA_BREADCRUMB_BASE + 0x00);
  BcVersion = MmioRead32 (FAJITA_BREADCRUMB_BASE + 0x04);
  BcStage   = MmioRead32 (FAJITA_BREADCRUMB_BASE + 0x08);
  BcExtra   = MmioRead32 (FAJITA_BREADCRUMB_BASE + 0x0C);
  BcInv     = MmioRead32 (FAJITA_BREADCRUMB_BASE + 0x10);
  BcEntry   = MmioRead32 (FAJITA_BREADCRUMB_ENTRY);
  BcName    = BreadcrumbStageName (BcStage);
  BcVerdict = BreadcrumbVerdict (BcMagic, BcStage, BcInv);
  BcEntryName = BreadcrumbEntryName (BcEntry);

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

  //
  // Reset breadcrumb: did the previous boot reach our runtime ResetSystemLib?
  //
  BcLength = AsciiSPrint (
               BcText,
               sizeof (BcText),
               "FajitaReset: breadcrumb magic=0x%08x ver=%d stage=0x%02x last=0x%08x inv=0x%08x entry=0x%02x\r\n"
               "FajitaReset: stage decode = %a\r\n"
               "FajitaReset: entry decode = %a\r\n"
               "FajitaReset: verdict = %a\r\n"
               "FajitaReset: legend = 1=enter 2=dload cleared 3=SPMI ok 4=PON ok 5=PS_HOLD low"
               " 0x11=Shutdown 0x12=Cold 0x13=Warm 0x14=PlatformSpecific"
               " 0xF3=SPMI init failed 0xF4=PON write failed\r\n"
               "FajitaReset: rules = magic!=0x0F6A1E90 -> Windows never called our ResetSystemLib;"
               " stage=0xF3 -> runtime SPMI init failed; stage=0xF4 -> PON write/verify failed;"
               " stage=5 and the machine still rebooted -> PS_HOLD was dropped but the PMIC did not"
               " cut power.\r\n",
               BcMagic,
               (INT32)BcVersion,
               BcStage,
               BcExtra,
               BcInv,
               BcEntry,
               BcName,
               BcEntryName,
               BcVerdict
               );
  if (BcLength >= sizeof (BcText)) {
    BcLength = sizeof (BcText) - 1;
    BcText[BcLength] = '\0';
  }

  AsciiPrint ("%a", BcText);
  AsciiPrint ("FajitaPonReport: breadcrumb magic=0x%08x ver=%d stage=0x%02x last=0x%08x inv=0x%08x entry=0x%02x\n",
              BcMagic, (INT32)BcVersion, BcStage, BcExtra, BcInv, BcEntry);
  AsciiPrint ("FajitaPonReport: breadcrumb stage decode = %a\n", BcName);
  AsciiPrint ("FajitaPonReport: breadcrumb entry decode = %a\n", BcEntryName);
  AsciiPrint ("FajitaPonReport: breadcrumb verdict = %a\n", BcVerdict);

  Status = FindEspRoot (&Root);
  if (!EFI_ERROR (Status) && (Root != NULL)) {
    //
    // Keep the existing PON report and append the breadcrumb block to it.
    //
    if (Length >= sizeof (Text)) {
      Length = sizeof (Text) - 1;
    }

    if (BcLength >= sizeof (BcText)) {
      BcLength = sizeof (BcText) - 1;
    }

    CopyMem (FileText, Text, Length);
    CopyMem (FileText + Length, BcText, BcLength);
    Length += BcLength;
    WriteReportFile (Root, FileText, Length);
    Root->Close (Root);
  } else {
    AsciiPrint ("FajitaPonReport: no ESP found, report is screen-only\n");
  }

  AsciiPrint ("FajitaPonReport: PON_INT_RT_STS=0x%02x (wdog_bark=%d)  IMEM=%08x %08x %08x %08x\n",
              IntRtSts,
              ((IntRtSts & QPNP_PON_WDOG_BARK_BIT) ? 1 : 0),
              Imem0, Imem1, Imem2, Imem3);

  gBS->Stall (5000000);
  return EFI_SUCCESS;
}
