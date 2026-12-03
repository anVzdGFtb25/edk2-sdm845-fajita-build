/** @file
  FajitaPmicPon.c - the EDK2/SPMI glue for the vendored Qualcomm PON code.

  The files under QcomPkg/ are copied byte-for-byte from
  boot_images/QcomPkg and are not modified.  Everything that Qualcomm's build
  environment provided but ours does not is implemented here:

    - pm_busy_wait()        -> ArmArchTimerLib MicroSecondDelay()
    - pm_utils_get_upper_idx()  (same algorithm as pm_utils.c)
    - pm_target_information_get_specific_info() -> empty descriptor

  memset()/memcpy() prototypes are injected by Shim/PmicPonCompat.h; the
  implementations come from ArmPkg/CompilerIntrinsicsLib, which every EDK2
  module already links.

  SPMI itself is NOT shimmed here: the vendored pm_comm_spmi_lite.c already
  implements pm_comm_read_byte()/pm_comm_write_byte()/... on top of
  SpmiBus_ReadLong()/SpmiBus_WriteLong(), which is exactly the seam the port
  needs.  Slave IDs are Qualcomm SPMI slave indices (PM8998 = 0, PMI8998 = 2)
  and, for bus 0, spmiEncodeVSid(0, sid) == sid, so the values pass through
  unchanged.

  Copyright (c) Qualcomm Technologies, Inc. and/or its subsidiaries.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/PrintLib.h>
#include <Library/TimerLib.h>

#include "FajitaPmicPon.h"
#include "pm_app_pon.h"
#include "pm_comm.h"
#include "pm_err_flags.h"
#include "pm_pon.h"
#include "pm_sbl_boot.h"
#include "pm_target_information.h"
#include "pm_utils.h"
#include "pmio_pon.h"

/* fajita has PM8998 as PMIC device 0 (SID 0); PMI8998 is device 1 (SID 2). */
#define FAJITA_PON_PMIC_INDEX  0

/* Same value as PMIC_A_SLAVEID_PRIM in QcomPkg/.../pm_config_target.h. */
#define FAJITA_PON_SLAVE_ID    0x00

/**
  pm_busy_wait() from Library/PmicLib/utils/src/pm_utils_core.c.
**/
pm_err_flag_type
pm_busy_wait (
  uint32  uS
  )
{
  UINT64  Elapsed;

  Elapsed = MicroSecondDelay (uS);
  if (Elapsed < uS) {
    return PM_ERR_FLAG_INVALID_PARAMETER;
  }

  return PM_ERR_FLAG_SUCCESS;
}

/**
  pm_utils_get_upper_idx() from Library/PmicLib/utils/src/pm_utils.c
  (copied verbatim; only the CORE_VERIFY is replaced by an ASSERT).
**/
uint8
pm_utils_get_upper_idx (
  uint32  data_value,
  uint32  *data_list,
  uint8   list_count
  )
{
  uint8  idx = 0;

  if ((data_list == NULL) || (list_count == 0)) {
    ASSERT (FALSE);
    return 0;
  }

  for (idx = 0; idx < list_count - 1; idx++) {
    if (data_value <= data_list[idx]) {
      break;
    }
  }

  return idx;
}

/**
  The original reads the SBL PON descriptor from the DAL config database.  We
  do not use pm_app_pon_reset_init(), and pm_app_pon_pshold_cfg() never calls
  this, so a zeroed descriptor keeps the linker happy without inventing target
  data.
**/
void *
pm_target_information_get_specific_info (
  uint32  prop_id
  )
{
  static pm_sbl_pon_specific_data_type  PonSpecificData;

  (void)prop_id;
  return &PonSpecificData;
}

/**
  DALSYS_BusyWait() from boot_images/QcomPkg/Include/api/dal/DALSys.h (line 665),
  which pm_pon_wdog.c calls for the PMIC watchdog sleep-clock delays.  Same
  helper pm_busy_wait() wraps below.
**/
void
DALSYS_BusyWait (
  uint32  pause_time_us
  )
{
  (void)pm_busy_wait (pause_time_us);
}

/**
  pm_pon_init(): detects the PMIC(s) and initialises the PON driver.
**/
EFI_STATUS
EFIAPI
FajitaPmicPonInit (
  VOID
  )
{
  pm_err_flag_type  Err;

  Err = pm_pon_init ();
  if (Err != PM_ERR_FLAG_SUCCESS) {
    DEBUG ((DEBUG_ERROR, "FajitaPmicPon: pm_pon_init() = %d\n", Err));
    return EFI_DEVICE_ERROR;
  }

  return EFI_SUCCESS;
}

