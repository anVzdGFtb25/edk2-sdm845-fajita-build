/** @file
  Fajita (OnePlus 6T) PMIC PON power-off configuration.

  Port of the Android kernel's
    drivers/input/misc/qpnp-power-on.c :: qpnp_pon_reset_config()
  (called from qpnp_pon_system_pwr_off(PON_POWER_OFF_SHUTDOWN) inside
  drivers/power/reset/msm-poweroff.c :: do_msm_poweroff()) from
  OnePlusOSS/android_kernel_oneplus_sdm845, branch oneplus/SDM845_R_11.0.

  Why this driver exists:

  * fajita's DSDT has no _S5, so Windows shuts down through the UEFI
    ResetSystem (EfiResetShutdown) runtime service.
  * The Android power-off sequence is:
        set_dload_mode(0) -> scm_disable_sdi()
        -> qpnp_pon_system_pwr_off(PON_POWER_OFF_SHUTDOWN)
        -> halt_spmi_pmic_arbiter() -> deassert_ps_hold()
  * qpnp_pon_system_pwr_off() programs the PMIC PON block:
        clear PON_PS_HOLD_RST_CTL2.RESET_EN
        udelay(500)
        PON_PS_HOLD_RST_CTL[3:0] = PON_POWER_OFF_SHUTDOWN (0x04)
        set PON_PS_HOLD_RST_CTL2.RESET_EN
    Without it, dropping PS_HOLD performs the PMIC default *hard reset*, and
    XBL treats that abnormal reset as a crash and re-enters EDL (9008).

  * The SPMI protocol is a boot-services-only protocol, so it cannot be used
    from the runtime ResetSystemLib after ExitBootServices.  This DXE driver
    therefore programs the PON registers while boot services are still alive;
    the runtime library then only clears the download cookies, disables SDI,
    halts the SPMI arbiter and deasserts PS_HOLD.

  Copyright (c) 2026, OpenCode. All rights reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>

#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>

#include <Protocol/QcomSpmi.h>

EFI_GUID  gQcomSpmiProtocolGuid = QCOM_SPMI_PROTOCOL_GUID;

//
// PON peripheral (base 0x800) register offsets, from qpnp-power-on.c
//
#define QPNP_PON_BASE              0x800U
#define QPNP_PON_REVISION2         (QPNP_PON_BASE + 0x01U)
#define QPNP_PON_PERPH_SUBTYPE     (QPNP_PON_BASE + 0x05U)
#define QPNP_PON_PS_HOLD_RST_CTL   (QPNP_PON_BASE + 0x5AU)
#define QPNP_PON_PS_HOLD_RST_CTL2  (QPNP_PON_BASE + 0x5BU)

//
// PON subtypes (PON_PERPH_SUBTYPE)
//
#define PON_PRIMARY         0x01U
#define PON_SECONDARY       0x02U
#define PON_1REG            0x03U
#define PON_GEN2_PRIMARY    0x04U
#define PON_GEN2_SECONDARY  0x05U

//
// PON reset configuration bits
//
#define QPNP_PON_RESET_EN         0x80U   // BIT(7)
#define QPNP_PON_POWER_OFF_MASK   0x0FU
#define PON_POWER_OFF_SHUTDOWN    0x04U

//
// SPMI slaves on the single SDM845 SPMI bus (bus << 4 | USID)
//
#define SPMI_SLAVE_PM8998   0x00U
#define SPMI_SLAVE_PMI8998  0x02U

STATIC EFI_EVENT  mSpmiNotifiedEvent = NULL;
STATIC BOOLEAN    mPonConfigured    = FALSE;

STATIC
EFI_STATUS
SpmiRead8 (
  IN  QCOM_SPMI_PROTOCOL  *Spmi,
  IN  UINT32              SlaveId,
  IN  UINT32              Offset,
  OUT UINT8               *Value
  )
{
  UINT32  LengthRead;

  LengthRead = 0;
  return Spmi->Read (Spmi, SlaveId, 0, Offset, Value, 1, &LengthRead);
}

STATIC
EFI_STATUS
SpmiWrite8 (
  IN QCOM_SPMI_PROTOCOL  *Spmi,
  IN UINT32              SlaveId,
  IN UINT32              Offset,
  IN UINT8               Value
  )
{
  return Spmi->Write (Spmi, SlaveId, 0, Offset, &Value, 1);
}

/**
  regmap_update_bits() equivalent on a single SPMI register.
**/
STATIC
EFI_STATUS
PonMaskedWrite (
  IN QCOM_SPMI_PROTOCOL  *Spmi,
  IN UINT32              SlaveId,
  IN UINT32              Offset,
  IN UINT8               Mask,
  IN UINT8               Value
  )
{
  EFI_STATUS  Status;
  UINT8       Current;

  Current = 0;
  Status  = SpmiRead8 (Spmi, SlaveId, Offset, &Current);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Current = (UINT8)((Current & (UINT8)~Mask) | (Value & Mask));
  return SpmiWrite8 (Spmi, SlaveId, Offset, Current);
}

