#
# Build glue for the Qualcomm charger / thermal stack.
#
# Everything under sdm845Pkg/QualcommPort/QcomPkg is vendored verbatim from
# boot_images (xbl2nd) QcomPkg.  This file only maps Qualcomm's library classes
# onto our DSC and registers the drivers in [Components]; it contains no
# algorithm of its own.
#
# Deviations from Qualcomm's own NapaliShared.dsc.inc are marked "PORT NOTE"
# and are all forced by the fact that we build against edk2 master instead of
# the boot_images XBLCore.
#

[BuildOptions.common]
  #
  # These sources are Qualcomm's and are copied verbatim -- we do not fix their
  # warnings.  boot_images builds them without -Werror; EDK2 turns the whole set
  # on, so silence the classes this code actually trips instead of touching it.
  #
  GCC:*_*_AARCH64_CC_FLAGS = -Wno-pointer-to-int-cast -Wno-int-to-pointer-cast -Wno-unused-but-set-variable -Wno-unused-function -Wno-unused-value -Wno-unused-parameter -Wno-unused-const-variable -Wno-misleading-indentation -Wno-implicit-fallthrough -Wno-implicit-function-declaration -Wno-stringop-overflow -Wno-stringop-truncation -Wno-address -Wno-array-bounds -Wno-format -Wno-maybe-uninitialized -Wno-parentheses -Wno-sign-compare -Wno-cast-function-type -Wno-missing-braces -Wno-builtin-declaration-mismatch -Wno-restrict -Wno-shift-count-overflow

[Packages]
  #
  # ChargerPortPkg is listed at platform level so that *every* module gets
  #   -I sdm845Pkg/QualcommPort/ChargerPortPkg/Include   (compat headers)
  #   -I sdm845Pkg/QualcommPort/QcomPkg                  (boot_images <Include/...>)
  # without editing a single vendored .inf.  QcomPkg itself is deliberately NOT
  # listed here: modules pick its include tree up through their own
  # [Packages] entry, exactly as in boot_images.
  #
  ChargerPortPkg/ChargerPortPkg.dec
  #
  # PORT NOTE: Qualcomm's buildex.py gives every module the include tree of
  # every declared package; vanilla EDK2 only merges the *module's* [Packages]
  # (plus these platform ones).  QcomChargerDxeLA.inf does not list ArmPkg, yet
  # QcomPkg/Include/Library/UefiCfgLib.h includes <Library/ArmLib.h>, and
  # SmemTargetLib includes "msmhwiobase.h" from SDM845Pkg/Include.  Listing the
  # packages here restores the buildex behaviour without touching any .inf.
  #
  ArmPkg/ArmPkg.dec
  QcomPkg/SDM845Pkg/SDM845Pkg.dec

[LibraryClasses.common]
  #
  # Charger stack (mirrors SDM845Pkg/LA/NapaliShared.dsc.inc lines 80-167)
  #
  ChargerLib|QcomPkg/Library/ChargerLib/ChargerLibLA.inf
  ParserLib|QcomPkg/Library/ParserLib/ParserLib.inf
  QcomLib|QcomPkg/Library/QcomLib/QcomLib.inf
  QcomBaseLib|QcomPkg/Library/QcomBaseLib/QcomBaseLib.inf
  QcomUtilsLib|QcomPkg/Library/QcomUtilsLib/QcomUtilsLib.inf
  BMPLib|QcomPkg/Library/BMPLib/BMPLib.inf
  GuidedFvLib|QcomPkg/Library/GuidedFvLib/GuidedFvLib.inf
  FuseControlLib|QcomPkg/Library/FuseControlLib/FuseControlLib.inf
  ULogApiLib|QcomPkg/Library/ULogApiLib/ULogApiLib.inf
  ProcLib|QcomPkg/Library/ProcLib/ProcLib.inf
  SmemLib|QcomPkg/Library/SmemLib/build/SmemLibXBLCore.inf
  SmemTargetLib|QcomPkg/SDM845Pkg/Library/SmemTargetLib/SmemTargetLib.inf
  #
  # PORT NOTE: Qualcomm LA maps BootConfigLib to the Null instance
  # (NapaliShared.dsc.inc:80).  Sourcing the real SDM845Pkg/Library/
  # BootConfigLib instead reads the UFS/eMMC boot device through a Qualcomm
  # boot-config API we do not have; stay with the Null instance they ship for
  # UEFI and keep the real one vendored for later.
  #
  BootConfigLib|QcomPkg/Library/NullLibs/BootConfigLibNull/BootConfigLibNull.inf

  #
  # PORT NOTE: Qualcomm LA maps PrintLib to PrintShLib, which fetches the print
  # buffer from a UefiInfoBlk HOB that only their XBLCore publishes.  We keep
  # MdePkg BasePrintLib (already global) and do not use PrintShLib.
  #

  UncachedMemoryAllocationLib|ChargerPortPkg/Library/UncachedMemoryAllocationLib/UncachedMemoryAllocationLib.inf
  #
  # PORT NOTE: QcomUtilsLib wants EfiFileLib.  edk2 deleted the instance (with
  # the Ebl/IntelFrameworkPkg stack) long after the Qualcomm sources were
  # written; ChargerPortPkg/Library/EfiFileLib re-implements the file-system
  # half of the contract.  See EfiFileLib.c.
  #
  EfiFileLib|ChargerPortPkg/Library/EfiFileLib/EfiFileLib.inf
  #
  # The Qualcomm sources use the POSIX string/stdio API (ChargerLibCommon.c has
  # #include <string.h>).  boot_images answers that with its own musl snapshot,
  # which also populates QcomPkg.dec's [Includes] (musl/include, musl/arch/
  # aarch64).  Map the class and force it into the charger images with NULL|
  # below, exactly like NapaliShared.dsc.inc:67-68 does for the whole platform.
  #
  MuslLib|QcomPkg/Library/MuslLib/MuslLib.inf

