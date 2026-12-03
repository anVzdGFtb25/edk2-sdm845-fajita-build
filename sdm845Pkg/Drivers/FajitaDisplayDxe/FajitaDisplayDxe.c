/** @file FajitaDisplayDxe.c

  Conservative display hand-off for the OnePlus 6T (fajita).

  The panel is already fully initialised by ABL: DSI link up, PLL locked,
  video/command mode running, framebuffer at PcdMipiFrameBufferAddress.  In
  this mode the firmware must NOT re-run panel init (reset pulse, on-command
  sequence, MIPI timing reprogramming) - doing so with the wrong panel data
  blanks the screen - but it does want to own the backlight.

  So this driver:
    * takes the DSI driver through the vendor's own "load driver state only"
      path (DSI_DEVICE_FLAGS_LOAD_DRIVER_STATE / DSI_DISPLAY_FLAGS_LOAD_DRIVER_STATE),
      which `dsiShared_InitDsiDriver()` documents as "bypass all hardware
      reconfiguration and only initialize the driver state", i.e. no
      HAL_DSI_Init(), no PHY reset, no PLL programming;
    * installs gQcomDisplayPwrCtrlProtocolGuid (and the generic
      gEfiDisplayPowerStateProtocolGuid) so anything that wants to change the
      brightness has a standard entry point;
    * sends brightness as a MIPI DCS 0x51 write through the vendor
      DSI_Display_ClientWrite() - the same primitive QCOM's
      Panel_CDP_BacklightLevel() uses (MDPPlatformLib.c:2816), just with the
      10-bit range this panel actually has (qcom,mdss-dsi-bl-max-level = 0x3FF);
    * never touches MDSS registers, clocks, the framebuffer or GOP.

  No Qualcomm source file is modified; only vendor APIs are called.

  Copyright (c) 2026, OpenCode. All rights reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Library/UncachedMemoryAllocationLib.h>

#include <Protocol/EFIDisplayPwrCtrl.h>
#include <Protocol/EFIDisplayPwr.h>

#include <dsiHost.h>
#include <MDPSystem.h>

//
// Panel data taken from device_specific/fajita.dtb:
//   qcom,mdss-dsi-bl-max-level = 0x3FF   (10 bit DCS brightness)
//   qcom,mdss-dsi-bl-pmic-control-type = "bl_ctrl_dcs"
//
#define FAJITA_BACKLIGHT_MAX_DCS      0x3FF
#define FAJITA_BACKLIGHT_DEFAULT_PCT  40
#define FAJITA_DCS_SET_BRIGHTNESS     0x51
#define FAJITA_DCS_LONG_WRITE         0x39

STATIC DSI_HandleType  mDisplayHandle   = NULL;
STATIC UINT32          mBacklightLevel  = FAJITA_BACKLIGHT_DEFAULT_PCT;
STATIC UINT32          mLastDcsValue    = 0xFFFFFFFF;
STATIC BOOLEAN         mDsiReady        = FALSE;

/**
  Send one DCS 0x51 long write with a 10-bit parameter.

  Integer only (no FP, no vendor panel-init path).

  @param  DcsValue  Brightness, 0 .. FAJITA_BACKLIGHT_MAX_DCS

  @retval EFI_SUCCESS   Packet queued and completed
  @retval Others        DSI write failed
**/
STATIC
EFI_STATUS
FajitaSendDcsBrightness (
  IN UINT32  DcsValue
  )
{
  UINT8               aPayload[3];
  DSI_WritePacketType sWritePacket;
  DSI_StatusType      eStatus;

  if (!mDsiReady || (mDisplayHandle == NULL)) {
    return EFI_NOT_READY;
  }

  aPayload[0] = FAJITA_DCS_SET_BRIGHTNESS;
  aPayload[1] = (UINT8)((DcsValue >> 8) & 0xFF);
  aPayload[2] = (UINT8)(DcsValue & 0xFF);

  ZeroMem (&sWritePacket, sizeof (sWritePacket));
  sWritePacket.eDisplayVC     = DSI_Display_VC_0;
  sWritePacket.bHighSpeedMode = TRUE;
  sWritePacket.bQueuePacket   = FALSE;
  sWritePacket.bPayloadLen    = sizeof (aPayload);
  sWritePacket.puPayload      = aPayload;
  sWritePacket.uCmdDataType   = FAJITA_DCS_LONG_WRITE;
  sWritePacket.uFlags         = DSI_CMD_FLAG_CMD_DMA_INTERLEAVED;
  sWritePacket.uTimeout       = DSI_MAX_POLLING_TIME;

  eStatus = DSI_Display_ClientWrite (mDisplayHandle, &sWritePacket);
  if (eStatus != DSI_STATUS_SUCCESS) {
    AsciiPrint ("Display: DCS 0x51 failed (DSI status 0x%x)\n", (UINT32)eStatus);
    return EFI_DEVICE_ERROR;
  }

  return EFI_SUCCESS;
}

