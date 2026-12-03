/** @file FajitaPlatformConfig.h

  fajita (OnePlus 6T) platform constants, generated from
  sdm845Pkg/Tools/uefiplat-fajita.cfg.

  DO NOT EDIT: run sdm845Pkg/Tools/gen_fajita_platform_config.py instead.

  The cfg itself is NOT parsed by this firmware and is not embedded in the
  FD; Qualcomm's UefiPlatCfg.c / UefiCfgLib / ParserLib are not part of this
  build.  These macros are the only way its values reach the firmware, and
  they are what the UefiCfgLib / HWIO shims answer with.

  Copyright (c) 2026, OpenCode. All rights reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#ifndef FAJITA_PLATFORM_CONFIG_H_
#define FAJITA_PLATFORM_CONFIG_H_

#define FAJITA_PSHOLD_OFFSET       0x0000C000U   /* PSHoldOffset */
#define FAJITA_PSHOLD_SHIFT        0x00000000U   /* PSHoldSHFT */
#define FAJITA_DLOAD_COOKIE_ADDR   0x01FD3000U   /* DloadCookieAddr */
#define FAJITA_DLOAD_COOKIE_VALUE  0x00000010U   /* DloadCookieValue */
#define FAJITA_EDL_COOKIE_ADDR     0x01FD3000U   /* EDLCookieAddr */
#define FAJITA_SHARED_IMEM_BASE    0x146BF000U   /* SharedIMEMBaseAddr */

#define FAJITA_PSHOLD_ADDRESS      0x0C264000U   /* PSHOLD */
#define FAJITA_PSHOLD_SIZE         0x00001000U   /* PSHOLD */
#define FAJITA_IMEM_COOKIE_ADDRESS 0x146BF000U   /* IMEM Cookie Base */
#define FAJITA_IMEM_COOKIE_SIZE    0x00001000U   /* IMEM Cookie Base */

#endif /* FAJITA_PLATFORM_CONFIG_H_ */
