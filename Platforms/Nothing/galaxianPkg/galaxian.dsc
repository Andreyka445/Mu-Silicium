##
#  Copyright (c) 2011 - 2022, ARM Limited. All rights reserved.
#  Copyright (c) Microsoft Corporation.
#  SPDX-License-Identifier: BSD-2-Clause-Patent
##

[Defines]
  PLATFORM_NAME                  = galaxian
  PLATFORM_GUID                  = 43F0A375-DA35-4443-B4FD-9B19FDF46B7F
  PLATFORM_VERSION               = 0.1
  DSC_SPECIFICATION              = 0x00010005
  OUTPUT_DIRECTORY               = Build/galaxianPkg
  SUPPORTED_ARCHITECTURES        = AARCH64
  BUILD_TARGETS                  = RELEASE|DEBUG
  SKUID_IDENTIFIER               = DEFAULT
  FLASH_DEFINITION               = galaxianPkg/galaxian.fdf
  USE_CUSTOM_DISPLAY_DRIVER      = 0

!include MT6878Pkg/MT6878Pkg.dsc.inc

[PcdsFixedAtBuild]
  #
  # DDR Memory
  #
  gArmTokenSpaceGuid.PcdSystemMemoryBase|0x50F00000

  #
  # UEFI Stack
  #
  gArmPlatformTokenSpaceGuid.PcdCPUCoresStackBase|0x51100000
  gArmPlatformTokenSpaceGuid.PcdCPUCorePrimaryStackSize|0x40000

  #
  # SMBIOS
  #
  gSiliciumPkgTokenSpaceGuid.PcdSmbiosSystemManufacturer|"Nothing"
  gSiliciumPkgTokenSpaceGuid.PcdSmbiosSystemModel|"Phone (3a) Lite"
  gSiliciumPkgTokenSpaceGuid.PcdSmbiosSystemRetailModel|"galaxian"
  gSiliciumPkgTokenSpaceGuid.PcdSmbiosSystemRetailSku|"Nothing_Phone_3a_Lite"
  gSiliciumPkgTokenSpaceGuid.PcdSmbiosSystemBoardModel|"Phone (3a) Lite"

  #
  # Simple Frame Buffer (1080x2392 visible, stride = 1088 * 4)
  #
  gSiliciumPkgTokenSpaceGuid.PcdFrameBufferWidth|1088
  gSiliciumPkgTokenSpaceGuid.PcdFrameBufferHeight|2392
  gSiliciumPkgTokenSpaceGuid.PcdFrameBufferColorDepth|32

[LibraryClasses]
  #
  # Memory Libraries
  #
  MemoryMapLib|galaxianPkg/Library/MemoryMapLib/MemoryMapLib.inf
  KeypadDeviceLib|galaxianPkg/Library/KeypadDeviceLib/KeypadDeviceLib.inf
  UefiScsiLib|MdePkg/Library/UefiScsiLib/UefiScsiLib.inf
  MsdcImplLib|galaxianPkg/Library/MsdcImplLib/MsdcImplLib.inf

[Components]
  SiliciumPkg/Drivers/KeypadDeviceDxe/KeypadDeviceDxe.inf
  SiliciumPkg/Drivers/KeypadDxe/KeypadDxe.inf
  galaxianPkg/Drivers/MtkUfsHcDxe/MtkUfsHcDxe.inf
  MdeModulePkg/Bus/Ufs/UfsPassThruDxe/UfsPassThruDxe.inf
  MdeModulePkg/Bus/Scsi/ScsiBusDxe/ScsiBusDxe.inf
  MdeModulePkg/Bus/Scsi/ScsiDiskDxe/ScsiDiskDxe.inf
  MediaTekPkg/Drivers/MsdcDxe/MsdcDxe.inf
  MdeModulePkg/Bus/Sd/SdDxe/SdDxe.inf
  galaxianPkg/Drivers/MtkAcpiDxe/MtkAcpiDxe.inf
  galaxianPkg/Drivers/MtkUsbFnDxe/MtkUsbFnDxe.inf
  SiliciumPkg/Drivers/UsbMsdDxe/UsbMsdDxe.inf
  galaxianPkg/Applications/GalaxianInfo/GalaxianInfo.inf