/**
  pm_pon_ps_hold_cfg(): disable reset, wait 10 sleep clock cycles, program the
  reset type, re-enable reset.  Cfg is a PM_PON_RESET_CFG_* value.
**/
EFI_STATUS
EFIAPI
FajitaPmicPonPowerOff (
  IN UINT32  Cfg
  )
{
  pm_err_flag_type  Err;

  if (Cfg >= (UINT32)PM_PON_RESET_CFG_INVALID) {
    return EFI_INVALID_PARAMETER;
  }

  Err = pm_pon_ps_hold_cfg (
          FAJITA_PON_PMIC_INDEX,
          (pm_pon_reset_cfg_type)Cfg
          );
  if (Err != PM_ERR_FLAG_SUCCESS) {
    DEBUG ((DEBUG_ERROR, "FajitaPmicPon: pm_pon_ps_hold_cfg(0x%x) = %d\n", Cfg, Err));
    return EFI_DEVICE_ERROR;
  }

  return EFI_SUCCESS;
}

/**
  Read PS_HOLD reset configuration (PON 0x85A / 0x85B) back, read-only.
**/
EFI_STATUS
EFIAPI
FajitaPmicPonReadPsHoldCfg (
  OUT UINT8  *Ctl,
  OUT UINT8  *Ctl2
  )
{
  pm_err_flag_type  Err;
  UINT8             CtlVal  = 0;
  UINT8             Ctl2Val = 0;

  if ((Ctl == NULL) || (Ctl2 == NULL)) {
    return EFI_INVALID_PARAMETER;
  }

  Err = pm_comm_read_byte (
          FAJITA_PON_SLAVE_ID,
          PMIO_PON_PS_HOLD_RESET_CTL_ADDR,
          &CtlVal,
          0
          );
  if (Err == PM_ERR_FLAG_SUCCESS) {
    Err = pm_comm_read_byte (
            FAJITA_PON_SLAVE_ID,
            PMIO_PON_PS_HOLD_RESET_CTL2_ADDR,
            &Ctl2Val,
            0
            );
  }

  if (Err != PM_ERR_FLAG_SUCCESS) {
    DEBUG ((DEBUG_ERROR, "FajitaPmicPon: ps_hold cfg read failed (%d)\n", Err));
    return EFI_DEVICE_ERROR;
  }

  *Ctl  = CtlVal;
  *Ctl2 = Ctl2Val;
  return EFI_SUCCESS;
}

/*
  PMIC watchdog reset type as stored in PON 0x856 (PMIO_PON_PMIC_WD_RESET_S2_CTL,
  RESET_TYPE field) -> pm_pon_reset_cfg_type.  This is the exact inverse of the
  switch in the vendored pm_pon_wdog.c (pm_pon_wdog_cfg); no value is invented.
*/
typedef struct {
  UINT8                 RegVal;
  pm_pon_reset_cfg_type Cfg;
} FAJITA_PON_WDOG_RST_MAP;

STATIC CONST FAJITA_PON_WDOG_RST_MAP  mWdogResetTypeMap[] = {
  { 0x01, PM_PON_RESET_CFG_WARM_RESET },
  { 0x02, PM_PON_RESET_CFG_IMMEDIATE_X_VDD_COIN_CELL_REMOVE_SHUTDOWN },
  { 0x04, PM_PON_RESET_CFG_NORMAL_SHUTDOWN },
  { 0x05, PM_PON_RESET_CFG_D_VDD_BATT_REMOVE_SHUTDOWN },
  { 0x06, PM_PON_RESET_CFG_X_VDD_COIN_CELL_REMOVE_SHUTDOWN },
  { 0x07, PM_PON_RESET_CFG_HARD_RESET },
  { 0x08, PM_PON_RESET_CFG_D_VDD_BATT_REMOVE_HARD_RESET },
  { 0x09, PM_PON_RESET_CFG_X_VDD_COIN_CELL_REMOVE_HARD_RESET },
  { 0x0A, PM_PON_RESET_CFG_WARM_RESET_THEN_D_VDD_BATT_REMOVE_SHUTDOWN },
  { 0x0B, PM_PON_RESET_CFG_WARM_RESET_THEN_X_VDD_COIN_CELL_REMOVE_SHUTDOWN },
  { 0x0C, PM_PON_RESET_CFG_WARM_RESET_THEN_SHUTDOWN },
  { 0x0D, PM_PON_RESET_CFG_WARM_RESET_THEN_HARD_RESET },
  { 0x0E, PM_PON_RESET_CFG_WARM_RESET_THEN_D_VDD_BATT_REMOVE_HARD_RESET },
  { 0x0F, PM_PON_RESET_CFG_WARM_RESET_THEN_X_VDD_COIN_CELL_REMOVE_HARD_RESET },
};

