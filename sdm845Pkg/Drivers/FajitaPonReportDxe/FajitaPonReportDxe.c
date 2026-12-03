/** @file
  FajitaPonReportDxe - read the PM8998 PON reset registers back and publish
  the result on the console and in text files on the OP6TLOG partition.

  This driver runs at BDS time (depex: SimpleTextOut + SimpleFileSystem), after
  the SPMI bus is known to work.  It does five things:

    - reads 0x805/0x801/0x85A/0x85B/0x810/0x818 and prints them
    - if the PMIC does not already hold NORMAL_SHUTDOWN/RESET_EN, writes
      Qualcomm's sequence once (FajitaPonDxe used to do this in early DXE, but
      its writes were dropped before the arbiter was clocked)
    - re-applies the PON watchdog (bark/bite/reset type) through Qualcomm's
      pm_pon_wdog_cfg() and reads 0x854/0x855/0x856/0x857 back
    - reads TCSR_BOOT_MISC_DETECT (the dload cookie) so the state of
      ClearDLOADCookie() is visible in the report
    - reads the 32-byte RESET EVIDENCE block that FajitaResetSystemLib wrote
      into shared IMEM (0x146BF000 + 0x7F0) just before the previous reset,
      reports it and bumps its boot_seq counter (see FajitaResetEvidence.h)

  Evidence files (all three in the root of the OP6TLOG partition):

    \fajita-log.txt    append-only history, one "===== boot_seq=N ... ====="
                       block per boot (PON + RESET + CHARGER + target)
    \fajita-pon.txt    live PON report for this boot (overwritten)
    \fajita-reset.txt  the RESET EVIDENCE block alone (overwritten)

  OP6TLOG is the single primary target: identified by VolumeLabel through
  SimpleFileSystem + EFI_FILE_SYSTEM_INFO, never by partition number.  The ESP
  is only a fallback when no OP6TLOG volume exists, and copies that older
  builds left on the ESP are deliberately not updated any more.

  Nothing here can block the boot: every file operation is best-effort and the
  only failures reported are one-line console messages.

  Copyright (c) 2026, OpenCode. All rights reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <PiDxe.h>

#include <Guid/FileInfo.h>
#include <Guid/FileSystemInfo.h>

#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/IoLib.h>
#include <Library/PcdLib.h>
#include <Library/PrintLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>

#include <Protocol/QcomSpmi.h>
#include <Protocol/SimpleFileSystem.h>

#include <FajitaPlatformConfig.h>
#include <FajitaResetEvidence.h>
#include <Library/FajitaRuntimeMarkLib.h>

#include "FajitaPmicPon.h"
#include "SpmiBus.h"
#include "SpmiTypes.h"

/* FAT32 partition all evidence goes to; the ESP is only a fallback. */
#define FAJITA_LOG_VOLUME_LABEL  L"OP6TLOG"

#define FAJITA_EVIDENCE_PON_FILE    L"\\fajita-pon.txt"
#define FAJITA_EVIDENCE_RESET_FILE  L"\\fajita-reset.txt"
#define FAJITA_EVIDENCE_LOG_FILE    L"\\fajita-log.txt"

/*
  Upper bound for the read-modify-write append fallback and for the log file
  itself: 256 KB is far more than a few thousand boots of text, and keeps the
  buffer allocation bounded on a 6 MB firmware.
*/
#define FAJITA_LOG_MAX_REWRITE  (256U * 1024U)

STATIC
EFI_STATUS
FajitaSetFileSize (
  IN EFI_FILE_PROTOCOL  *File,
  IN UINT64              Size
  );

#define SPMI_SLAVE_PM8998           0x00

#define QPNP_PON_PERIPH_BASE        0x800
#define QPNP_PON_REVISION2          (QPNP_PON_PERIPH_BASE + 0x01)
#define QPNP_PON_PERPH_SUBTYPE      (QPNP_PON_PERIPH_BASE + 0x05)
#define QPNP_PON_PS_HOLD_RST_CTL    (QPNP_PON_PERIPH_BASE + 0x5A)
#define QPNP_PON_PS_HOLD_RST_CTL2   (QPNP_PON_PERIPH_BASE + 0x5B)
#define QPNP_PON_INT_RT_STS         (QPNP_PON_PERIPH_BASE + 0x10)
/* Latched status keeps the bark after the condition goes away; RT_STS is level. */
#define QPNP_PON_LATCHED_STS        (QPNP_PON_PERIPH_BASE + 0x18)
#define QPNP_PON_WDOG_BARK_BIT      0x40

/* PON PMIC watchdog: bark S1 / bite S2 (seconds), reset type, RESET_EN. */
#define QPNP_PON_WDOG_S1_TIMER      (QPNP_PON_PERIPH_BASE + 0x54)
#define QPNP_PON_WDOG_S2_TIMER      (QPNP_PON_PERIPH_BASE + 0x55)
#define QPNP_PON_WDOG_S2_CTL        (QPNP_PON_PERIPH_BASE + 0x56)
#define QPNP_PON_WDOG_S2_CTL2       (QPNP_PON_PERIPH_BASE + 0x57)

/*
  Shared IMEM area XBL uses to record why the last reset happened.
  Base is IMEM (uefiplat-fajita.cfg SharedIMEMBaseAddr); 0xC1F8DB40 is the
  magic value stored at +0x00, not an address (boot_shared_imem_cookie.h).
*/
#define IMEM_SHARED_BASE            FAJITA_SHARED_IMEM_BASE
#define IMEM_SHARED_MAGIC           0xC1F8DB40U
#define IMEM_OFF_MAGIC              0x00U   /* shared_imem_magic   */
#define IMEM_OFF_VERSION            0x04U   /* shared_imem_version, expect 2 */
#define IMEM_OFF_ABNORMAL_RESET     0x24U   /* 1 = XBL saw a PMIC warm reset */
#define IMEM_OFF_RESET_STATUS       0x28U   /* AOSS_CC_RESET_STATUS snapshot */
#define IMEM_OFF_SBL1_ERROR         0x48U   /* != 0 = XBL took an error path */