/**
  Apply a 0..100 brightness percentage to the panel.

  @param  BrightnessLevel  0 .. DISPLAY_MAX_BACKLIGHT_LEVEL

  @retval EFI_SUCCESS  Applied (or already at that level)
  @retval Others       DSI failure
**/
STATIC
EFI_STATUS
FajitaSetBacklightPercent (
  IN UINT32  BrightnessLevel
  )
{
  UINT32      DcsValue;
  EFI_STATUS  Status;

  if (BrightnessLevel > DISPLAY_MAX_BACKLIGHT_LEVEL) {
    return EFI_INVALID_PARAMETER;
  }

  //
  // 0..100 % -> 0..0x3FF, rounded to nearest (integer only).
  //
  DcsValue = (BrightnessLevel * FAJITA_BACKLIGHT_MAX_DCS + 50) / 100;
  if (DcsValue == mLastDcsValue) {
    mBacklightLevel = BrightnessLevel;
    return EFI_SUCCESS;
  }

  Status = FajitaSendDcsBrightness (DcsValue);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  mLastDcsValue   = DcsValue;
  mBacklightLevel = BrightnessLevel;

  //
  // Self-evidence line: visible on the framebuffer serial console and on UART
  // in RELEASE builds (this is the only output this driver produces).
  //
  AsciiPrint ("Display: backlight level = %d (DCS 0x51 = 0x%x)\n", BrightnessLevel, DcsValue);

  return EFI_SUCCESS;
}

/* ------------------------------------------------------------------------- */
/* gQcomDisplayPwrCtrlProtocolGuid                                           */
/* ------------------------------------------------------------------------- */

/**
  Panel power control.  In conservative mode the panel is ABL's: we record the
  request and never touch the rails or the DSI link.

  @param  DisplayType   PRIMARY / EXTERNAL
  @param  DisplayState  ON / OFF

  @retval EFI_SUCCESS   Always
**/
STATIC
EFI_STATUS
EFIAPI
FajitaDisplayPanelPowerControl (
  IN EFI_DISPLAY_TYPE              DisplayType,
  IN EFI_DISPLAY_POWER_CTRL_STATE  DisplayState
  )
{
  AsciiPrint (
    "Display: power state request %d for display %d ignored (panel owned by ABL)\n",
    (UINT32)DisplayState,
    (UINT32)DisplayType
    );
  return EFI_SUCCESS;
}