STATIC
pm_err_flag_type
ReadWdogRegs (
  OUT UINT8  *S1,
  OUT UINT8  *S2,
  OUT UINT8  *Type,
  OUT UINT8  *Ctl2
  )
{
  pm_err_flag_type  Err;

  Err = pm_comm_read_byte (
          FAJITA_PON_SLAVE_ID,
          PMIO_PON_PMIC_WD_RESET_S1_TIMER_ADDR,
          S1,
          0
          );
  if (Err == PM_ERR_FLAG_SUCCESS) {
    Err = pm_comm_read_byte (
            FAJITA_PON_SLAVE_ID,
            PMIO_PON_PMIC_WD_RESET_S2_TIMER_ADDR,
            S2,
            0
            );
  }

  if (Err == PM_ERR_FLAG_SUCCESS) {
    Err = pm_comm_read_byte (
            FAJITA_PON_SLAVE_ID,
            PMIO_PON_PMIC_WD_RESET_S2_CTL_ADDR,
            Type,
            0
            );
  }

  if (Err == PM_ERR_FLAG_SUCCESS) {
    Err = pm_comm_read_byte (
            FAJITA_PON_SLAVE_ID,
            PMIO_PON_PMIC_WD_RESET_S2_CTL2_ADDR,
            Ctl2,
            0
            );
  }

  return Err;
}

/**
  FajitaPmicPonWdogInit(): re-apply the PMIC watchdog bark/bite timers and reset
  type that are already in the PMIC, through pm_pon_wdog_cfg().
**/
EFI_STATUS
EFIAPI
FajitaPmicPonWdogInit (
  VOID
  )
{
  pm_err_flag_type       Err;
  UINT8                  S1 = 0;
  UINT8                  S2 = 0;
  UINT8                  Type = 0;
  UINT8                  Ctl2 = 0;
  UINT32                 Index;
  pm_pon_reset_cfg_type  Cfg = PM_PON_RESET_CFG_INVALID;

  Err = ReadWdogRegs (&S1, &S2, &Type, &Ctl2);
  if (Err != PM_ERR_FLAG_SUCCESS) {
    DEBUG ((DEBUG_ERROR, "FajitaPmicPon: wdog register read failed (%d)\n", Err));
    return EFI_DEVICE_ERROR;
  }

  DEBUG ((
    DEBUG_INFO,
    "FajitaPmicPon: wdog before  0x854=%u 0x855=%u 0x856=0x%02x 0x857=0x%02x (reset_en=%d)\n",
    (S1 & PMIO_PON_PMIC_WD_RESET_S1_TIMER_S1_TIMER_BMSK),
    (S2 & PMIO_PON_PMIC_WD_RESET_S2_TIMER_S2_TIMER_BMSK),
    (Type & PMIO_PON_PMIC_WD_RESET_S2_CTL_RESET_TYPE_BMSK),
    Ctl2,
    ((Ctl2 & PMIO_PON_PMIC_WD_RESET_S2_CTL2_S2_RESET_EN_BMSK) ? 1 : 0)
    ));

  for (Index = 0; Index < ARRAY_SIZE (mWdogResetTypeMap); Index++) {
    if ((Type & PMIO_PON_PMIC_WD_RESET_S2_CTL_RESET_TYPE_BMSK) == mWdogResetTypeMap[Index].RegVal) {
      Cfg = mWdogResetTypeMap[Index].Cfg;
      break;
    }
  }

  if (Cfg == PM_PON_RESET_CFG_INVALID) {
    DEBUG ((
      DEBUG_ERROR,
      "FajitaPmicPon: wdog reset type 0x%02x has no pm_pon_reset_cfg_type, not programming\n",
      (Type & PMIO_PON_PMIC_WD_RESET_S2_CTL_RESET_TYPE_BMSK)
      ));
    return EFI_UNSUPPORTED;
  }

  Err = pm_pon_wdog_cfg (
          FAJITA_PON_PMIC_INDEX,
          (S1 & PMIO_PON_PMIC_WD_RESET_S1_TIMER_S1_TIMER_BMSK),
          (S2 & PMIO_PON_PMIC_WD_RESET_S2_TIMER_S2_TIMER_BMSK),
          Cfg
          );
  if (Err != PM_ERR_FLAG_SUCCESS) {
    DEBUG ((DEBUG_ERROR, "FajitaPmicPon: pm_pon_wdog_cfg() = %d\n", Err));
    return EFI_DEVICE_ERROR;
  }

  Err = ReadWdogRegs (&S1, &S2, &Type, &Ctl2);
  if (Err == PM_ERR_FLAG_SUCCESS) {
    DEBUG ((
      DEBUG_INFO,
      "FajitaPmicPon: wdog after   0x854=%u 0x855=%u 0x856=0x%02x 0x857=0x%02x (reset_en=%d)\n",
      (S1 & PMIO_PON_PMIC_WD_RESET_S1_TIMER_S1_TIMER_BMSK),
      (S2 & PMIO_PON_PMIC_WD_RESET_S2_TIMER_S2_TIMER_BMSK),
      (Type & PMIO_PON_PMIC_WD_RESET_S2_CTL_RESET_TYPE_BMSK),
      Ctl2,
      ((Ctl2 & PMIO_PON_PMIC_WD_RESET_S2_CTL2_S2_RESET_EN_BMSK) ? 1 : 0)
      ));
  }

  return EFI_SUCCESS;
}