/*
  TCSR_BOOT_MISC_DETECT: uefiplat-fajita.cfg DloadCookieAddr (0x01FD3000).
  bit4 = dload mode, bit5 = minidump/EDL collect.  ClearDLOADCookie() writes 0
  here at reset time, so this is the evidence that the cookie really got
  cleared (it used to be printed from ResetSystemLib with DEBUG(), which is
  compiled out in RELEASE and cannot print after ExitBootServices).
*/
#define TCSR_BOOT_MISC_DETECT       FAJITA_DLOAD_COOKIE_ADDR
#define TCSR_DLOAD_MODE_BIT         0x10U
#define TCSR_MINIDUMP_BIT           0x20U

/*
  Set when FajitaSpmiDxe (or, on an older FV, the prebuilt SPMI.efi) already
  initialised the PMIC arbiter and installed gQcomSpmiProtocolGuid.  In that
  case all transactions go through the protocol: this image also links
  FajitaSpmiLib, but that is a second copy of the library with its own
  uninitialised state, so SpmiBus_Init() must not be called here any more.
*/
STATIC QCOM_SPMI_PROTOCOL  *mSpmiProtocol = NULL;

STATIC
EFI_STATUS
SpmiRead8 (
  IN  UINT8   SlaveId,
  IN  UINT32  Offset,
  OUT UINT8   *Value
  )
{
  Spmi_Result  Result;
  UINT32       BytesRead = 0;

  if (mSpmiProtocol != NULL) {
    return mSpmiProtocol->Read (
                            mSpmiProtocol,
                            spmiEncodeVSid (0, SlaveId),
                            0,
                            Offset,
                            Value,
                            1,
                            &BytesRead
                            );
  }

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
  IN UINT8   SlaveId,
  IN UINT32  Offset,
  IN UINT8   Value
  )
{
  Spmi_Result  Result;

  if (mSpmiProtocol != NULL) {
    return mSpmiProtocol->Write (
                            mSpmiProtocol,
                            spmiEncodeVSid (0, SlaveId),
                            0,
                            Offset,
                            &Value,
                            1
                            );
  }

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
  IN CONST CHAR16       *Name,
  IN CHAR8              *Text,
  IN UINTN               Length
  )
{
  EFI_STATUS         Status;
  EFI_FILE_PROTOCOL  *File;

  Status = Root->Open (
                   Root,
                   &File,
                   (CHAR16 *)Name,
                   EFI_FILE_MODE_CREATE | EFI_FILE_MODE_WRITE | EFI_FILE_MODE_READ,
                   0
                   );
  if (EFI_ERROR (Status)) {
    AsciiPrint ("FajitaPonReport: cannot create %s (%r)\n", Name, Status);
    return;
  }

  Status = File->SetPosition (File, 0);
  if (!EFI_ERROR (Status)) {
    Status = File->Write (File, &Length, Text);
  }

  if (!EFI_ERROR (Status)) {
    //
    // Writing from offset 0 does not shrink an existing file, and the report
    // length changes between boots (a 10-line evidence block vs a 4-line "no
    // block" one), so cut the stale tail off.
    //
    FajitaSetFileSize (File, (UINT64)Length);
  }

  File->Flush (File);
  File->Close (File);

  if (EFI_ERROR (Status)) {
    AsciiPrint ("FajitaPonReport: write %s failed (%r)\n", Name, Status);
  } else {
    AsciiPrint ("FajitaPonReport: wrote %s\n", Name);
  }
}

STATIC
EFI_STATUS
FajitaGetFileSize (
  IN  EFI_FILE_PROTOCOL  *File,
  OUT UINT64             *Size
  )
{
  EFI_STATUS     Status;
  UINTN          InfoSize = 0;
  EFI_FILE_INFO  *Info = NULL;

  *Size  = 0;
  Status = File->GetInfo (File, &gEfiFileInfoGuid, &InfoSize, NULL);
  if (Status != EFI_BUFFER_TOO_SMALL) {
    return Status;
  }

  Status = gBS->AllocatePool (EfiBootServicesData, InfoSize, (VOID **)&Info);
  if (EFI_ERROR (Status) || (Info == NULL)) {
    return EFI_OUT_OF_RESOURCES;
  }

  Status = File->GetInfo (File, &gEfiFileInfoGuid, &InfoSize, Info);
  if (!EFI_ERROR (Status)) {
    *Size = Info->FileSize;
  }

  gBS->FreePool (Info);
  return Status;
}

STATIC
EFI_STATUS
FajitaSetFileSize (
  IN EFI_FILE_PROTOCOL  *File,
  IN UINT64              Size
  )
{
  EFI_STATUS     Status;
  UINTN          InfoSize = 0;
  EFI_FILE_INFO  *Info = NULL;

  Status = File->GetInfo (File, &gEfiFileInfoGuid, &InfoSize, NULL);
  if (Status != EFI_BUFFER_TOO_SMALL) {
    return Status;
  }

  Status = gBS->AllocatePool (EfiBootServicesData, InfoSize, (VOID **)&Info);
  if (EFI_ERROR (Status) || (Info == NULL)) {
    return EFI_OUT_OF_RESOURCES;
  }

  Status = File->GetInfo (File, &gEfiFileInfoGuid, &InfoSize, Info);
  if (!EFI_ERROR (Status)) {
    Info->FileSize = Size;
    Status         = File->SetInfo (File, &gEfiFileInfoGuid, InfoSize, Info);
  }

  gBS->FreePool (Info);
  return Status;
}

