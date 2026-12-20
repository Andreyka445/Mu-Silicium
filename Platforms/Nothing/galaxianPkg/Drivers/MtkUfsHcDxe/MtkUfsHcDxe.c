/** @file
  MediaTek MT6878 UFS Host Controller Protocol DXE driver.

  Exposes EDKII_UFS_HOST_CONTROLLER_PROTOCOL for UFSHCI at 0x112B0000
  so that MdeModulePkg UfsPassThruDxe can bind and enumerate UFS LUNs.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Library/ArmSmcLib.h>
#include <Library/BaseLib.h>
#include <Library/TimerLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/CacheMaintenanceLib.h>
#include <Library/DebugLib.h>
#include <Library/DevicePathLib.h>
#include <Library/IoLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Protocol/Cpu.h>
#include <Protocol/DevicePath.h>
#include <Library/UefiLib.h>
#include <Protocol/UfsHostController.h>
#include <Protocol/UfsHostControllerPlatform.h>

#define MT6878_UFS_HC_BASE  0x112B0000ULL
#define MT6878_UFS_HC_SIZE  0x2300ULL

#define UFS_HC_VER_OFFSET     0x08ULL
#define UFS_HC_IS_OFFSET      0x20ULL
#define UFS_HC_HCS_OFFSET     0x30ULL
#define UFS_HC_HCE_OFFSET     0x34ULL
#define UFS_HC_UECPA_OFFSET   0x38ULL
#define UFS_HC_UTRLBA_OFFSET  0x50ULL
#define UFS_HC_HCE_ENABLE     BIT0
#define UFS_HC_HCS_DP         BIT0

#define REG_UFS_XOUFS_CTRL     0x140ULL
#define REG_UFS_REFCLK_CTRL    0x144ULL
#define REFCLK_RELEASE         0x0U
#define REFCLK_REQUEST         BIT0
#define REFCLK_ACK             BIT1
#define REFCLK_REQ_TIMEOUT_US  3000U

#define MTK_SIP_UFS_CONTROL               0xC2000276ULL
#define UFS_MTK_SIP_VA09_PWR_CTRL         BIT0
#define UFS_MTK_SIP_DEVICE_RESET          BIT1
#define UFS_MTK_SIP_REF_CLK_NOTIFICATION  BIT3

#define UFS_PRE_CHANGE   0U
#define UFS_POST_CHANGE  1U

#define UFS_UIC_DME_SET            0x02U
#define PA_LOCAL_TX_LCC_ENABLE     0x155EU
#define VS_SAVEPOWERCONTROL        0xD0A6U

STATIC UINT32   mBootHcs    = 0;
STATIC UINT32   mBootHce    = 0;
STATIC UINT32   mBootIs     = 0;
STATIC UINT32   mBootUecpa  = 0;
STATIC UINT32   mBootUtrlba = 0;
STATIC EDKII_UFS_HC_PLATFORM_PROTOCOL  mMtkUfsHcPlatform;

typedef struct {
  VENDOR_DEVICE_PATH        Vendor;
  EFI_DEVICE_PATH_PROTOCOL  End;
} MTK_UFS_DEVICE_PATH;

typedef struct {
  EDKII_UFS_HOST_CONTROLLER_OPERATION  Operation;
  VOID                                 *HostAddress;
  UINTN                                NumberOfBytes;
} MTK_UFS_MAP_INFO;

STATIC EFI_CPU_ARCH_PROTOCOL  *mCpu = NULL;

STATIC MTK_UFS_DEVICE_PATH  mUfsDevicePath = {
  {
    {
      HARDWARE_DEVICE_PATH,
      HW_VENDOR_DP,
      {
        (UINT8)(sizeof (VENDOR_DEVICE_PATH)),
        (UINT8)((sizeof (VENDOR_DEVICE_PATH)) >> 8)
      }
    },
    { 0x8F2C4A91, 0x6D3E, 0x4B75, { 0xA1, 0x24, 0x5E, 0x9B, 0x7C, 0x3D, 0x80, 0x12 } }
  },
  {
    END_DEVICE_PATH_TYPE,
    END_ENTIRE_DEVICE_PATH_SUBTYPE,
    {
      (UINT8)(END_DEVICE_PATH_LENGTH),
      (UINT8)(END_DEVICE_PATH_LENGTH >> 8)
    }
  }
};

STATIC
EFI_STATUS
EFIAPI
MtkUfsHcGetMmioBar (
  IN  EDKII_UFS_HOST_CONTROLLER_PROTOCOL  *This,
  OUT UINTN                               *MmioBar
  )
{
  if ((This == NULL) || (MmioBar == NULL)) {
    return EFI_INVALID_PARAMETER;
  }

  *MmioBar = (UINTN)MT6878_UFS_HC_BASE;
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
MtkUfsHcAllocateBuffer (
  IN  EDKII_UFS_HOST_CONTROLLER_PROTOCOL  *This,
  IN  EFI_ALLOCATE_TYPE                   Type,
  IN  EFI_MEMORY_TYPE                     MemoryType,
  IN  UINTN                               Pages,
  OUT VOID                                **HostAddress,
  IN  UINT64                              Attributes
  )
{
  EFI_STATUS            Status;
  EFI_PHYSICAL_ADDRESS  Address;

  if ((This == NULL) || (HostAddress == NULL) || (Pages == 0)) {
    return EFI_INVALID_PARAMETER;
  }

  if ((Attributes & ~(EFI_MEMORY_WC | EFI_MEMORY_WB)) != 0) {
    return EFI_UNSUPPORTED;
  }

  if ((MemoryType != EfiBootServicesData) && (MemoryType != EfiRuntimeServicesData)) {
    return EFI_INVALID_PARAMETER;
  }

  Address = 0xFFFFFFFFULL;
  Status  = gBS->AllocatePages (AllocateMaxAddress, MemoryType, Pages, &Address);
  if (EFI_ERROR (Status)) {
    Status = gBS->AllocatePages (AllocateAnyPages, MemoryType, Pages, &Address);
    if (EFI_ERROR (Status)) {
      return Status;
    }
  }

  WriteBackInvalidateDataCacheRange ((VOID *)(UINTN)Address, EFI_PAGES_TO_SIZE (Pages));

  if (mCpu != NULL) {
    mCpu->SetMemoryAttributes (mCpu, Address, EFI_PAGES_TO_SIZE (Pages), EFI_MEMORY_UC);
  }

  *HostAddress = (VOID *)(UINTN)Address;
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
MtkUfsHcFreeBuffer (
  IN EDKII_UFS_HOST_CONTROLLER_PROTOCOL  *This,
  IN UINTN                               Pages,
  IN VOID                                *HostAddress
  )
{
  if ((This == NULL) || (HostAddress == NULL) || (Pages == 0)) {
    return EFI_INVALID_PARAMETER;
  }

  if (mCpu != NULL) {
    mCpu->SetMemoryAttributes (
            mCpu,
            (EFI_PHYSICAL_ADDRESS)(UINTN)HostAddress,
            EFI_PAGES_TO_SIZE (Pages),
            EFI_MEMORY_WB
            );
  }

  return gBS->FreePages ((EFI_PHYSICAL_ADDRESS)(UINTN)HostAddress, Pages);
}

STATIC
EFI_STATUS
EFIAPI
MtkUfsHcMap (
  IN     EDKII_UFS_HOST_CONTROLLER_PROTOCOL   *This,
  IN     EDKII_UFS_HOST_CONTROLLER_OPERATION  Operation,
  IN     VOID                                 *HostAddress,
  IN OUT UINTN                                *NumberOfBytes,
  OUT    EFI_PHYSICAL_ADDRESS                 *DeviceAddress,
  OUT    VOID                                 **Mapping
  )
{
  MTK_UFS_MAP_INFO  *MapInfo;

  if ((This == NULL) || (HostAddress == NULL) || (NumberOfBytes == NULL) ||
      (DeviceAddress == NULL) || (Mapping == NULL))
  {
    return EFI_INVALID_PARAMETER;
  }

  MapInfo = AllocatePool (sizeof (MTK_UFS_MAP_INFO));
  if (MapInfo == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }

  MapInfo->Operation     = Operation;
  MapInfo->HostAddress   = HostAddress;
  MapInfo->NumberOfBytes = *NumberOfBytes;

  if (Operation == EdkiiUfsHcOperationBusMasterRead) {
    WriteBackInvalidateDataCacheRange (HostAddress, *NumberOfBytes);
  } else if (Operation == EdkiiUfsHcOperationBusMasterWrite) {
    InvalidateDataCacheRange (HostAddress, *NumberOfBytes);
  } else if (Operation == EdkiiUfsHcOperationBusMasterCommonBuffer) {
    WriteBackInvalidateDataCacheRange (HostAddress, *NumberOfBytes);
  } else {
    FreePool (MapInfo);
    return EFI_INVALID_PARAMETER;
  }

  MemoryFence ();

  *DeviceAddress = (EFI_PHYSICAL_ADDRESS)(UINTN)HostAddress;
  *Mapping       = MapInfo;
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
MtkUfsHcUnmap (
  IN EDKII_UFS_HOST_CONTROLLER_PROTOCOL  *This,
  IN VOID                                *Mapping
  )
{
  MTK_UFS_MAP_INFO  *MapInfo;

  if ((This == NULL) || (Mapping == NULL)) {
    return EFI_INVALID_PARAMETER;
  }

  MapInfo = (MTK_UFS_MAP_INFO *)Mapping;

  if (MapInfo->Operation == EdkiiUfsHcOperationBusMasterWrite) {
    InvalidateDataCacheRange (MapInfo->HostAddress, MapInfo->NumberOfBytes);
  }

  MemoryFence ();
  FreePool (MapInfo);
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
MtkUfsHcFlush (
  IN EDKII_UFS_HOST_CONTROLLER_PROTOCOL  *This
  )
{
  if (This == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  MemoryFence ();
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
MtkUfsHcRead (
  IN     EDKII_UFS_HOST_CONTROLLER_PROTOCOL        *This,
  IN     EDKII_UFS_HOST_CONTROLLER_PROTOCOL_WIDTH  Width,
  IN     UINT64                                    Offset,
  IN     UINTN                                     Count,
  IN OUT VOID                                      *Buffer
  )
{
  UINTN  ElemSize;
  UINTN  Index;
  UINTN  Addr;

  if ((This == NULL) || (Buffer == NULL) || (Width >= EfiUfsHcWidthMaximum)) {
    return EFI_INVALID_PARAMETER;
  }

  ElemSize = (UINTN)(1U << Width);
  if ((Offset + (UINT64)Count * ElemSize) > MT6878_UFS_HC_SIZE) {
    return EFI_UNSUPPORTED;
  }

  Addr = (UINTN)(MT6878_UFS_HC_BASE + Offset);

  for (Index = 0; Index < Count; Index++) {
    switch (Width) {
      case EfiUfsHcWidthUint8:
        ((UINT8 *)Buffer)[Index] = MmioRead8 (Addr + Index);
        break;
      case EfiUfsHcWidthUint16:
        ((UINT16 *)Buffer)[Index] = MmioRead16 (Addr + Index * 2);
        break;
      case EfiUfsHcWidthUint32:
        ((UINT32 *)Buffer)[Index] = MmioRead32 (Addr + Index * 4);
        break;
      case EfiUfsHcWidthUint64:
        ((UINT64 *)Buffer)[Index] = MmioRead64 (Addr + Index * 8);
        break;
      default:
        return EFI_INVALID_PARAMETER;
    }
  }

  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
MtkUfsHcWrite (
  IN     EDKII_UFS_HOST_CONTROLLER_PROTOCOL        *This,
  IN     EDKII_UFS_HOST_CONTROLLER_PROTOCOL_WIDTH  Width,
  IN     UINT64                                    Offset,
  IN     UINTN                                     Count,
  IN OUT VOID                                      *Buffer
  )
{
  UINTN  ElemSize;
  UINTN  Index;
  UINTN  Addr;

  if ((This == NULL) || (Buffer == NULL) || (Width >= EfiUfsHcWidthMaximum)) {
    return EFI_INVALID_PARAMETER;
  }

  ElemSize = (UINTN)(1U << Width);
  if ((Offset + (UINT64)Count * ElemSize) > MT6878_UFS_HC_SIZE) {
    return EFI_UNSUPPORTED;
  }

  Addr = (UINTN)(MT6878_UFS_HC_BASE + Offset);

  for (Index = 0; Index < Count; Index++) {
    switch (Width) {
      case EfiUfsHcWidthUint8:
        MmioWrite8 (Addr + Index, ((UINT8 *)Buffer)[Index]);
        break;
      case EfiUfsHcWidthUint16:
        MmioWrite16 (Addr + Index * 2, ((UINT16 *)Buffer)[Index]);
        break;
      case EfiUfsHcWidthUint32:
        MmioWrite32 (Addr + Index * 4, ((UINT32 *)Buffer)[Index]);
        break;
      case EfiUfsHcWidthUint64:
        MmioWrite64 (Addr + Index * 8, ((UINT64 *)Buffer)[Index]);
        break;
      default:
        return EFI_INVALID_PARAMETER;
    }
  }

  MemoryFence ();
  return EFI_SUCCESS;
}

STATIC EDKII_UFS_HOST_CONTROLLER_PROTOCOL  mMtkUfsHcProtocol = {
  MtkUfsHcGetMmioBar,
  MtkUfsHcAllocateBuffer,
  MtkUfsHcFreeBuffer,
  MtkUfsHcMap,
  MtkUfsHcUnmap,
  MtkUfsHcFlush,
  MtkUfsHcRead,
  MtkUfsHcWrite
};

STATIC
UINTN
MtkUfsSmcCall (
  IN UINTN  Cmd,
  IN UINTN  Arg1,
  IN UINTN  Arg2
  )
{
  ARM_SMC_ARGS  Args;

  ZeroMem (&Args, sizeof (Args));
  Args.Arg0 = MTK_SIP_UFS_CONTROL;
  Args.Arg1 = Cmd;
  Args.Arg2 = Arg1;
  Args.Arg3 = Arg2;
  ArmCallSmc (&Args);
  return Args.Arg0;
}

STATIC
BOOLEAN
MtkUfsRefClkEnable (
  OUT UINT32  *RefClkReg,
  OUT UINTN   *SmcPreRes,
  OUT UINTN   *SmcPostRes
  )
{
  UINT32   Val;
  UINT32   Elapsed;
  BOOLEAN  AckOk;

  *SmcPreRes = MtkUfsSmcCall (UFS_MTK_SIP_REF_CLK_NOTIFICATION, 1, UFS_PRE_CHANGE);
  MmioWrite32 ((UINTN)(MT6878_UFS_HC_BASE + REG_UFS_REFCLK_CTRL), REFCLK_REQUEST);
  MemoryFence ();

  AckOk   = FALSE;
  Val     = 0;
  Elapsed = 0;
  while (Elapsed < REFCLK_REQ_TIMEOUT_US) {
    Val = MmioRead32 ((UINTN)(MT6878_UFS_HC_BASE + REG_UFS_REFCLK_CTRL));
    if (((Val & REFCLK_ACK) >> 1) == (Val & REFCLK_REQUEST)) {
      AckOk = TRUE;
      break;
    }

    MicroSecondDelay (100);
    Elapsed += 100;
  }

  *RefClkReg = Val;
  if (AckOk) {
    MicroSecondDelay (32);
    *SmcPostRes = MtkUfsSmcCall (UFS_MTK_SIP_REF_CLK_NOTIFICATION, 1, UFS_POST_CHANGE);
  } else {
    *SmcPostRes = MtkUfsSmcCall (UFS_MTK_SIP_REF_CLK_NOTIFICATION, 0, UFS_POST_CHANGE);
  }

  return AckOk;
}

STATIC
VOID
MtkUfsDeviceReset (
  OUT UINTN  *RstLowRes,
  OUT UINTN  *RstHighRes
  )
{
  *RstLowRes = MtkUfsSmcCall (UFS_MTK_SIP_DEVICE_RESET, 0, 0);
  MicroSecondDelay (20);
  *RstHighRes = MtkUfsSmcCall (UFS_MTK_SIP_DEVICE_RESET, 1, 0);
  MicroSecondDelay (15000);
}

STATIC
EFI_STATUS
EFIAPI
MtkUfsHcPlatformCallback (
  IN     EFI_HANDLE                            ControllerHandle,
  IN     EDKII_UFS_HC_PLATFORM_CALLBACK_PHASE  CallbackPhase,
  IN OUT VOID                                  *CallbackData
  )
{
  UINT32                        RefClkReg;
  UINTN                         SmcPre;
  UINTN                         SmcPost;
  UINTN                         RstLow;
  UINTN                         RstHigh;
  EDKII_UFS_HC_DRIVER_INTERFACE *UfsHcIf;
  EDKII_UIC_COMMAND             UicCmd;

  if (CallbackPhase == EdkiiUfsHcPreHce) {
    if (!mMtkUfsHcPlatform.SkipHceReenable) {
      (VOID)MtkUfsRefClkEnable (&RefClkReg, &SmcPre, &SmcPost);
      MmioOr32 ((UINTN)(MT6878_UFS_HC_BASE + REG_UFS_XOUFS_CTRL), 0x80U);
      MemoryFence ();
      MtkUfsDeviceReset (&RstLow, &RstHigh);
    }
  } else if (CallbackPhase == EdkiiUfsHcPreLinkStartup) {
    UfsHcIf = (EDKII_UFS_HC_DRIVER_INTERFACE *)CallbackData;
    if ((UfsHcIf != NULL) && (UfsHcIf->UfsExecUicCommand != NULL)) {
      ZeroMem (&UicCmd, sizeof (UicCmd));
      UicCmd.Opcode = UFS_UIC_DME_SET;
      UicCmd.Arg1   = (PA_LOCAL_TX_LCC_ENABLE << 16);
      UicCmd.Arg2   = 0;
      UicCmd.Arg3   = 0;
      (VOID)UfsHcIf->UfsExecUicCommand (UfsHcIf, &UicCmd);
    }
  }

  return EFI_SUCCESS;
}

STATIC EDKII_UFS_HC_PLATFORM_PROTOCOL  mMtkUfsHcPlatform = {
  EDKII_UFS_HC_PLATFORM_PROTOCOL_VERSION,
  NULL,
  MtkUfsHcPlatformCallback,
  EdkiiUfsCardRefClkFreqObsolete,
  FALSE,
  FALSE
};

EFI_STATUS
EFIAPI
MtkUfsHcDxeInitialize (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS  Status;
  EFI_HANDLE  ControllerHandle;
  UINT32      Version;

  Status = gBS->LocateProtocol (&gEfiCpuArchProtocolGuid, NULL, (VOID **)&mCpu);
  if (EFI_ERROR (Status)) {
    mCpu = NULL;
  }

  Version = MmioRead32 ((UINTN)(MT6878_UFS_HC_BASE + UFS_HC_VER_OFFSET));
  if ((Version == 0) || (Version == 0xFFFFFFFFU)) {
    DEBUG ((DEBUG_ERROR, "MtkUfsHcDxe: invalid UFSHCI VER=0x%08x\n", Version));
    return EFI_DEVICE_ERROR;
  }

  mBootIs     = MmioRead32 ((UINTN)(MT6878_UFS_HC_BASE + UFS_HC_IS_OFFSET));
  mBootHcs    = MmioRead32 ((UINTN)(MT6878_UFS_HC_BASE + UFS_HC_HCS_OFFSET));
  mBootHce    = MmioRead32 ((UINTN)(MT6878_UFS_HC_BASE + UFS_HC_HCE_OFFSET));
  mBootUecpa  = MmioRead32 ((UINTN)(MT6878_UFS_HC_BASE + UFS_HC_UECPA_OFFSET));
  mBootUtrlba = MmioRead32 ((UINTN)(MT6878_UFS_HC_BASE + UFS_HC_UTRLBA_OFFSET));

  if (((mBootHce & UFS_HC_HCE_ENABLE) != 0) && ((mBootHcs & UFS_HC_HCS_DP) != 0)) {
    mMtkUfsHcPlatform.SkipHceReenable = TRUE;
    mMtkUfsHcPlatform.SkipLinkStartup = TRUE;
  }

  ControllerHandle = NULL;
  Status = gBS->InstallMultipleProtocolInterfaces (
                  &ControllerHandle,
                  &gEfiDevicePathProtocolGuid,
                  &mUfsDevicePath,
                  &gEdkiiUfsHostControllerProtocolGuid,
                  &mMtkUfsHcProtocol,
                  &gEdkiiUfsHcPlatformProtocolGuid,
                  &mMtkUfsHcPlatform,
                  NULL
                  );
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "MtkUfsHcDxe: failed to install protocols: %r\n", Status));
  }

  return Status;
}
