/** @file TzRuntimeLib.h
   
  Collections of TZ register calls.

  Copyright (c) 2013,2014,2017 Qualcomm Technologies, Inc.  All Rights Reserved.
  Qualcomm Technologies Proprietary and Confidential.

**/

/*=============================================================================
                              EDIT HISTORY


 when       who     what, where, why
 --------   ---     -----------------------------------------------------------
 07/19/17   aus     32bit mode switch protocol
 08/15/14   sm      Switched to new SCM API
 09/26/13   shl     Added fast call and removed SPMI call. 
 08/26/13   shl     Initial version
=============================================================================*/
/*
  FAJITA PORT NOTE (the only non-verbatim part of this header)

  The declarations, the SMC / parameter-ID macros and the request structures
  below are copied verbatim from

      QcomPkg/Include/Library/TzRuntimeLib.h
      QcomPkg/Include/scm_sip_interface.h

  Qualcomm implements TzFastcall() in TzRuntimeLib.c + TzRuntimeLib.S, which
  ends in the "newsmccall" SMC wrapper:

      x0 = SmcId, x1 = ParamId, x2..x5 = parameters[0..3], x6 = Trusted OS id,
      smc #0, retry while w0 > 0, then w1..w3 are copied back into
      parameters[0..2].

  Our UEFI build has no SCM / TZ stack, so that wrapper is re-implemented here
  as a static function over ArmSmcLib, keeping the register usage, the
  retry loop and the write-back order identical.  Callers (the vendored
  CookieLib.c / SDILib.c) are unchanged.

  Copyright (c) 2026, OpenCode. All rights reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent
*/
#ifndef __TZRUNTIMELIB_H__
#define __TZRUNTIMELIB_H__

#include <Uefi.h>
#include <Library/ArmSmcLib.h>
#include <Library/BaseMemoryLib.h>

/*
  Verbatim from QcomPkg/Include/scm_sip_interface.h
*/
#define TZ_MASK_BITS(h,l)     ((0xffffffff >> (32 - ((h - l) + 1))) << l)

/**
   Macro used to define an SMC ID based on the owner ID,
   service ID, and function number.
*/
#define TZ_SYSCALL_CREATE_SMC_ID(o, s, f) \
  ((UINT32)((((o & 0x3f) << 24 ) | (s & 0xff) << 8) | (f & 0xff)))

#define TZ_SYSCALL_PARAM_NARGS_MASK  TZ_MASK_BITS(3,0)
#define TZ_SYSCALL_PARAM_TYPE_MASK   TZ_MASK_BITS(1,0)

#define _TZ_SYSCALL_CREATE_PARAM_ID(nargs, p1, p2, p3, p4, p5, p6, p7, p8, p9, p10) \
  ((nargs&TZ_SYSCALL_PARAM_NARGS_MASK)+ \
  ((p1&TZ_SYSCALL_PARAM_TYPE_MASK)<<4)+ \
  ((p2&TZ_SYSCALL_PARAM_TYPE_MASK)<<6)+ \
  ((p3&TZ_SYSCALL_PARAM_TYPE_MASK)<<8)+ \
  ((p4&TZ_SYSCALL_PARAM_TYPE_MASK)<<10)+ \
  ((p5&TZ_SYSCALL_PARAM_TYPE_MASK)<<12)+ \
  ((p6&TZ_SYSCALL_PARAM_TYPE_MASK)<<14)+ \
  ((p7&TZ_SYSCALL_PARAM_TYPE_MASK)<<16)+ \
  ((p8&TZ_SYSCALL_PARAM_TYPE_MASK)<<18)+ \
  ((p9&TZ_SYSCALL_PARAM_TYPE_MASK)<<20)+ \
  ((p10&TZ_SYSCALL_PARAM_TYPE_MASK)<<22))

/**
   Macros used to create the Parameter ID associated with the syscall
 */
#define TZ_SYSCALL_CREATE_PARAM_ID_1(p1) \
  _TZ_SYSCALL_CREATE_PARAM_ID(1, p1, 0, 0, 0, 0, 0, 0, 0, 0, 0)
#define TZ_SYSCALL_CREATE_PARAM_ID_2(p1, p2) \
  _TZ_SYSCALL_CREATE_PARAM_ID(2, p1, p2, 0, 0, 0, 0, 0, 0, 0, 0)

#define TZ_SYSCALL_PARAM_TYPE_VAL              0x0

#define TZ_OWNER_SIP                     2

#define TZ_SVC_BOOT               1       /* Boot (cold boot/warm boot).    */
#define TZ_SVC_IO_ACCESS          5       /* I/O protection.                */

/**
   @ingroup config_hw_for_offline_ram_dump
*/
#define TZ_CONFIG_HW_FOR_RAM_DUMP_ID                \
  TZ_SYSCALL_CREATE_SMC_ID(TZ_OWNER_SIP, TZ_SVC_BOOT, 0x09)

