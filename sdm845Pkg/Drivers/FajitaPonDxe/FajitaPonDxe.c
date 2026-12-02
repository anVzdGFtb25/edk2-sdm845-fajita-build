/** @file
  FajitaPonDxe: program the PMIC PON PS_HOLD power-off type for the OnePlus 6T.

  This is a verbatim port of Qualcomm's UEFI power-on API:

    - pm_pon_ps_hold_cfg()      (PmicLib/drivers/pon/src/pm_pon.c)
    - pon_reset_cfg_val[PM_PON_RESET_CFG_NORMAL_SHUTDOWN] = 0x04
    - pm_app_pon_pshold_cfg()   (PmicLib/app/pon/src/pm_app_pon.c)

  and it talks to the PMIC through Qualcomm's own SPMI stack
  (QcomPkg/Library/SPMILib, ported as FajitaSpmiLib) instead of the
  EFI_SPMI_PROTOCOL that the closed source SPMI.efi exposes.

  The PON configuration is persistent PMIC state, so programming it once in
  DXE is equivalent to Android's qpnp_pon_system_pwr_off() at power-off time.
  At runtime the reset path only has to drop PS_HOLD.

  Copyright (c) Qualcomm Technologies, Inc. and/or its subsidiaries.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <PiDxe.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/DxeServicesTableLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>

#include "SpmiBus.h"
#include "SpmiTypes.h"

//
// SPMIRuntime.c (Qualcomm SPMIRuntimeLib port)
//
extern EFI_STATUS
EFIAPI
FajitaSpmiRuntimeInit (
  VOID
  );

/* PON peripheral (qcom,power-on@800 relative to its SPMI slave) */
#define QPNP_PON_PERIPH_BASE          0x800U
#define QPNP_PON_REVISION2            (QPNP_PON_PERIPH_BASE + 0x01)
#define QPNP_PON_PERPH_SUBTYPE        (QPNP_PON_PERIPH_BASE + 0x05)
#define QPNP_PON_PS_HOLD_RST_CTL      (QPNP_PON_PERIPH_BASE + 0x5A)
#define QPNP_PON_PS_HOLD_RST_CTL2     (QPNP_PON_PERIPH_BASE + 0x5B)
#define QPNP_PON_RESET_EN             0x80U
#define QPNP_PON_POWER_OFF_MASK       0x0FU

/* pm_pon.h: pm_pon_reset_cfg_type */
#define QPNP_PON_SUBTYPE_PRIMARY      0x01U
#define QPNP_PON_SUBTYPE_SECONDARY    0x02U

/* pon_reset_cfg_val[PM_PON_RESET_CFG_NORMAL_SHUTDOWN] */
#define QPNP_PON_RESET_CFG_NORMAL_SHUTDOWN  0x04U

/* WAIT_FOR_SLEEP_CLK_CYCLE(10) == (3052 * 10) / 100 us */
#define QPNP_PON_SLEEP_CLK_WAIT_US    305U

/* sdm845.dtsi: restart@10ac000 pshold-base */
#define PS_HOLD_BASE                  0x0C264000U

//
// Framebuffer page range marked runtime as well: FajitaResetSystemLib paints a
// colour there to prove which reset path ran.
//
#define FB_BASE                       0x9D400000U
#define FB_RUNTIME_SIZE               0x00A00000U

/* SPMI slaves on the single SDM845 SPMI bus */
#define SPMI_SLAVE_PM8998             0x00U
#define SPMI_SLAVE_PMI8998            0x02U

STATIC
Spmi_Result
SpmiWrite8 (
  IN UINT8   SlaveId,
  IN UINT32  Offset,
  IN UINT8   Value
  )
{
  return SpmiBus_WriteLong (
           spmiEncodeVSid (0, SlaveId),
           SPMI_ACCESS_PRIORITY_LOW,
           Offset,
           &Value,
           1
           );
}

STATIC
Spmi_Result
SpmiRead8 (
  IN  UINT8   SlaveId,
  IN  UINT32  Offset,
  OUT UINT8   *Value
  )
{
  uint32  BytesRead = 0;

  return SpmiBus_ReadLong (
           spmiEncodeVSid (0, SlaveId),
           SPMI_ACCESS_PRIORITY_LOW,
           Offset,
           Value,
           1,
           &BytesRead
           );
}