[PcdsFixedAtBuild.common]
  #
  # SMEM window, taken verbatim from
  # SDM845Pkg/Devices/OnePlus/enchilada/Core.dsc:115-119 (same SoC, same value
  # QcomPkg/SDM845Pkg/Common/Common.dsc.inc:149 uses).
  #
  gQcomTokenSpaceGuid.PcdSmemBaseAddress|0x86000000
  gQcomTokenSpaceGuid.PcdSmemSize|0x00200000
  gQcomTokenSpaceGuid.PcdSmemInformation|0x00000005

  #
  # Charger task / charger app gating, as in NapaliShared.dsc.inc:677.
  #
  gQcomTokenSpaceGuid.PcdChargerTaskSupported|FALSE

  #
  # QcomLib declares these two (QcomLib.inf [Pcd]) for LoadDebugFv(), which the
  # charger never calls.  They must be pinned to a fixed build mode, otherwise
  # EDK2 generates dynamic-mode accessors that the platform never defines.
  #
  gEmbeddedTokenSpaceGuid.PcdEmbeddedFdBaseAddress|0x0
  gEmbeddedTokenSpaceGuid.PcdEmbeddedFdSize|0x0

[Components.common]
  #
  # Charger extended driver (produces gChargerExProtocolGuid).
  # Depex is TRUE; it only LocateProtocol()s at runtime.
  #
  QcomPkg/Drivers/ChargerExDxe/ChargerExDxe.inf {
    <LibraryClasses>
      NULL|QcomPkg/Library/MuslLib/MuslLib.inf
      NULL|ChargerPortPkg/Library/BaseLibCompat/BaseLibCompat.inf
      NULL|ChargerPortPkg/Library/UefiCfgExtLib/UefiCfgExtLib.inf
      NULL|ChargerPortPkg/Library/SerialPortExtLib/SerialPortExtLib.inf
  }

  #
  # Charger driver, LA variant (produces gQcomChargerProtocolGuid).
  # FILE_GUID matches the factory QcomChargerDxeLA image.
  #
  QcomPkg/Drivers/QcomChargerDxe/QcomChargerDxeLA.inf {
    <LibraryClasses>
      NULL|QcomPkg/Library/MuslLib/MuslLib.inf
      NULL|ChargerPortPkg/Library/BaseLibCompat/BaseLibCompat.inf
      NULL|ChargerPortPkg/Library/UefiCfgExtLib/UefiCfgExtLib.inf
      NULL|ChargerPortPkg/Library/SerialPortExtLib/SerialPortExtLib.inf
  }

  #
  # LimitsDxe: no source in boot_images, shipped as the AArch64 binary that
  # Qualcomm ships (same treatment as sdm845Pkg/Binary).  Not registered here
  # because a [Binaries] module only needs to appear in the FDF.
  #

!ifdef $(QCOM_THERMAL_DAL)
  #
  # AdcDxe / TsensDxe compile only with the full Qualcomm DAL stack
  # (DALModEnvLib + DALFwkLib + DALCommonLib + SDM845Pkg/Settings/DALConfig +
  # PmicApiLib + SPMIApiLib + TsensHwLib).  See CHARGER_PORT.md for the
  # missing-dependency list; enable this only after that stack is vendored.
  #
  QcomPkg/Drivers/AdcDxe/AdcDxe.inf {
    <LibraryClasses>
      AdcCoreLib|QcomPkg/Library/AdcLib/build/AdcCoreLib.inf
      DALModEnvLib|QcomPkg/Library/DALModEnvLib/DALModEnvLib.inf
      DALFwkLib|QcomPkg/Library/DALFwkLib/DALFwkLib.inf
      SPMIApiLib|QcomPkg/Library/SPMIApiLib/SPMIApiLib.inf
      PmicApiLib|QcomPkg/Library/PmicApiLib/PmicApiLib.inf
  }
  QcomPkg/Drivers/TsensDxe/TsensDxe.inf {
    <LibraryClasses>
      TsensCoreLib|QcomPkg/Library/TsensLib/TsensCoreLib.inf
      TsensHwLib|QcomPkg/Library/TsensLib/hw/v2/TsensHwLib.inf
      DALModEnvLib|QcomPkg/Library/DALModEnvLib/DALModEnvLib.inf
  }
!endif