/**
  Report the panel power state.  Always ON: ABL lit it and we never turn it off.

  @param  DisplayType   PRIMARY / EXTERNAL
  @param  DisplayState  Receives the state

  @retval EFI_SUCCESS  Always
**/
STATIC
EFI_STATUS
EFIAPI
FajitaDisplayPanelPowerStatus (
  IN  EFI_DISPLAY_TYPE              DisplayType,
  OUT EFI_DISPLAY_POWER_CTRL_STATE  *DisplayState
  )
{
  if (DisplayState == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  *DisplayState = EFI_DISPLAY_POWER_STATE_ON;
  return EFI_SUCCESS;
}

/**
  Set the backlight brightness (0..100 %).

  @param  DisplayType      PRIMARY / EXTERNAL
  @param  BrightnessLevel  0 .. 100

  @retval EFI_SUCCESS  Applied
  @retval Others       DSI failure
**/
STATIC
EFI_STATUS
EFIAPI
FajitaDisplayBacklightControl (
  IN EFI_DISPLAY_TYPE  DisplayType,
  IN UINT32            BrightnessLevel
  )
{
  if (DisplayType >= EFI_DISPLAY_TYPE_EXTERNAL) {
    return EFI_UNSUPPORTED;
  }

  return FajitaSetBacklightPercent (BrightnessLevel);
}

/**
  Get the cached backlight brightness.

  @param  DisplayType      PRIMARY / EXTERNAL
  @param  BrightnessLevel  Receives 0 .. 100

  @retval EFI_SUCCESS  Always (for the primary display)
**/
STATIC
EFI_STATUS
EFIAPI
FajitaDisplayBacklightStatus (
  IN  EFI_DISPLAY_TYPE  DisplayType,
  OUT UINT32            *BrightnessLevel
  )
{
  if (BrightnessLevel == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  if (DisplayType >= EFI_DISPLAY_TYPE_EXTERNAL) {
    return EFI_UNSUPPORTED;
  }

  *BrightnessLevel = mBacklightLevel;
  return EFI_SUCCESS;
}

STATIC EFI_QCOM_DISPLAY_PWR_CTRL_PROTOCOL  mDisplayPwrCtrlProtocol = {
  DISPLAY_PWR_CTRL_REVISION,
  FajitaDisplayPanelPowerControl,
  FajitaDisplayPanelPowerStatus,
  FajitaDisplayBacklightControl,
  FajitaDisplayBacklightStatus,
};

/* ------------------------------------------------------------------------- */
/* gEfiDisplayPowerStateProtocolGuid                                         */
/* ------------------------------------------------------------------------- */

/**
  Set the display power state.  Backlight 0 % for OFF, cached level for ON;
  the panel itself is left alone.

  @param  This   Protocol instance
  @param  State  Off / On / Maximum

  @retval EFI_SUCCESS  Always
**/
STATIC
EFI_STATUS
EFIAPI
FajitaDisplayPowerSetState (
  IN EFI_DISPLAY_POWER_PROTOCOL  *This,
  IN EFI_DISPLAY_POWER_STATE     State
  )
{
  if (State == EfiDisplayPowerStateOff) {
    FajitaSendDcsBrightness (0);
  } else if (State == EfiDisplayPowerStateMaximum) {
    FajitaSetBacklightPercent (DISPLAY_MAX_BACKLIGHT_LEVEL);
  } else {
    FajitaSetBacklightPercent (mBacklightLevel);
  }

  return EFI_SUCCESS;
}

/**
  Get the display power state.

  @param  This   Protocol instance
  @param  State  Receives the state

  @retval EFI_SUCCESS  Always
**/
STATIC
EFI_STATUS
EFIAPI
FajitaDisplayPowerGetState (
  IN  EFI_DISPLAY_POWER_PROTOCOL  *This,
  OUT EFI_DISPLAY_POWER_STATE     *State
  )
{
  if (State == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  *State = EfiDisplayPowerStateMaximum;
  return EFI_SUCCESS;
}

STATIC EFI_DISPLAY_POWER_PROTOCOL  mDisplayPowerProtocol = {
  1,
  FajitaDisplayPowerSetState,
  FajitaDisplayPowerGetState,
};

/* ------------------------------------------------------------------------- */
/* DSI driver handle, "load driver state" path                               */
/* ------------------------------------------------------------------------- */

/**
  Bring up the DSI driver *state* (no hardware reconfiguration) so that a DCS
  write can be issued on the link ABL already established.

  @retval EFI_SUCCESS  mDisplayHandle is usable
**/
STATIC
EFI_STATUS
FajitaOpenDsiState (
  VOID
  )
{
  DSI_DeviceConfigType   sDeviceConfig;
  DSI_DisplayConfigType  sDisplayConfig;
  DSI_HandleType         hDevice = NULL;
  DSI_StatusType         eStatus;
  VOID                   *pDmaBuffer;

  //
  // The DSI driver wants a command DMA buffer in its device config.  One page,
  // uncached, identity mapped (edk2 runs with a 1:1 MMU map).
  //
  pDmaBuffer = UncachedAllocatePages (1);
  if (pDmaBuffer == NULL) {
    AsciiPrint ("Display: out of memory for DSI DMA buffer\n");
    return EFI_OUT_OF_RESOURCES;
  }

  ZeroMem (&sDeviceConfig, sizeof (sDeviceConfig));
  sDeviceConfig.eDeviceID        = DSI_DeviceID_0;
  sDeviceConfig.bDualDsi         = FALSE;
  sDeviceConfig.bLittleEndian    = FALSE;
  sDeviceConfig.uFlags           = DSI_DEVICE_FLAGS_LOAD_DRIVER_STATE;
  sDeviceConfig.sMemoryConfig.pCPUAddress     = pDmaBuffer;
  sDeviceConfig.sMemoryConfig.uSize           = 1024;   // DSI_DMA_BUFFER_SIZE
  sDeviceConfig.sMemoryConfig.sMDPAddress.u.uLowPart          = (UINT32)(UINTN)pDmaBuffer;
  sDeviceConfig.sMemoryConfig.sMDPAddress.u.iHighPart         = 0;
  sDeviceConfig.sMemoryConfig.sPhysicalAddress.u.uLowPart     = (UINT32)(UINTN)pDmaBuffer;
  sDeviceConfig.sMemoryConfig.sPhysicalAddress.u.iHighPart    = 0;

  eStatus = DSI_Device_Open (&sDeviceConfig, &hDevice);
  if (eStatus != DSI_STATUS_SUCCESS) {
    AsciiPrint ("Display: DSI_Device_Open failed (0x%x)\n", (UINT32)eStatus);
    return EFI_DEVICE_ERROR;
  }

  ZeroMem (&sDisplayConfig, sizeof (sDisplayConfig));
  sDisplayConfig.sDisplayInfo.eDisplayId   = DSI_ChannelID_CMD0;
  sDisplayConfig.sCmdModeConfg.bEnable     = TRUE;
  sDisplayConfig.uFlags                    = DSI_DISPLAY_FLAGS_LOAD_DRIVER_STATE;
  sDisplayConfig.ePLLSourceType            = DSI_PLL_CONFIG_INDEPENDENT_SOURCE;

  eStatus = DSI_Display_Open (hDevice, &sDisplayConfig, &mDisplayHandle);
  if ((eStatus != DSI_STATUS_SUCCESS) || (mDisplayHandle == NULL)) {
    AsciiPrint ("Display: DSI_Display_Open failed (0x%x)\n", (UINT32)eStatus);
    mDisplayHandle = NULL;
    return EFI_DEVICE_ERROR;
  }

  mDsiReady = TRUE;
  return EFI_SUCCESS;
}

/* ------------------------------------------------------------------------- */
/* Entry point                                                               */
/* ------------------------------------------------------------------------- */

/**
  Driver entry point.

  @param  ImageHandle  Image handle
  @param  SystemTable  System table

  @retval EFI_SUCCESS  Protocols installed
  @retval Others       Protocol installation failed
**/
EFI_STATUS
EFIAPI
FajitaDisplayDxeEntry (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS  Status;
  EFI_HANDLE  hHandle = NULL;

  AsciiPrint ("Display: conservative mode - panel owned by ABL, backlight via DCS 0x51\n");

  Status = FajitaOpenDsiState ();
  if (EFI_ERROR (Status)) {
    //
    // Still install the protocols: brightness writes will return
    // EFI_NOT_READY, but the presence of the protocol is what the rest of the
    // firmware probes for.
    //
    AsciiPrint ("Display: DSI state unavailable, backlight will report not-ready\n");
  }

  Status = gBS->InstallMultipleProtocolInterfaces (
                  &hHandle,
                  &gQcomDisplayPwrCtrlProtocolGuid,
                  &mDisplayPwrCtrlProtocol,
                  &gEfiDisplayPowerStateProtocolGuid,
                  &mDisplayPowerProtocol,
                  NULL
                  );
  if (EFI_ERROR (Status)) {
    AsciiPrint ("Display: protocol install failed (0x%x)\n", (UINT32)Status);
    return Status;
  }

  AsciiPrint ("Display: gQcomDisplayPwrCtrlProtocolGuid installed\n");

  //
  // Apply the boot brightness once, so the panel and our cached value agree.
  //
  FajitaSetBacklightPercent (FAJITA_BACKLIGHT_DEFAULT_PCT);

  return EFI_SUCCESS;
}