/**
  Mark the PS_HOLD register page as EFI_MEMORY_RUNTIME so that the runtime
  ResetSystemLib may write it after ExitBootServices (Qualcomm does the same
  for the "+PSHOLD" HWIO region in ResetSystemLib/Win/ResetSystemLib.c).
**/
STATIC
VOID
MarkPSHoldRuntime (
  VOID
  )
{
  EFI_STATUS                       Status;
  EFI_GCD_MEMORY_SPACE_DESCRIPTOR  Descriptor;

  Status = gDS->GetMemorySpaceDescriptor (PS_HOLD_BASE, &Descriptor);
  if (EFI_ERROR (Status)) {
    AsciiPrint ("FajitaPon: GetMemorySpaceDescriptor(0x%08x) = %r\n", PS_HOLD_BASE, Status);
    return;
  }

  Status = gDS->SetMemorySpaceAttributes (
                 PS_HOLD_BASE,
                 EFI_PAGE_SIZE,
                 Descriptor.Attributes | EFI_MEMORY_RUNTIME
                 );
  if (EFI_ERROR (Status)) {
    AsciiPrint ("FajitaPon: SetMemorySpaceAttributes(0x%08x) = %r\n", PS_HOLD_BASE, Status);
    return;
  }

  AsciiPrint ("FajitaPon: PS_HOLD 0x%08x marked EFI_MEMORY_RUNTIME\n", PS_HOLD_BASE);

  //
  // Same for the framebuffer, which the runtime ResetSystemLib writes as a
  // diagnostic marker.
  //
  Status = gDS->GetMemorySpaceDescriptor (FB_BASE, &Descriptor);
  if (!EFI_ERROR (Status)) {
    Status = gDS->SetMemorySpaceAttributes (
                   FB_BASE,
                   FB_RUNTIME_SIZE,
                   Descriptor.Attributes | EFI_MEMORY_RUNTIME
                   );
    if (!EFI_ERROR (Status)) {
      AsciiPrint ("FajitaPon: FB 0x%08x marked EFI_MEMORY_RUNTIME\n", FB_BASE);
    }
  }
}

/**
  pm_pon_ps_hold_cfg(): i) disable reset ii) wait 10 sleep clock cycles
  iii) write the reset type iv) enable reset.
**/
STATIC
EFI_STATUS
ConfigurePonShutdown (
  IN UINT8         SlaveId,
  IN CONST CHAR8   *Name
  )
{
  Spmi_Result  Result;
  UINT8        Subtype = 0;
  UINT8        Revision2 = 0;
  UINT8        ResetEnReg;
  UINT8        Payload;
  UINT8        Check = 0;

  Result = SpmiRead8 (SlaveId, QPNP_PON_PERPH_SUBTYPE, &Subtype);
  if (Result != SPMI_SUCCESS) {
    AsciiPrint ("FajitaPon: %a PON subtype read failed (%d)\n", Name, Result);
    return EFI_DEVICE_ERROR;
  }

  Result = SpmiRead8 (SlaveId, QPNP_PON_REVISION2, &Revision2);
  if (Result != SPMI_SUCCESS) {
    AsciiPrint ("FajitaPon: %a PON revision read failed (%d)\n", Name, Result);
    return EFI_DEVICE_ERROR;
  }

  /* is_pon_gen1: primary/secondary subtype.  GEN1_V1 when REVISION2 == 0:
     the reset type and RESET_EN then share PS_HOLD_RST_CTL (0x5A). */
  ResetEnReg = ((Subtype == QPNP_PON_SUBTYPE_PRIMARY) || (Subtype == QPNP_PON_SUBTYPE_SECONDARY)) &&
               (Revision2 == 0)
                 ? QPNP_PON_PS_HOLD_RST_CTL
                 : QPNP_PON_PS_HOLD_RST_CTL2;

  AsciiPrint (
    "FajitaPon: %a subtype=0x%02x rev2=0x%02x reset_en_reg=0x%02x\n",
    Name,
    Subtype,
    Revision2,
    ResetEnReg
    );

  /* i) disable reset */
  Result = SpmiWrite8 (SlaveId, ResetEnReg, 0x00);
  if (Result != SPMI_SUCCESS) {
    AsciiPrint ("FajitaPon: %a disable reset failed (%d)\n", Name, Result);
    return EFI_DEVICE_ERROR;
  }

  /* ii) wait 10 sleep clock cycles */
  gBS->Stall (QPNP_PON_SLEEP_CLK_WAIT_US);

  /* iii) config: normal shutdown (0x04), plus RESET_EN when GEN1_V1 */
  Payload = QPNP_PON_RESET_CFG_NORMAL_SHUTDOWN;
  if (ResetEnReg == QPNP_PON_PS_HOLD_RST_CTL) {
    Payload |= QPNP_PON_RESET_EN;
  }

  Result = SpmiWrite8 (SlaveId, QPNP_PON_PS_HOLD_RST_CTL, Payload);
  if (Result != SPMI_SUCCESS) {
    AsciiPrint ("FajitaPon: %a write reset type failed (%d)\n", Name, Result);
    return EFI_DEVICE_ERROR;
  }

  /* iv) enable reset */
  if (ResetEnReg != QPNP_PON_PS_HOLD_RST_CTL) {
    Result = SpmiWrite8 (SlaveId, ResetEnReg, QPNP_PON_RESET_EN);
    if (Result != SPMI_SUCCESS) {
      AsciiPrint ("FajitaPon: %a enable reset failed (%d)\n", Name, Result);
      return EFI_DEVICE_ERROR;
    }
  }

  Result = SpmiRead8 (SlaveId, QPNP_PON_PS_HOLD_RST_CTL, &Check);
  if (Result != SPMI_SUCCESS) {
    AsciiPrint ("FajitaPon: %a verify read failed (%d)\n", Name, Result);
    return EFI_DEVICE_ERROR;
  }

  if ((Check & QPNP_PON_POWER_OFF_MASK) != QPNP_PON_RESET_CFG_NORMAL_SHUTDOWN) {
    AsciiPrint ("FajitaPon: %a verify mismatch (0x%02x)\n", Name, Check);
    return EFI_DEVICE_ERROR;
  }

  AsciiPrint ("FajitaPon: %a PON power-off type = normal shutdown (0x%02x)\n", Name, Check);
  return EFI_SUCCESS;
}