/**
  Append Text to Name on Root, creating the file when it does not exist yet.

  Two paths, in this order:

    1. SetPosition(0xFFFFFFFFFFFFFFFF), the UEFI spelling of "seek to the end
       of the file": a real append without reading the old content.  A driver
       that does not implement it leaves the position at 0, which would
       silently overwrite the log, so the result is verified with
       GetPosition() against the size from GetInfo().
    2. If that check fails: read the whole file (bounded by
       FAJITA_LOG_MAX_REWRITE), concatenate our text in memory, rewrite it from
       offset 0 and shrink the file with SetInfo() so no stale tail is left.

  A file larger than FAJITA_LOG_MAX_REWRITE is rotated: the new block replaces
  the old content.

  Best effort; the caller only prints.  Returns the first failure.
**/
STATIC
EFI_STATUS
FajitaAppendFile (
  IN EFI_FILE_PROTOCOL  *Root,
  IN CONST CHAR16       *Name,
  IN CHAR8              *Text,
  IN UINTN               Length
  )
{
  EFI_STATUS         Status;
  EFI_FILE_PROTOCOL  *File;
  UINT64             FileSize;
  UINT64             Position;
  UINTN              ReadSize;
  UINTN              OldSize;
  UINTN              AllSize;
  UINTN              WriteSize;
  CHAR8              *Old;
  CHAR8              *All;

  //
  // Existing file?  READ|WRITE only: no CREATE, so a missing file lands in the
  // create path below instead of being created empty here.
  //
  Status = Root->Open (
                   Root,
                   &File,
                   (CHAR16 *)Name,
                   EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE,
                   0
                   );
  if (EFI_ERROR (Status)) {
    Status = Root->Open (
                     Root,
                     &File,
                     (CHAR16 *)Name,
                     EFI_FILE_MODE_CREATE | EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE,
                     0
                     );
    if (EFI_ERROR (Status)) {
      AsciiPrint ("FajitaPonReport: cannot create %s (%r)\n", Name, Status);
      return Status;
    }

    Status = File->Write (File, &Length, Text);
    File->Flush (File);
    File->Close (File);
    AsciiPrint ("FajitaPonReport: %s created (%u bytes)\n", Name, (UINT32)Length);
    return Status;
  }

  Status = FajitaGetFileSize (File, &FileSize);
  if (EFI_ERROR (Status)) {
    File->Close (File);
    AsciiPrint ("FajitaPonReport: %s: GetInfo failed (%r), not appended\n", Name, Status);
    return Status;
  }

  //
  // Path 1: seek to end of file, then verify it really is the end.
  //
  Position = 0;
  Status   = File->SetPosition (File, 0xFFFFFFFFFFFFFFFFULL);
  if (!EFI_ERROR (Status)) {
    Status = File->GetPosition (File, &Position);
  }

  if (!EFI_ERROR (Status) && (Position == FileSize)) {
    Status = File->Write (File, &Length, Text);
    File->Flush (File);
    File->Close (File);
    AsciiPrint ("FajitaPonReport: %s appended at %u (set-position-to-end)\n",
                Name, (UINT32)FileSize);
    return Status;
  }

  //
  // Path 2: read + rewrite.  Bounded; a bigger log is rotated instead.
  //
  Old      = NULL;
  OldSize  = 0;
  if ((FileSize > 0) && (FileSize <= FAJITA_LOG_MAX_REWRITE)) {
    Status = gBS->AllocatePool (EfiBootServicesData, (UINTN)FileSize, (VOID **)&Old);
    if (!EFI_ERROR (Status) && (Old != NULL)) {
      ReadSize = (UINTN)FileSize;
      Status   = File->SetPosition (File, 0);
      if (!EFI_ERROR (Status)) {
        Status = File->Read (File, &ReadSize, Old);
      }

      if (!EFI_ERROR (Status)) {
        OldSize = ReadSize;
      }
    } else {
      Status = EFI_OUT_OF_RESOURCES;
    }
  } else if (FileSize > FAJITA_LOG_MAX_REWRITE) {
    AsciiPrint ("FajitaPonReport: %s is %u bytes, rotated\n", Name, (UINT32)FileSize);
  }

  AllSize = OldSize + Length;
  All     = NULL;
  Status  = gBS->AllocatePool (EfiBootServicesData, AllSize, (VOID **)&All);
  if (EFI_ERROR (Status) || (All == NULL)) {
    if (Old != NULL) {
      gBS->FreePool (Old);
    }

    File->Close (File);
    AsciiPrint ("FajitaPonReport: %s: no memory for %u bytes, not appended\n",
                Name, (UINT32)AllSize);
    return EFI_OUT_OF_RESOURCES;
  }

  if (OldSize != 0) {
    CopyMem (All, Old, OldSize);
    gBS->FreePool (Old);
  }

  CopyMem (All + OldSize, Text, Length);

  Status = File->SetPosition (File, 0);
  if (!EFI_ERROR (Status)) {
    WriteSize = AllSize;
    Status    = File->Write (File, &WriteSize, All);
  }

  if (!EFI_ERROR (Status)) {
    FajitaSetFileSize (File, (UINT64)AllSize);
  }

  File->Flush (File);
  File->Close (File);
  gBS->FreePool (All);

  AsciiPrint ("FajitaPonReport: %s appended at %u (read+rewrite)\n",
              Name, (UINT32)OldSize);
  return Status;
}

/**
  "YYYY-MM-DD HH:MM:SS" from the RTC, or "no-rtc" when the real time clock is
  not set yet (VirtualRealTimeClockLib reports year 0 until an OS sets it).
**/
STATIC
VOID
FajitaTimeText (
  OUT CHAR8  *Buffer,
  IN  UINTN   BufferSize
  )
{
  EFI_STATUS  Status;
  EFI_TIME    Time;

  ZeroMem (&Time, sizeof (Time));
  Status = gST->RuntimeServices->GetTime (&Time, NULL);
  if (EFI_ERROR (Status) ||
      (Time.Year < 2000) ||
      (Time.Month < 1) || (Time.Month > 12) ||
      (Time.Day < 1) || (Time.Day > 31))
  {
    AsciiSPrint (Buffer, BufferSize, "no-rtc");
    return;
  }

  AsciiSPrint (
    Buffer,
    BufferSize,
    "%04u-%02u-%02u %02u:%02u:%02u",
    Time.Year,
    Time.Month,
    Time.Day,
    Time.Hour,
    Time.Minute,
    Time.Second
    );
}