/**
  qpnp_pon_reset_config(pon, PON_POWER_OFF_SHUTDOWN)

  @param[in] Spmi     SPMI protocol instance.
  @param[in] SlaveId  Packed SPMI slave address.
  @param[in] Name     Slave name, for the log.
**/
STATIC
EFI_STATUS
ConfigurePonShutdown (
  IN QCOM_SPMI_PROTOCOL  *Spmi,
  IN UINT32              SlaveId,
  IN CHAR8               *Name
  )
{
  EFI_STATUS  Status;
  UINT8       Subtype;
  UINT8       Revision2;
  BOOLEAN     Gen1V1;
  UINT32      ResetEnReg;
  UINT8       Check;

  Subtype   = 0;
  Revision2 = 0;

  Status = SpmiRead8 (Spmi, SlaveId, QPNP_PON_PERPH_SUBTYPE, &Subtype);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "FajitaPon: %a PON subtype read failed %r\n", Name, Status));
    return Status;
  }

  Status = SpmiRead8 (Spmi, SlaveId, QPNP_PON_REVISION2, &Revision2);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "FajitaPon: %a PON revision read failed %r\n", Name, Status));
    return Status;
  }

  //
  // qpnp-power-on.c, pon_ver selection: GEN1_V1 only for a GEN1 PON whose
  // REVISION2 register reads 0.  Everything else uses PS_HOLD_RST_CTL2.
  //
  Gen1V1 = FALSE;
  switch (Subtype) {
    case PON_PRIMARY:
    case PON_SECONDARY:
      if (Revision2 == 0) {
        Gen1V1 = TRUE;
      }

      break;

    case PON_1REG:
    case PON_GEN2_PRIMARY:
    case PON_GEN2_SECONDARY:
      break;

    default:
      DEBUG ((
        DEBUG_ERROR,
        "FajitaPon: %a invalid PON subtype 0x%02x\n",
        Name,
        Subtype
        ));
      return EFI_UNSUPPORTED;
  }

  ResetEnReg = Gen1V1 ? QPNP_PON_PS_HOLD_RST_CTL : QPNP_PON_PS_HOLD_RST_CTL2;

  //
  // 1. clear RESET_EN
  //
  Status = PonMaskedWrite (Spmi, SlaveId, ResetEnReg, QPNP_PON_RESET_EN, 0);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "FajitaPon: %a clear RESET_EN failed %r\n", Name, Status));
    return Status;
  }

  //
  // 2. 10 sleep clock cycles with 50% tolerance
  //
  gBS->Stall (500);

  //
  // 3. PON_PS_HOLD_RST_CTL[3:0] = PON_POWER_OFF_SHUTDOWN
  //
  Status = PonMaskedWrite (
             Spmi,
             SlaveId,
             QPNP_PON_PS_HOLD_RST_CTL,
             QPNP_PON_POWER_OFF_MASK,
             PON_POWER_OFF_SHUTDOWN
             );
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "FajitaPon: %a set SHUTDOWN type failed %r\n", Name, Status));
    return Status;
  }

  //
  // 4. set RESET_EN
  //
  Status = PonMaskedWrite (Spmi, SlaveId, ResetEnReg, QPNP_PON_RESET_EN, QPNP_PON_RESET_EN);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "FajitaPon: %a set RESET_EN failed %r\n", Name, Status));
    return Status;
  }

  //
  // Verify what actually landed in the register.
  //
  Check  = 0;
  Status = SpmiRead8 (Spmi, SlaveId, QPNP_PON_PS_HOLD_RST_CTL, &Check);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "FajitaPon: %a verify read failed %r\n", Name, Status));
    return Status;
  }

  DEBUG ((
    DEBUG_ERROR,
    "FajitaPon: %a subtype=0x%02x rev2=0x%02x rst_en=0x%02x type=0x%02x\n",
    Name,
    Subtype,
    Revision2,
    ResetEnReg,
    Check & QPNP_PON_POWER_OFF_MASK
    ));

  if ((Check & QPNP_PON_POWER_OFF_MASK) != PON_POWER_OFF_SHUTDOWN) {
    return EFI_DEVICE_ERROR;
  }

  return EFI_SUCCESS;
}