/**
  Read-only probe of a secondary PON.  The Android kernel only configures
  sys_reset_dev (the PMIC with "qcom,system-reset", i.e. PM8998); the PMI8998
  PON node has no properties at all and spon_dev_list is empty, so its
  power-off type must not be touched.
**/
STATIC
VOID
ProbePon (
  IN UINT8        SlaveId,
  IN CONST CHAR8  *Name
  )
{
  Spmi_Result  Result;
  UINT8        Subtype = 0;
  UINT8        Revision2 = 0;

  Result = SpmiRead8 (SlaveId, QPNP_PON_PERPH_SUBTYPE, &Subtype);
  if (Result != SPMI_SUCCESS) {
    AsciiPrint ("FajitaPon: %a not present (%d)\n", Name, Result);
    return;
  }

  SpmiRead8 (SlaveId, QPNP_PON_REVISION2, &Revision2);
  AsciiPrint ("FajitaPon: %a subtype=0x%02x rev2=0x%02x (skipped)\n", Name, Subtype, Revision2);
}

EFI_STATUS
EFIAPI
FajitaPonDxeInitialize (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  Spmi_Result  Result;
  EFI_STATUS   Status;

  //
  // Push the status text below the OnePlus 6T camera cutout: the UEFI console
  // starts at the top-left corner, which the notch covers.
  //
  AsciiPrint ("\n\n\n\n\n\n\n\n\n\n");

  MarkPSHoldRuntime ();

  Result = SpmiBus_Init ();
  if (Result != SPMI_SUCCESS) {
    AsciiPrint ("FajitaPon: SpmiBus_Init failed (%d)\n", Result);
    gBS->Stall (30000000);
    return EFI_DEVICE_ERROR;
  }

  //
  // Qualcomm SPMIRuntimeLib: mark the 40 MB PMIC arbiter window as
  // EFI_MEMORY_RUNTIME so the runtime ResetSystemLib can still program PON.
  //
  Status = FajitaSpmiRuntimeInit ();
  if (EFI_ERROR (Status)) {
    AsciiPrint ("FajitaPon: FajitaSpmiRuntimeInit = %r\n", Status);
  } else {
    AsciiPrint ("FajitaPon: SPMI runtime window marked\n");
  }

  Status = ConfigurePonShutdown (SPMI_SLAVE_PM8998, "PM8998");
  if (EFI_ERROR (Status)) {
    AsciiPrint ("FajitaPon: FAILED (pm8998=%r)\n", Status);
  } else {
    AsciiPrint ("FajitaPon: PON power-off configured (pm8998=%r)\n", Status);
  }

  ProbePon (SPMI_SLAVE_PMI8998, "PMI8998");

  /* Keep the result on screen long enough to photograph. */
  gBS->Stall (30000000);

  return Status;
}