#define TZ_CONFIG_HW_FOR_RAM_DUMP_ID_PARAM_ID \
  TZ_SYSCALL_CREATE_PARAM_ID_2( \
      TZ_SYSCALL_PARAM_TYPE_VAL, TZ_SYSCALL_PARAM_TYPE_VAL )

#define TZ_SECURE_WDOG_TRIGGER_ID                \
  TZ_SYSCALL_CREATE_SMC_ID(TZ_OWNER_SIP, TZ_SVC_BOOT, 0x08)

#define TZ_SECURE_WDOG_TRIGGER_ID_PARAM_ID \
  TZ_SYSCALL_CREATE_PARAM_ID_1( TZ_SYSCALL_PARAM_TYPE_VAL )

#define TZ_FORCE_DLOAD_ID                              \
  TZ_SYSCALL_CREATE_SMC_ID(TZ_OWNER_SIP, TZ_SVC_BOOT, 0x10)

#define TZ_FORCE_DLOAD_ID_PARAM_ID \
  TZ_SYSCALL_CREATE_PARAM_ID_2( \
      TZ_SYSCALL_PARAM_TYPE_VAL, TZ_SYSCALL_PARAM_TYPE_VAL )

#define TZ_IO_ACCESS_READ_ID                           \
  TZ_SYSCALL_CREATE_SMC_ID(TZ_OWNER_SIP, TZ_SVC_IO_ACCESS, 0x01)

#define TZ_IO_ACCESS_READ_ID_PARAM_ID \
  TZ_SYSCALL_CREATE_PARAM_ID_1( TZ_SYSCALL_PARAM_TYPE_VAL )

#define TZ_IO_ACCESS_WRITE_ID                          \
  TZ_SYSCALL_CREATE_SMC_ID(TZ_OWNER_SIP, TZ_SVC_IO_ACCESS, 0x02)

#define TZ_IO_ACCESS_WRITE_ID_PARAM_ID \
  TZ_SYSCALL_CREATE_PARAM_ID_2( \
      TZ_SYSCALL_PARAM_TYPE_VAL, TZ_SYSCALL_PARAM_TYPE_VAL )

/**
   Verbatim from QcomPkg/Include/scm_sip_interface.h
*/
typedef struct tz_secure_wdog_trigger_req_s
{
  BOOLEAN disable_debug;           /**< If TRUE, the watchdog debug image
                                        is disabled (i.e., it will not run
                                        after a watchdog reset). */
} __attribute__ ((packed)) tz_secure_wdog_trigger_req_t;

typedef struct tz_config_hw_for_ram_dump_req_s
{
  UINT64 disable_wd_dbg;           /**< If TRUE, the watchdog debug image
                                        is disabled (i.e., it will not run
                                        after a watchdog reset). */

  UINT64 boot_partition_sel;       /**< Value programmed into the
                                        BOOT_PARTION_SELECT register. */
} __attribute__ ((packed)) tz_config_hw_for_ram_dump_req_t;

/**
  Re-implementation of TzRuntimeLib.S newsmccall() (AArch64 fastcall path).

  @param  SmcId                 TZBSP command ID
  @param  ParamId               TZBSP parameter ID
  @param  ParamArray            Parameter array (UINT64, up to 4 entries)
  @param  NumParams             parameter array size

  @retval EFI_SUCCESS           Call is successfully.
  @retval EFI_INVALID_PARAMETER NULL parameter is passed
  @retval EFI_DEVICE_ERROR      TZ call is failed.
**/
STATIC
EFI_STATUS
EFIAPI
TzFastcall (
  IN UINT32                  SmcId,
  IN UINT32                  ParamId,
  IN UINT64                 *ParamArray,
  IN UINTN                   NumParams
  )
{
  ARM_SMC_ARGS  Args;

  if (ParamArray == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  /* NUM_DIRECT_REQUEST_PARAMETERS is 4 in TzRuntime.c */
  if (NumParams > 4) {
    return EFI_INVALID_PARAMETER;
  }

  ZeroMem (&Args, sizeof (Args));
  Args.Arg0 = SmcId;
  Args.Arg1 = ParamId;
  if (NumParams > 0) {
    Args.Arg2 = ParamArray[0];
  }
  if (NumParams > 1) {
    Args.Arg3 = ParamArray[1];
  }
  if (NumParams > 2) {
    Args.Arg4 = ParamArray[2];
  }
  if (NumParams > 3) {
    Args.Arg5 = ParamArray[3];
  }

  /* smc_call(): reissue the SMC while the return value is positive */
  do {
    ArmCallSmc (&Args);
  } while ((INT32)Args.Arg0 > 0);

  if ((INT32)Args.Arg0 != 0) {
    return EFI_DEVICE_ERROR;
  }

  /* newsmccall() copies w1..w3 back into parameters[0..2] */
  if (NumParams > 0) {
    ParamArray[0] = Args.Arg1;
  }
  if (NumParams > 1) {
    ParamArray[1] = Args.Arg2;
  }
  if (NumParams > 2) {
    ParamArray[2] = Args.Arg3;
  }

  return EFI_SUCCESS;
}

#endif /* __TZRUNTIMELIB_H__ */