/**
  Read-only PON identification, used to log the PONs that the kernel would
  leave untouched (no qcom,secondary-pon-reset in fajita's device tree).
**/
STATIC
VOID
ProbePon (
  IN QCOM_SPMI_PROTOCOL  *Spmi,
  IN UINT32              SlaveId,
  IN CHAR8               *Name
  )
{
  EFI_STATUS  Status;
  UINT8       Subtype;
  UINT8       Revision2;

  Subtype   = 0;
  Revision2 = 0;
  Status    = SpmiRead8 (Spmi, SlaveId, QPNP_PON_PERPH_SUBTYPE, &Subtype);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "FajitaPon: %a probe failed %r\n", Name, Status));
    Print (L"FajitaPon: %a probe %r\n", Name, Status);
    return;
  }

  Status = SpmiRead8 (Spmi, SlaveId, QPNP_PON_REVISION2, &Revision2);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "FajitaPon: %a probe failed %r\n", Name, Status));
    Print (L"FajitaPon: %a probe %r\n", Name, Status);
    return;
  }

  DEBUG ((
    DEBUG_ERROR,
    "FajitaPon: %a subtype=0x%02x rev2=0x%02x (not configured, no system-reset)\n",
    Name,
    Subtype,
    Revision2
    ));
  Print (L"FajitaPon: %a subtype=0x%02x rev2=0x%02x (skipped)\n", Name, Subtype, Revision2);
}

STATIC
VOID
ConfigureAllPons (
  IN QCOM_SPMI_PROTOCOL  *Spmi
  )
{
  EFI_STATUS  Status;
  UINTN       Row;

  DEBUG ((DEBUG_ERROR, "FajitaPon: configuring PMIC PON for shutdown\n"));

  //
  // Reference behaviour: the kernel only programs the PON of the single PMIC
  // that carries "qcom,system-reset" (qpnp_pon_system_pwr_off() -> sys_reset_dev
  // -> qpnp_pon_reset_config()).  In fajita's device tree that is PM8998@0
  // (SID 0); PMI8998@2 has a PON node but no qcom,system-reset and no
  // qcom,secondary-pon-reset, so spon_dev_list stays empty and the kernel never
  // writes to it.
  //
  Status = ConfigurePonShutdown (Spmi, SPMI_SLAVE_PM8998, "PM8998");
  ProbePon (Spmi, SPMI_SLAVE_PMI8998, "PMI8998");

  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "FajitaPon: PM8998 PON not configured, shutdown will not power off\n"));
    Print (L"FajitaPon: FAILED (pm8998=%r)\n", Status);
  } else {
    DEBUG ((DEBUG_ERROR, "FajitaPon: PM8998 PON configured (%r)\n", Status));
    Print (L"FajitaPon: PON power-off configured (pm8998=%r)\n", Status);
  }

  //
  // Keep the result on screen long enough to be read/photographed, so a
  // failed configuration is visible before Windows boots.
  //
  for (Row = 0; Row < 3; Row++) {
    gBS->Stall (1000000);
  }
}

STATIC
VOID
EFIAPI
SpmiProtocolNotify (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  EFI_STATUS          Status;
  QCOM_SPMI_PROTOCOL  *Spmi;

  if (mPonConfigured) {
    return;
  }

  Spmi   = NULL;
  Status = gBS->LocateProtocol (&gQcomSpmiProtocolGuid, NULL, (VOID **)&Spmi);
  if (EFI_ERROR (Status) || (Spmi == NULL)) {
    return;
  }

  mPonConfigured = TRUE;
  ConfigureAllPons (Spmi);

  if (mSpmiNotifiedEvent != NULL) {
    gBS->CloseEvent (mSpmiNotifiedEvent);
    mSpmiNotifiedEvent = NULL;
  }
}

EFI_STATUS
EFIAPI
FajitaPonDxeInitialize (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS          Status;
  QCOM_SPMI_PROTOCOL  *Spmi;

  //
  // The SPMI DXE is a prebuilt binary that may be dispatched before or after
  // this driver, so handle both cases: try now, and subscribe to the protocol
  // install notification otherwise.
  //
  Spmi   = NULL;
  Status = gBS->LocateProtocol (&gQcomSpmiProtocolGuid, NULL, (VOID **)&Spmi);
  if (!EFI_ERROR (Status) && (Spmi != NULL)) {
    mPonConfigured = TRUE;
    ConfigureAllPons (Spmi);
    return EFI_SUCCESS;
  }

  Status = gBS->RegisterProtocolNotify (
                  &gQcomSpmiProtocolGuid,
                  SpmiProtocolNotify,
                  &mSpmiNotifiedEvent
                  );
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "FajitaPon: RegisterProtocolNotify failed %r\n", Status));
    return Status;
  }

  return EFI_SUCCESS;
}