/**
  One line of charger/battery state for the log.

  This image has no ChargerEx / Adc / Tsens protocol: the charger port lives on
  the qcom-charger branch (sdm845Pkg/QualcommPort/ChargerPortPkg) and is not
  linked here.  When that package is part of the build, locate it here and
  format battery-present / voltage / temperature / charge state; until then the
  line says so instead of guessing (reading the PMIC VADC by hand would mean
  touching PMIC state, which this evidence chain must not do).
**/
STATIC
VOID
FajitaChargerText (
  OUT CHAR8  *Buffer,
  IN  UINTN   BufferSize
  )
{
  AsciiSPrint (Buffer, BufferSize, "N/A (no ChargerEx/Adc/Tsens protocol in this image)");
}

/**
  Case-insensitive CHAR16 compare (only ASCII letters are folded; volume labels
  are ASCII on FAT32).
**/STATIC
BOOLEAN
FajitaLabelEquals (
  IN CONST CHAR16  *Left,
  IN CONST CHAR16  *Right
  )
{
  CHAR16  A;
  CHAR16  B;

  for ( ; ; ) {
    A = *Left++;
    B = *Right++;

    if ((A >= L'a') && (A <= L'z')) {
      A = (CHAR16)(A - (L'a' - L'A'));
    }

    if ((B >= L'a') && (B <= L'z')) {
      B = (CHAR16)(B - (L'a' - L'A'));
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
  Does this volume carry the given FAT32 label?

  Reads EFI_FILE_SYSTEM_INFO.VolumeLabel through GetInfo(); a volume that does
  not answer gEfiFileSystemInfoGuid (e.g. FAT, where the label is not
  reported) simply does not match.
**/
STATIC
BOOLEAN
VolumeLabelIs (
  IN EFI_FILE_PROTOCOL  *Root,
  IN CONST CHAR16       *ExpectedLabel
  )
{
  EFI_STATUS             Status;
  UINTN                  Size = 0;
  EFI_FILE_SYSTEM_INFO   *Info;
  BOOLEAN                Match;

  Status = Root->GetInfo (Root, &gEfiFileSystemInfoGuid, &Size, NULL);
  if (Status != EFI_BUFFER_TOO_SMALL) {
    return FALSE;
  }

  Info = NULL;
  Status = gBS->AllocatePool (EfiBootServicesData, Size, (VOID **)&Info);
  if (EFI_ERROR (Status) || (Info == NULL)) {
    return FALSE;
  }

  Status = Root->GetInfo (Root, &gEfiFileSystemInfoGuid, &Size, Info);
  if (EFI_ERROR (Status)) {
    gBS->FreePool (Info);
    return FALSE;
  }

  Match = FajitaLabelEquals (Info->VolumeLabel, ExpectedLabel);
  gBS->FreePool (Info);
  return Match;
}

/**
  Find the root of the volume labelled OP6TLOG.  Returns EFI_NOT_FOUND (never
  an error the caller has to act on) when the partition does not exist.
**/
STATIC
EFI_STATUS
FindVolumeByLabel (
  IN  CONST CHAR16       *Label,
  OUT EFI_FILE_PROTOCOL  **Root
  )
{
  EFI_STATUS                       Status;
  EFI_HANDLE                       *Handles = NULL;
  UINTN                            HandleCount = 0;
  UINTN                            Index;
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL  *Fs;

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

    Status = Fs->OpenVolume (Fs, Root);
    if (EFI_ERROR (Status)) {
      *Root = NULL;
      continue;
    }

    if (VolumeLabelIs (*Root, Label)) {
      gBS->FreePool (Handles);
      return EFI_SUCCESS;
    }

    (*Root)->Close (*Root);
    *Root = NULL;
  }

  gBS->FreePool (Handles);
  return EFI_NOT_FOUND;
}

EFI_STATUS
EFIAPI
FajitaPonReportDxeInitialize (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS          Status;
  EFI_FILE_PROTOCOL   *LogRoot = NULL;
  UINT8               Subtype = 0;
  UINT8               Revision2 = 0;
  UINT8               Ctl = 0;
  UINT8               Ctl2 = 0;
  UINT8               IntRtSts = 0;
  UINT8               LatchedSts = 0;
  UINT8               WdogS1 = 0;
  UINT8               WdogS2 = 0;
  UINT8               WdogCtl = 0;
  UINT8               WdogCtl2 = 0;
  UINT32              ImemMagic;
  UINT32              ImemVersion;
  UINT32              ImemAbnormal;
  UINT32              ImemResetStatus;
  UINT32              ImemSbl1Error;
  UINT32              TcsrBootMisc;
  UINT32              EvidenceMagic = 0;
  UINT32              EvidenceMagicInv = 0;
  UINT32              EvidenceVersion = 0;
  UINT32              PrevResetType = 0;
  UINT32              PrevTcsr = 0;
  UINT32              PrevPonCtl = 0;
  UINT32              PrevPonCtl2 = 0;
  UINT32              PrevBootSeq = 0;
  UINT32              BootSeq = 0;
  BOOLEAN             EvidenceValid;
  Spmi_Result         Result;
  Spmi_Result         SpmiStatus;
  BOOLEAN             PonSpmiReady;
  UINTN               ReasonsLength;
  CHAR8               Reasons[1024];
  CHAR8               Evidence[1024];
  UINTN               EvidenceLength;
  CHAR8               Conclusion[320];
  CHAR8               Text[4096];
  UINTN               Length;
  CHAR8               Log[2048];
  UINTN               LogLength;
  CHAR8               TimeText[40];
  CHAR8               ChargerText[160];
  CHAR16              *BuildString;
  CONST CHAR8         *TargetName;

  Status = gBS->LocateProtocol (&gQcomSpmiProtocolGuid, NULL, (VOID **)&mSpmiProtocol);
  if (!EFI_ERROR (Status) && (mSpmiProtocol != NULL)) {
    /* FajitaSpmiDxe brought the bus up at DXE APRIORI time; use its protocol
       instead of re-initialising the library copy linked into this image. */
    AsciiPrint ("FajitaPonReport: using gQcomSpmiProtocolGuid (FajitaSpmiDxe already initialised the bus)\n");
  } else {
    mSpmiProtocol = NULL;
    Result = SpmiBus_Init ();
    if (Result != SPMI_SUCCESS) {
      /* Kept for compatibility with an FV that has no FajitaSpmiDxe. */
      AsciiPrint ("FajitaPonReport: no SPMI protocol (%r), SpmiBus_Init returned %d (bus already up, continuing)\n", Status, Result);
    }
  }

  /*
    FajitaPmicPonLib is a BASE library with its own copy of FajitaSpmiLib
    (pm_comm_spmi_lite.c -> SpmiBus_*).  That copy needs spmiDrv.pSpmiInfo
    before pm_comm_* can be used, and SpmiBus_ReadLong() dereferences it
    unconditionally.  The bus itself is already up (FajitaSpmiDxe or the call
    above), so a second SpmiBus_Init() is just a cache update here.
  */
  SpmiStatus   = SpmiBus_Init ();
  PonSpmiReady = (SpmiStatus == SPMI_SUCCESS);
  if (!PonSpmiReady) {
    AsciiPrint ("FajitaPonReport: SpmiBus_Init for FajitaPmicPonLib returned %d, PON watchdog/reason dump skipped\n", SpmiStatus);
  }

  SpmiRead8 (SPMI_SLAVE_PM8998, QPNP_PON_PERPH_SUBTYPE, &Subtype);
  SpmiRead8 (SPMI_SLAVE_PM8998, QPNP_PON_REVISION2, &Revision2);
  SpmiRead8 (SPMI_SLAVE_PM8998, QPNP_PON_PS_HOLD_RST_CTL, &Ctl);
  SpmiRead8 (SPMI_SLAVE_PM8998, QPNP_PON_PS_HOLD_RST_CTL2, &Ctl2);
  SpmiRead8 (SPMI_SLAVE_PM8998, QPNP_PON_INT_RT_STS, &IntRtSts);
  SpmiRead8 (SPMI_SLAVE_PM8998, QPNP_PON_LATCHED_STS, &LatchedSts);

  ImemMagic       = MmioRead32 (IMEM_SHARED_BASE + IMEM_OFF_MAGIC);
  ImemVersion     = MmioRead32 (IMEM_SHARED_BASE + IMEM_OFF_VERSION);
  ImemAbnormal    = MmioRead32 (IMEM_SHARED_BASE + IMEM_OFF_ABNORMAL_RESET);
  ImemResetStatus = MmioRead32 (IMEM_SHARED_BASE + IMEM_OFF_RESET_STATUS);
  ImemSbl1Error   = MmioRead32 (IMEM_SHARED_BASE + IMEM_OFF_SBL1_ERROR);
  TcsrBootMisc    = MmioRead32 (TCSR_BOOT_MISC_DETECT);

  AsciiPrint ("FajitaPonReport: TCSR_BOOT_MISC(0x01FD3000) = 0x%08x (bit4 dload=%d bit5 minidump=%d)\n",
              TcsrBootMisc,
              ((TcsrBootMisc & TCSR_DLOAD_MODE_BIT) ? 1 : 0),
              ((TcsrBootMisc & TCSR_MINIDUMP_BIT) ? 1 : 0));

  /*
    RESET EVIDENCE: the 32-byte block FajitaResetSystemLib wrote into shared
    IMEM right before it touched the PMIC (FajitaResetEvidence.h).  The PMIC
    registers the reset path programmed are gone by the time we run -- PON 0x85A
    already holds the *next* reset type -- so shared IMEM, which survives a
    warm/hard reset, is the only record of what the reset actually did.

    boot_seq is a plain counter in the same block: this driver is its only
    writer, and the reset path only preserves it.
  */
  EvidenceMagic    = MmioRead32 (FAJITA_RESET_EVIDENCE_ADDRESS + FAJITA_RESET_EVIDENCE_OFF_MAGIC);
  EvidenceMagicInv = MmioRead32 (FAJITA_RESET_EVIDENCE_ADDRESS + FAJITA_RESET_EVIDENCE_OFF_MAGIC_INV);
  EvidenceValid    = (BOOLEAN)((EvidenceMagic == FAJITA_RESET_EVIDENCE_MAGIC) &&
                               (EvidenceMagicInv == ~(UINT32)FAJITA_RESET_EVIDENCE_MAGIC));

  if (EvidenceValid) {
    EvidenceVersion = MmioRead32 (FAJITA_RESET_EVIDENCE_ADDRESS + FAJITA_RESET_EVIDENCE_OFF_VERSION);
    PrevResetType   = MmioRead32 (FAJITA_RESET_EVIDENCE_ADDRESS + FAJITA_RESET_EVIDENCE_OFF_RESET_TYPE);
    PrevTcsr        = MmioRead32 (FAJITA_RESET_EVIDENCE_ADDRESS + FAJITA_RESET_EVIDENCE_OFF_TCSR);
    PrevPonCtl      = MmioRead32 (FAJITA_RESET_EVIDENCE_ADDRESS + FAJITA_RESET_EVIDENCE_OFF_PON_CTL);
    PrevPonCtl2     = MmioRead32 (FAJITA_RESET_EVIDENCE_ADDRESS + FAJITA_RESET_EVIDENCE_OFF_PON_CTL2);
    PrevBootSeq     = MmioRead32 (FAJITA_RESET_EVIDENCE_ADDRESS + FAJITA_RESET_EVIDENCE_OFF_BOOT_SEQ);
    BootSeq         = PrevBootSeq + 1;
  } else {
    /* Nothing usable: first boot after flashing, or a real power cycle. */
    EvidenceVersion = 0;
    PrevResetType   = 0;
    PrevTcsr        = 0;
    PrevPonCtl      = 0;
    PrevPonCtl2     = 0;
    PrevBootSeq     = 0;
    BootSeq         = 1;
  }

  MmioWrite32 (FAJITA_RESET_EVIDENCE_ADDRESS + FAJITA_RESET_EVIDENCE_OFF_BOOT_SEQ, BootSeq);
  AsciiPrint ("FajitaPonReport: RESET EVIDENCE @0x%08x valid=%d magic=0x%08x boot_seq=%u prev_type=%u(%a) TCSR=0x%08x 0x85A=0x%02x 0x85B=0x%02x\n",
              FAJITA_RESET_EVIDENCE_ADDRESS,
              (EvidenceValid ? 1 : 0),
              EvidenceMagic,
              BootSeq,
              PrevResetType,
              FajitaResetTypeName (PrevResetType),
              PrevTcsr,
              PrevPonCtl,
              PrevPonCtl2);

  /*
    The PS_HOLD page has to be EFI_MEMORY_RUNTIME before ExitBootServices(); the
    library constructor in ResetSystemRuntimeDxe already did it, this call only
    proves it (and is a no-op if so).
  */
  Status = FajitaMarkPSHoldRuntime ();
  AsciiPrint ("FajitaPonReport: PS_HOLD EFI_MEMORY_RUNTIME mark = %r\n", Status);

  AsciiPrint ("FajitaPonReport: before: subtype=0x%02x rev2=0x%02x 0x85A=0x%02x 0x85B=0x%02x\n",
              Subtype, Revision2, Ctl, Ctl2);

  /*
    FajitaPonDxe is gone; it used to run the PmicLib sequence in early DXE and
    its writes could be dropped (observed 0x85A=0x01 0x85B=0x00 at BDS).  The
    cold-boot PON configuration now happens here, at BDS, where the SPMI reads
    above prove the bus works: re-apply Qualcomm's unconditional sequence
    (0x85B=0x00 -> 0x85A=NORMAL_SHUTDOWN -> 0x85B=0x80) unless the PMIC already
    holds it.  The reset path writes the type again right before dropping
    PS_HOLD, so this is only the "PON is sane after a cold boot" step.
  */
  if (((Ctl & 0x0F) != 0x04) || ((Ctl2 & 0x80) != 0x80)) {
    AsciiPrint ("FajitaPonReport: PON not configured (0x85A=0x%02x 0x85B=0x%02x), writing Qualcomm sequence\n", Ctl, Ctl2);
    ConfigurePonShutdown ();
    SpmiRead8 (SPMI_SLAVE_PM8998, QPNP_PON_PS_HOLD_RST_CTL, &Ctl);
    SpmiRead8 (SPMI_SLAVE_PM8998, QPNP_PON_PS_HOLD_RST_CTL2, &Ctl2);
    AsciiPrint ("FajitaPonReport: after:  0x85A=0x%02x 0x85B=0x%02x\n", Ctl, Ctl2);
  }

  /*
    PON watchdog (bark S1 / bite S2 / reset type): re-applied once through
    Qualcomm's pm_pon_wdog_cfg() with the values already programmed in the
    PMIC (0x854/0x855/0x856); pm_pon_wdog_cfg() keeps the existing reset-enable
    state, so this cannot arm a watchdog that was off.  A failure here is
    reported but never blocks the boot or the report.
  */
  if (PonSpmiReady) {
    Status = FajitaPmicPonWdogInit ();
    if (EFI_ERROR (Status)) {
      AsciiPrint ("FajitaPonReport: PON watchdog init failed (%r), continuing\n", Status);
    } else {
      AsciiPrint ("FajitaPonReport: PON watchdog re-applied via pm_pon_wdog_cfg()\n");
    }
  }

  /*
    Read the watchdog registers back through the protocol (independent of the
    PON library) so the effective bark/bite/reset-type/enable state is visible
    in RELEASE builds too, where the library's DEBUG() output is compiled out.
  */
  SpmiRead8 (SPMI_SLAVE_PM8998, QPNP_PON_WDOG_S1_TIMER, &WdogS1);
  SpmiRead8 (SPMI_SLAVE_PM8998, QPNP_PON_WDOG_S2_TIMER, &WdogS2);
  SpmiRead8 (SPMI_SLAVE_PM8998, QPNP_PON_WDOG_S2_CTL, &WdogCtl);
  SpmiRead8 (SPMI_SLAVE_PM8998, QPNP_PON_WDOG_S2_CTL2, &WdogCtl2);

  AsciiPrint ("FajitaPonReport: PON_WDOG 0x854=%u 0x855=%u 0x856=0x%02x 0x857=0x%02x (reset_en=%d)\n",
              (WdogS1 & 0x7F),
              (WdogS2 & 0x7F),
              (WdogCtl & 0x0F),
              WdogCtl2,
              ((WdogCtl2 & 0x80) ? 1 : 0));

  Length = AsciiSPrint (
             Text,
             sizeof (Text),
             "fajita PON report (PM8998, SPMI slave 0)\r\n"
             "  PERPH_SUBTYPE      (0x805) = 0x%02x\r\n"
             "  REVISION2          (0x801) = 0x%02x\r\n"
             "  PS_HOLD_RST_CTL    (0x85A) = 0x%02x   (0x04 = shutdown, 0x07 = hard reset, 0x01 = warm reset/POR)\r\n"
             "  PS_HOLD_RST_CTL2   (0x85B) = 0x%02x   (bit7 = RESET_EN)\r\n"
             "  PON_WDOG           (0x854/55/56/57) = %u/%u/0x%02x/0x%02x\r\n"
             "                                 (bark S1 s, bite S2 s, reset type, bit7 = S2 RESET_EN)\r\n"
             "  PON_INT_RT_STS     (0x810) = 0x%02x   (bit6 = wdog bark, level)\r\n"
             "  PON_LATCHED_STS    (0x818) = 0x%02x   (bit6 = wdog bark, latched)\r\n"
             "  IMEM 0x%08x magic=%08x ver=%u abnormal=%u reset_sts=%08x sbl1_err=%u\r\n"
             "  TCSR_BOOT_MISC     (0x01FD3000) = 0x%08x   (bit4 dload=%d, bit5 minidump=%d)\r\n"
             "\r\n"
             "Interpretation: 0x85A=0x04 -> the BDS writer in this driver set the"
             " shutdown type and ResetSystemLib did not override it (cold boot or"
             " Windows shutdown); 0x85A=0x07 -> hard reset (Cold) ran;"
             " 0x85A=0x01 -> warm reset ran or PMIC lost power (check IMEM magic:"
             " magic==0xC1F8DB40 means IMEM survived, i.e. real warm reset;"
             " magic invalid means real power cycle).\r\n",
             Subtype,
             Revision2,
             Ctl,
             Ctl2,
             (WdogS1 & 0x7F),
             (WdogS2 & 0x7F),
             (WdogCtl & 0x0F),
             WdogCtl2,
             IntRtSts,
             LatchedSts,
             IMEM_SHARED_BASE,
             ImemMagic,
             ImemVersion,
             ImemAbnormal,
             ImemResetStatus,
             ImemSbl1Error,
             TcsrBootMisc,
             ((TcsrBootMisc & TCSR_DLOAD_MODE_BIT) ? 1 : 0),
             ((TcsrBootMisc & TCSR_MINIDUMP_BIT) ? 1 : 0)
             );

  /*
    PON reason registers (read-only): pm_pon_get_all_pon_reasons() /
    pm_pon_get_warm_reset_reason() / pm_pon_get_stage3_reset_reason() from the
    vendored pm_pon.c.  Eight CRLF-terminated lines, appended to the report so
    they also land in \fajita-pon.txt.
  */
  ReasonsLength = 0;
  if (PonSpmiReady) {
    ReasonsLength = FajitaPmicPonReasonsText (Reasons, sizeof (Reasons));
  }

  if (ReasonsLength != 0) {
    if ((Length + ReasonsLength + 64) < sizeof (Text)) {
      Length += AsciiSPrint (
                  Text + Length,
                  sizeof (Text) - Length,
                  "\r\nPON reason registers (read-only, PM8998):\r\n%a",
                  Reasons
                  );
    } else {
      AsciiPrint ("FajitaPonReport: WARNING reason lines do not fit the report buffer\n");
    }
  }

  /*
    RESET EVIDENCE section: what FajitaResetSystemLib recorded about the last
    reset, plus the one-line conclusion.  It ends up in \fajita-reset.txt, in
    the tail of \fajita-pon.txt and inside the \fajita-log.txt block.
  */
  if (EvidenceValid) {
    if (PrevTcsr == 0xFFFFFFFFU) {
      AsciiSPrint (
        Conclusion,
        sizeof (Conclusion),
        "prev=%a (0x%02x); TCSR was not readable at reset time (0x01FD3000 not runtime-mapped)",
        FajitaResetTypeName (PrevResetType),
        PrevResetType
        );
    } else if (((PrevTcsr & (TCSR_DLOAD_MODE_BIT | TCSR_MINIDUMP_BIT)) == 0) &&
               ((PrevTcsr & 0x0FU) == 0))
    {
      AsciiSPrint (
        Conclusion,
        sizeof (Conclusion),
        "prev=%a (0x%02x); TCSR bit4/5 both 0 => no dload/minidump request was pending"
        " before the reset, and bit0-3 (PBL dload source) are 0",
        FajitaResetTypeName (PrevResetType),
        PrevResetType
        );
    } else {
      AsciiSPrint (
        Conclusion,
        sizeof (Conclusion),
        "prev=%a (0x%02x); TCSR 0x%08x => bit4 dload=%d bit5 minidump=%d bit0-3 PBL source=0x%x,"
        " so a download/minidump request was already pending before the reset",
        FajitaResetTypeName (PrevResetType),
        PrevResetType,
        PrevTcsr,
        ((PrevTcsr & TCSR_DLOAD_MODE_BIT) ? 1 : 0),
        ((PrevTcsr & TCSR_MINIDUMP_BIT) ? 1 : 0),
        (PrevTcsr & 0x0FU)
        );
    }

    EvidenceLength = AsciiSPrint (
                       Evidence,
                       sizeof (Evidence),
                       "fajita RESET EVIDENCE (shared IMEM 0x%08x, block at +0x%03x)\r\n"
                       "  magic             = 0x%08x   (~magic matches)\r\n"
                       "  version           = %u\r\n"
                       "  boot_seq          = %u   (this boot; the counter lives in the block)\r\n"
                       "  prev_boot_seq     = %u\r\n"
                       "  prev_reset_type   = %u (%a)   (0=Shutdown 1=Cold 2=Warm 3=PlatformSpecific)\r\n"
                       "  prev_TCSR         = 0x%08x   (0x01FD3000; bit0-3 = PBL dload source, bit4 = dload, bit5 = minidump)\r\n"
                       "  prev_0x85A        = 0x%02x   (PS_HOLD_RST_CTL; 0x04 shutdown, 0x07 hard reset, 0x01 warm/POR)\r\n"
                       "  prev_0x85B        = 0x%02x   (PS_HOLD_RST_CTL2; bit7 = RESET_EN)\r\n"
                       "  conclusion        : %a\r\n",
                       FAJITA_RESET_EVIDENCE_ADDRESS,
                       FAJITA_RESET_EVIDENCE_OFFSET,
                       EvidenceMagic,
                       EvidenceVersion,
                       BootSeq,
                       PrevBootSeq,
                       PrevResetType,
                       FajitaResetTypeName (PrevResetType),
                       PrevTcsr,
                       PrevPonCtl,
                       PrevPonCtl2,
                       Conclusion
                       );
  } else {
    AsciiSPrint (
      Conclusion,
      sizeof (Conclusion),
      "no valid block: the last reset did not run through FajitaResetSystemLib,"
      " or shared IMEM was erased by a real power cycle"
      );

    EvidenceLength = AsciiSPrint (
                       Evidence,
                       sizeof (Evidence),
                       "fajita RESET EVIDENCE (shared IMEM 0x%08x, block at +0x%03x)\r\n"
                       "  magic             = 0x%08x   (~magic = 0x%08x) => block not valid\r\n"
                       "  boot_seq          = %u   (counter restarted)\r\n"
                       "  conclusion        : %a\r\n",
                       FAJITA_RESET_EVIDENCE_ADDRESS,
                       FAJITA_RESET_EVIDENCE_OFFSET,
                       EvidenceMagic,
                       EvidenceMagicInv,
                       BootSeq,
                       Conclusion
                       );
  }

  if ((Length + EvidenceLength + 16) < sizeof (Text)) {
    Length += AsciiSPrint (Text + Length, sizeof (Text) - Length, "\r\n%a", Evidence);
  } else {
    AsciiPrint ("FajitaPonReport: WARNING RESET EVIDENCE does not fit the report buffer\n");
  }


  AsciiPrint ("\n");
  AsciiPrint ("FajitaPonReport: PM8998 subtype=0x%02x rev2=0x%02x 0x85A=0x%02x 0x85B=0x%02x\n",
              Subtype, Revision2, Ctl, Ctl2);
  if (((Ctl & 0x0F) == 0x04) && ((Ctl2 & 0x80) == 0x80)) {
    AsciiPrint ("FajitaPonReport: PON shutdown type verified = NORMAL_SHUTDOWN (0x04), RESET_EN=on\n");
  } else {
    AsciiPrint ("FajitaPonReport: WARNING PON 0x85A=0x%02x 0x85B=0x%02x, expected low nibble 0x04 and bit7 set\n",
                Ctl, Ctl2);
  }

  /*
    Same reason set through the library's own entry point (DEBUG() channel: a
    BASE library has no AsciiPrint dependency), then on the screen; the copy in
    Text above is what goes into \fajita-pon.txt.
  */
  if (PonSpmiReady) {
    FajitaPmicPonDumpReasons ();
  }

  if (ReasonsLength != 0) {
    AsciiPrint ("FajitaPonReport: PON reasons\r\n%a", Reasons);
  } else {
    AsciiPrint ("FajitaPonReport: PON reason dump unavailable\n");
  }

  /*
    RESET EVIDENCE on the screen: the same text that goes to \fajita-reset.txt.
  */
  AsciiPrint ("\nFajitaPonReport: RESET EVIDENCE\r\n%a", Evidence);

  /*
    Evidence target: the OP6TLOG partition only.  Old builds mirrored the same
    files to the ESP; that mirror is gone on purpose -- files already sitting on
    the ESP are left untouched.  The ESP is used only when there is no OP6TLOG
    volume at all, and the screen says which one was used.
  */
  Status = FindVolumeByLabel (FAJITA_LOG_VOLUME_LABEL, &LogRoot);
  if (!EFI_ERROR (Status) && (LogRoot != NULL)) {
    TargetName = "OP6TLOG";
  } else {
    LogRoot    = NULL;
    TargetName = "ESP (fallback, no OP6TLOG)";
    AsciiPrint ("FajitaPonReport: no %s volume, falling back to the ESP\n", FAJITA_LOG_VOLUME_LABEL);
    Status = FindEspRoot (&LogRoot);
    if (EFI_ERROR (Status) || (LogRoot == NULL)) {
      LogRoot = NULL;
      AsciiPrint ("evidence: no OP6TLOG, skipped\n");
    }
  }

  if (LogRoot != NULL) {
    AsciiPrint ("FajitaPonReport: evidence target = %a\n", TargetName);

    FajitaTimeText (TimeText, sizeof (TimeText));
    FajitaChargerText (ChargerText, sizeof (ChargerText));

    BuildString = (CHAR16 *)PcdGetPtr (PcdFirmwareVersionString);
    if ((BuildString == NULL) || (BuildString[0] == 0)) {
      BuildString = L"unknown";
    }

    /*
      One block per boot, appended to \fajita-log.txt.  RESET is the 10-line
      evidence block verbatim (first line prefixed with the label), so a single
      tail of this file answers "what did the last reset do".
    */
    LogLength = AsciiSPrint (
                  Log,
                  sizeof (Log),
                  "===== boot_seq=%u  %a =====\r\n"
                  "build    : %s\r\n"
                  "boot_seq : %u\r\n"
                  "PON      : 0x805=0x%02x 0x801=0x%02x 0x85A=0x%02x 0x85B=0x%02x"
                  " 0x854=%u 0x855=%u 0x856=0x%02x 0x857=0x%02x\r\n"
                  "RESET    : %a"
                  "CHARGER  : %a\r\n"
                  "LOG      : %a\r\n"
                  "\r\n",
                  BootSeq,
                  TimeText,
                  BuildString,
                  BootSeq,
                  Subtype,
                  Revision2,
                  Ctl,
                  Ctl2,
                  (WdogS1 & 0x7F),
                  (WdogS2 & 0x7F),
                  (WdogCtl & 0x0F),
                  WdogCtl2,
                  Evidence,
                  ChargerText,
                  TargetName
                  );

    Status = FajitaAppendFile (LogRoot, FAJITA_EVIDENCE_LOG_FILE, Log, LogLength);
    if (EFI_ERROR (Status)) {
      AsciiPrint ("evidence: %s append failed (%r), continuing\n", FAJITA_EVIDENCE_LOG_FILE, Status);
    }

    WriteReportFile (LogRoot, FAJITA_EVIDENCE_PON_FILE, Text, Length);
    WriteReportFile (LogRoot, FAJITA_EVIDENCE_RESET_FILE, Evidence, EvidenceLength);
    LogRoot->Close (LogRoot);
  }

  AsciiPrint ("FajitaPonReport: PON_INT_RT_STS=0x%02x LATCHED=0x%02x (wdog_bark=%d)  IMEM magic=%08x ver=%u abnormal=%u rst=%08x sbl1err=%u\n",
              IntRtSts,
              LatchedSts,
              ((LatchedSts & QPNP_PON_WDOG_BARK_BIT) ? 1 : 0),
              ImemMagic, ImemVersion, ImemAbnormal, ImemResetStatus, ImemSbl1Error);

  //
  // No screen-hold delay any more: every value above is also written to the
  // OP6TLOG partition (fajita-log.txt / fajita-pon.txt / fajita-reset.txt), so
  // there is no need to keep the boot paused for a photograph.
  //
  return EFI_SUCCESS;
}