/**
  FajitaPmicPonReasonsText(): the PON reason dump, formatted for the console and
  for \fajita-pon.txt.  Eight CRLF-terminated lines.
**/
UINTN
EFIAPI
FajitaPmicPonReasonsText (
  OUT CHAR8  *Buffer,
  IN  UINTN  BufferSize
  )
{
  pm_err_flag_type                 ErrAll;
  pm_err_flag_type                 ErrPoff;
  pm_err_flag_type                 ErrWarm;
  pm_err_flag_type                 ErrOn;
  pm_err_flag_type                 ErrS3;
  uint64                           All = 0;
  pm_pon_poff_reason_type          Poff;
  pm_pon_warm_reset_reason_type    Warm;
  pm_pon_on_state_reason_type      On;
  pm_pon_stage3_reset_reason_type  S3;
  UINT8                            *Bytes;
  UINTN                            Used = 0;
  UINTN                            Chunk;

  if ((Buffer == NULL) || (BufferSize == 0)) {
    return 0;
  }

  Buffer[0] = '\0';
  Bytes     = (UINT8 *)&All;

  ZeroMem (&Poff, sizeof (Poff));
  ZeroMem (&Warm, sizeof (Warm));
  ZeroMem (&On, sizeof (On));
  ZeroMem (&S3, sizeof (S3));

  ErrAll  = pm_pon_get_all_pon_reasons (FAJITA_PON_PMIC_INDEX, &All);
  ErrPoff = pm_pon_get_poff_reason (FAJITA_PON_PMIC_INDEX, &Poff);
  ErrWarm = pm_pon_get_warm_reset_reason (FAJITA_PON_PMIC_INDEX, &Warm);
  ErrOn   = pm_pon_get_on_reason (FAJITA_PON_PMIC_INDEX, &On);
  ErrS3   = pm_pon_get_stage3_reset_reason (FAJITA_PON_PMIC_INDEX, &S3);

  //
  // 8 bytes from 0xC0 are, in order: PON_REASON1, PON_REASON2,
  // WARM_RESET_REASON1, WARM_RESET_REASON2, ON_REASON, POFF_REASON1,
  // POFF_REASON2, OFF_REASON (pmio_pon.h GEN2 addresses 0xC0..0xC7).
  //
  Chunk = AsciiSPrint (
            Buffer + Used,
            BufferSize - Used,
            "  PON reasons: all=%08x%08x err(all/poff/warm/on/s3)=%d/%d/%d/%d/%d\r\n",
            (UINT32)(All >> 32),
            (UINT32)All,
            ErrAll,
            ErrPoff,
            ErrWarm,
            ErrOn,
            ErrS3
            );
  Used += Chunk;
  if (Used >= BufferSize) {
    Used         = BufferSize - 1;
    Buffer[Used] = '\0';
    return Used;
  }

  Chunk = AsciiSPrint (
            Buffer + Used,
            BufferSize - Used,
            "  POFF_REASON1       = 0x%02x  soft=%d ps_hold=%d pmic_wd=%d gp1=%d gp2=%d kpdpwr_and_resin=%d resin=%d kpdpwr=%d\r\n",
            Bytes[5],
            Poff.soft,
            Poff.ps_hold,
            Poff.pmic_wd,
            Poff.gp1,
            Poff.gp2,
            Poff.kpdpwr_and_resin,
            Poff.resin,
            Poff.kpdpwr
            );
  Used += Chunk;
  if (Used >= BufferSize) {
    Used         = BufferSize - 1;
    Buffer[Used] = '\0';
    return Used;
  }

  Chunk = AsciiSPrint (
            Buffer + Used,
            BufferSize - Used,
            "  POFF_REASON2       = 0x%02x  charger=%d tft=%d uvlo=%d otst3=%d stage3=%d\r\n",
            Bytes[6],
            Poff.charger,
            Poff.tft,
            Poff.uvlo,
            Poff.otst3,
            Poff.stage3
            );
  Used += Chunk;
  if (Used >= BufferSize) {
    Used         = BufferSize - 1;
    Buffer[Used] = '\0';
    return Used;
  }

  Chunk = AsciiSPrint (
            Buffer + Used,
            BufferSize - Used,
            "  S3_RESET_REASON    = 0x%02x  fault_n=%d pbs_watchdog_to=%d pbs_nack=%d kpdpwr_andor_resin=%d\r\n",
            *(UINT8 *)&S3,
            S3.fault_n,
            S3.pbs_watchdog_to,
            S3.pbs_nack,
            S3.kpdpwr_andor_resin
            );
  Used += Chunk;
  if (Used >= BufferSize) {
    Used         = BufferSize - 1;
    Buffer[Used] = '\0';
    return Used;
  }

  Chunk = AsciiSPrint (
            Buffer + Used,
            BufferSize - Used,
            "  WARM_RESET_REASON  = 0x%02x  soft=%d ps_hold=%d pmic_wd=%d gp1=%d gp2=%d kpdpwr_and_resin=%d resin=%d kpdpwr=%d tft=%d\r\n",
            Bytes[2],
            Warm.soft,
            Warm.ps_hold,
            Warm.pmic_wd,
            Warm.gp1,
            Warm.gp2,
            Warm.kpdpwr_and_resin,
            Warm.resin,
            Warm.kpdpwr,
            Warm.tft
            );
  Used += Chunk;
  if (Used >= BufferSize) {
    Used         = BufferSize - 1;
    Buffer[Used] = '\0';
    return Used;
  }

  Chunk = AsciiSPrint (
            Buffer + Used,
            BufferSize - Used,
            "  WARM_RESET_REASON2 = 0x%02x  (0x%02x read back on its own)\r\n",
            Bytes[3],
            *(UINT8 *)&Warm
            );
  Used += Chunk;
  if (Used >= BufferSize) {
    Used         = BufferSize - 1;
    Buffer[Used] = '\0';
    return Used;
  }

  Chunk = AsciiSPrint (
            Buffer + Used,
            BufferSize - Used,
            "  ON_REASON          = 0x%02x  warm_seq=%d pon_seq=%d (0x%02x read back on its own)\r\n",
            Bytes[4],
            On.warm_seq,
            On.pon_seq,
            *(UINT8 *)&On
            );
  Used += Chunk;
  if (Used >= BufferSize) {
    Used         = BufferSize - 1;
    Buffer[Used] = '\0';
    return Used;
  }

  Chunk = AsciiSPrint (
            Buffer + Used,
            BufferSize - Used,
            "  PON_REASON1        = 0x%02x  hard_reset=%d smpl=%d rtc=%d dc_chg=%d usb_chg=%d pon1=%d cblpwr=%d kpdpwr=%d\r\n",
            Bytes[0],
            Bytes[0] & 0x01,
            (Bytes[0] >> 1) & 0x01,
            (Bytes[0] >> 2) & 0x01,
            (Bytes[0] >> 3) & 0x01,
            (Bytes[0] >> 4) & 0x01,
            (Bytes[0] >> 5) & 0x01,
            (Bytes[0] >> 6) & 0x01,
            (Bytes[0] >> 7) & 0x01
            );
  Used += Chunk;
  if (Used >= BufferSize) {
    Used         = BufferSize - 1;
    Buffer[Used] = '\0';
    return Used;
  }

  return Used;
}

/**
  FajitaPmicPonDumpReasons(): read-only PON reason dump through DEBUG().
**/
VOID
EFIAPI
FajitaPmicPonDumpReasons (
  VOID
  )
{
  CHAR8  Text[800];

  if (FajitaPmicPonReasonsText (Text, sizeof (Text)) == 0) {
    DEBUG ((DEBUG_ERROR, "FajitaPmicPon: PON reason dump failed\n"));
    return;
  }

  DEBUG ((DEBUG_ERROR, "FajitaPmicPon: PON reasons\n%s", Text));
}
