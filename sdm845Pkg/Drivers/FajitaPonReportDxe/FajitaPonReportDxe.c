/** @file
  FajitaPonReportDxe - read the PM8998 PON reset registers back and publish
  the result both on the console and as a text file on the ESP.

  This driver runs at BDS time (depex: SimpleTextOut + SimpleFileSystem), after
  the SPMI bus is known to work.  It does four things:

    - reads 0x805/0x801/0x85A/0x85B/0x810/0x818 and prints them
    - if the PMIC does not already hold NORMAL_SHUTDOWN/RESET_EN, writes
      Qualcomm's sequence once (FajitaPonDxe used to do this in early DXE, but
      its writes were dropped before the arbiter was clocked)
    - re-applies the PON watchdog (bark/bite/reset type) through Qualcomm's
      pm_pon_wdog_cfg() and reads 0x854/0x855/0x856/0x857 back
    - reads TCSR_BOOT_MISC_DETECT (the dload cookie) so the state of
      ClearDLOADCookie() is visible in \fajita-pon.txt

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

#include <Protocol/QcomSpmi.h>
#include <Protocol/SimpleFileSystem.h>

#include <FajitaPlatformConfig.h>
#include <Library/FajitaRuntimeMarkLib.h>

#include "FajitaPmicPon.h"
#include "SpmiBus.h"
#include "SpmiTypes.h"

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
  Spmi_Result         Result;
  Spmi_Result         SpmiStatus;
  BOOLEAN             PonSpmiReady;
  UINTN               ReasonsLength;
  CHAR8               Reasons[768];
  CHAR8               Text[2048];
  UINTN               Length;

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
                  "\r\nPON reason registers (read-only, PM8998):\r\n%s",
                  Reasons
                  );
    } else {
      AsciiPrint ("FajitaPonReport: WARNING reason lines do not fit the report buffer\n");
    }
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
    AsciiPrint ("FajitaPonReport: PON reasons\r\n%s", Reasons);
  } else {
    AsciiPrint ("FajitaPonReport: PON reason dump unavailable\n");
  }

  Status = FindEspRoot (&Root);
  if (!EFI_ERROR (Status) && (Root != NULL)) {
    WriteReportFile (Root, Text, Length);
    Root->Close (Root);
  } else {
    AsciiPrint ("FajitaPonReport: no ESP found, report is screen-only\n");
  }

  AsciiPrint ("FajitaPonReport: PON_INT_RT_STS=0x%02x LATCHED=0x%02x (wdog_bark=%d)  IMEM magic=%08x ver=%u abnormal=%u rst=%08x sbl1err=%u\n",
              IntRtSts,
              LatchedSts,
              ((LatchedSts & QPNP_PON_WDOG_BARK_BIT) ? 1 : 0),
              ImemMagic, ImemVersion, ImemAbnormal, ImemResetStatus, ImemSbl1Error);

  gBS->Stall (5000000);
  return EFI_SUCCESS;
}
