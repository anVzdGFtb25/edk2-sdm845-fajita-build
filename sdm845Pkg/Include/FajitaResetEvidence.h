/** @file FajitaResetEvidence.h

  The 32-byte "last reset" evidence block that FajitaResetSystemLib writes into
  shared IMEM before it touches the PMIC, and that FajitaPonReportDxe reads back
  on the next boot.

  Shared IMEM (0x146BF000, "IMEM Cookie Base" in uefiplat-fajita.cfg) is RAM
  that survives a warm/hard reset (it is only lost on a real power cycle), so a
  block written just before the reset is still readable on the next boot.  The
  offsets used here were checked against everything else the Qualcomm boot
  chain keeps in this page:

      0x000  shared_imem_magic / version (XBL, 0xC1F8DB40)
      0x65C  restart_reason
      0x6B0  boot_stats
      0x6D0  kaslr seed
      0x94C  pil (subsys) state

  0x7F0..0x80F is unused by XBL, and sits at the very end of the 4 KB page, so
  the block cannot overlap any of the above.

  Layout (little endian, all UINT32, written with MmioWrite32):

      off  field           meaning
      0x00 magic           0x0F6A1E90; written last, so a partially written
                           block is never mistaken for a valid one
      0x04 version         1
      0x08 reset_type      0 = EfiResetShutdown, 1 = EfiResetCold,
                           2 = EfiResetWarm, 3 = EfiResetPlatformSpecific
      0x0C TCSR            0x01FD3000 (TCSR_BOOT_MISC_DETECT / dload cookie)
                           as read *before* ClearDLOADCookie()
      0x10 pon_ctl          PM8998 PON 0x85A (PS_HOLD_RESET_CTL) before reset
      0x14 pon_ctl2        PM8998 PON 0x85B (PS_HOLD_RESET_CTL2) before reset
      0x18 boot_seq        boot counter; incremented by FajitaPonReportDxe on
                           every boot, preserved (not reset) by the reset path
      0x1C magic_inv       ~magic

  Copyright (c) 2026, OpenCode. All rights reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#ifndef FAJITA_RESET_EVIDENCE_H_
#define FAJITA_RESET_EVIDENCE_H_

#include <Uefi.h>
#include <FajitaPlatformConfig.h>

#define FAJITA_RESET_EVIDENCE_MAGIC      0x0F6A1E90U
#define FAJITA_RESET_EVIDENCE_VERSION    1U
#define FAJITA_RESET_EVIDENCE_OFFSET     0x7F0U
#define FAJITA_RESET_EVIDENCE_SIZE       32U

#define FAJITA_RESET_EVIDENCE_ADDRESS  (FAJITA_SHARED_IMEM_BASE + FAJITA_RESET_EVIDENCE_OFFSET)

#define FAJITA_RESET_EVIDENCE_OFF_MAGIC      0x00U
#define FAJITA_RESET_EVIDENCE_OFF_VERSION    0x04U
#define FAJITA_RESET_EVIDENCE_OFF_RESET_TYPE 0x08U
#define FAJITA_RESET_EVIDENCE_OFF_TCSR       0x0CU
#define FAJITA_RESET_EVIDENCE_OFF_PON_CTL    0x10U
#define FAJITA_RESET_EVIDENCE_OFF_PON_CTL2   0x14U
#define FAJITA_RESET_EVIDENCE_OFF_BOOT_SEQ   0x18U
#define FAJITA_RESET_EVIDENCE_OFF_MAGIC_INV  0x1CU

/* Value stored in reset_type; matches the EFI_RESET_TYPE the entry point got. */
#define FAJITA_RESET_TYPE_SHUTDOWN           0U
#define FAJITA_RESET_TYPE_COLD               1U
#define FAJITA_RESET_TYPE_WARM               2U
#define FAJITA_RESET_TYPE_PLATFORM_SPECIFIC  3U

/**
  Return the textual name of a FAJITA_RESET_TYPE_* value ("Shutdown",
  "Cold", "Warm", "PlatformSpecific", "unknown").
**/
STATIC
inline
CONST CHAR8 *
FajitaResetTypeName (
  IN UINT32  ResetType
  )
{
  switch (ResetType) {
    case FAJITA_RESET_TYPE_SHUTDOWN:
      return "Shutdown";
    case FAJITA_RESET_TYPE_COLD:
      return "Cold";
    case FAJITA_RESET_TYPE_WARM:
      return "Warm";
    case FAJITA_RESET_TYPE_PLATFORM_SPECIFIC:
      return "PlatformSpecific";
    default:
      return "unknown";
  }
}

#endif // FAJITA_RESET_EVIDENCE_H_
