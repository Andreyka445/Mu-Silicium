#include <Uefi.h>
#include <Guid/Acpi.h>
#include <IndustryStandard/Acpi65.h>
#include <Protocol/BlockIo.h>
#include <Protocol/SimpleFileSystem.h>
#include <Protocol/EFIUsbMsd.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/IoLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/UefiApplicationEntryPoint.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>

STATIC
VOID
PrintSig (
  IN UINT32 Sig
  )
{
  CHAR16 Str[5];
  Str[0] = (CHAR16)(Sig & 0xFF);
  Str[1] = (CHAR16)((Sig >> 8) & 0xFF);
  Str[2] = (CHAR16)((Sig >> 16) & 0xFF);
  Str[3] = (CHAR16)((Sig >> 24) & 0xFF);
  Str[4] = L'\0';
  Print (L"%s", Str);
}

STATIC
VOID
DumpAcpi (
  IN EFI_SYSTEM_TABLE *SystemTable
  )
{
  UINTN                                           Index;
  EFI_ACPI_6_5_ROOT_SYSTEM_DESCRIPTION_POINTER   *Rsdp;
  EFI_ACPI_DESCRIPTION_HEADER                    *Xsdt;
  UINT64                                         *Entries;
  UINTN                                           EntryCount;

  Rsdp = NULL;
  for (Index = 0; Index < SystemTable->NumberOfTableEntries; Index++) {
    if (CompareGuid (&SystemTable->ConfigurationTable[Index].VendorGuid, &gEfiAcpi20TableGuid)) {
      Rsdp = SystemTable->ConfigurationTable[Index].VendorTable;
      break;
    }
  }

  if (Rsdp == NULL) {
    Print (L"ACPI 2.0 RSDP: NOT FOUND\r\n");
    return;
  }

  Print (L"ACPI RSDP: 0x%lx Rev=%u\r\n", (UINT64)(UINTN)Rsdp, Rsdp->Revision);
  Xsdt = (EFI_ACPI_DESCRIPTION_HEADER *)(UINTN)Rsdp->XsdtAddress;
  if (Xsdt == NULL || Xsdt->Length < sizeof (EFI_ACPI_DESCRIPTION_HEADER)) {
    Print (L"ACPI XSDT: INVALID\r\n");
    return;
  }

  EntryCount = (Xsdt->Length - sizeof (EFI_ACPI_DESCRIPTION_HEADER)) / sizeof (UINT64);
  Entries    = (UINT64 *)(Xsdt + 1);
  Print (L"XSDT tables (%u): ", (UINT32)EntryCount);
  for (Index = 0; Index < EntryCount; Index++) {
    EFI_ACPI_DESCRIPTION_HEADER *Hdr = (EFI_ACPI_DESCRIPTION_HEADER *)(UINTN)Entries[Index];
    if (Hdr != NULL) {
      PrintSig (Hdr->Signature);
      Print (L" ");
    }
  }
  Print (L"\r\n");
}

STATIC
VOID
DumpMemory (
  VOID
  )
{
  EFI_STATUS             Status;
  UINTN                  MapSize;
  EFI_MEMORY_DESCRIPTOR *Map;
  UINTN                  MapKey;
  UINTN                  DescSize;
  UINT32                 DescVer;
  UINTN                  Offset;
  UINT64                 UsablePages;
  UINT64                 MaxPages;
  EFI_PHYSICAL_ADDRESS   MaxBase;

  MapSize = 0;
  Map     = NULL;
  Status  = gBS->GetMemoryMap (&MapSize, Map, &MapKey, &DescSize, &DescVer);
  if (Status != EFI_BUFFER_TOO_SMALL) {
    Print (L"MemMap err: %r\r\n", Status);
    return;
  }

  MapSize += DescSize * 8;
  Map      = AllocatePool (MapSize);
  if (Map == NULL) {
    return;
  }

  Status = gBS->GetMemoryMap (&MapSize, Map, &MapKey, &DescSize, &DescVer);
  if (EFI_ERROR (Status)) {
    FreePool (Map);
    Print (L"MemMap err: %r\r\n", Status);
    return;
  }

  UsablePages = 0;
  MaxPages    = 0;
  MaxBase     = 0;
  for (Offset = 0; Offset < MapSize; Offset += DescSize) {
    EFI_MEMORY_DESCRIPTOR *Desc = (EFI_MEMORY_DESCRIPTOR *)((UINT8 *)Map + Offset);
    if (Desc->Type == EfiConventionalMemory ||
        Desc->Type == EfiBootServicesCode ||
        Desc->Type == EfiBootServicesData ||
        Desc->Type == EfiLoaderCode ||
        Desc->Type == EfiLoaderData) {
      UsablePages += Desc->NumberOfPages;
      if (Desc->Type == EfiConventionalMemory && Desc->NumberOfPages > MaxPages) {
        MaxPages = Desc->NumberOfPages;
        MaxBase  = Desc->PhysicalStart;
      }
    }
  }

  Print (
    L"RAM usable: %lu MB  largest free: %lu MB @ 0x%lx\r\n",
    (UsablePages * 4) / 1024,
    (MaxPages * 4) / 1024,
    MaxBase
    );
  FreePool (Map);
}

STATIC
VOID
DumpStorage (
  VOID
  )
{
  UINTN       BlkCount = 0;
  UINTN       FsCount  = 0;
  EFI_HANDLE *Handles  = NULL;

  if (!EFI_ERROR (gBS->LocateHandleBuffer (ByProtocol, &gEfiBlockIoProtocolGuid, NULL, &BlkCount, &Handles))) {
    FreePool (Handles);
  }
  Handles = NULL;
  if (!EFI_ERROR (gBS->LocateHandleBuffer (ByProtocol, &gEfiSimpleFileSystemProtocolGuid, NULL, &FsCount, &Handles))) {
    FreePool (Handles);
  }
  Print (L"Storage: BlockIo=%u  SimpleFs=%u\r\n", (UINT32)BlkCount, (UINT32)FsCount);
}

STATIC
VOID
RunUsbMassStorage (
  VOID
  )
{
  EFI_STATUS            Status;
  EFI_USB_MSD_PROTOCOL *UsbMsd;
  EFI_HANDLE           *Handles = NULL;
  UINTN                 Count   = 0;
  UINTN                 Index;
  EFI_BLOCK_IO_PROTOCOL *SdBlkIo = NULL;
  EFI_INPUT_KEY         Key;
  UINT32                Iter = 0;
  UINT32                LastConf = 0xFFFFFFFFU;

  Status = gBS->LocateProtocol (&gEfiUsbMsdProtocolGuid, NULL, (VOID **)&UsbMsd);
  if (EFI_ERROR (Status)) {
    Print (L"UsbMsd protocol not found: %r\r\n", Status);
    return;
  }

  // Find raw microSD BlockIo (512-byte blocks, non-partition, media present)
  Status = gBS->LocateHandleBuffer (ByProtocol, &gEfiBlockIoProtocolGuid, NULL, &Count, &Handles);
  if (!EFI_ERROR (Status)) {
    for (Index = 0; Index < Count; Index++) {
      EFI_BLOCK_IO_PROTOCOL *BlkIo = NULL;
      if (!EFI_ERROR (gBS->HandleProtocol (Handles[Index], &gEfiBlockIoProtocolGuid, (VOID **)&BlkIo)) &&
          BlkIo->Media != NULL &&
          BlkIo->Media->MediaPresent &&
          !BlkIo->Media->LogicalPartition &&
          BlkIo->Media->BlockSize == 512) {
        SdBlkIo = BlkIo;
        break;
      }
    }
    FreePool (Handles);
  }

  if (SdBlkIo == NULL) {
    Print (L"microSD raw BlockIo not found!\r\n");
    return;
  }

  Status = UsbMsd->AssignBlkIoHandle (UsbMsd, SdBlkIo, 0);
  Print (L"Assign microSD LUN0: %r\r\n", Status);
  if (EFI_ERROR (Status)) {
    return;
  }

  Status = UsbMsd->StartDevice (UsbMsd);
  Print (L"StartDevice: %r\r\n", Status);
  if (EFI_ERROR (Status)) {
    return;
  }

  Print (
    L"USB MSD active! STS1=%08x STS2=%08x PWR=%08x\r\n",
    MmioRead32 (0x11203E10UL),
    MmioRead32 (0x11203E14UL),
    MmioRead32 (0x11203404UL)
    );
  Print (
    L"PHY: DTM0=%08x DTM1=%08x U2C=%08x OP=%08x\r\n",
    MmioRead32 (0x11F40368UL),
    MmioRead32 (0x11F4036CUL),
    MmioRead32 (0x11203E50UL),
    MmioRead32 (0x11203460UL)
    );
  Print (L"Connect USB cable to PC. Press [Vol Up] to exit.\r\n");

  while (TRUE) {
    UsbMsd->EventHandler (UsbMsd);

    if ((Iter++ & 0xFFFFU) == 0) {
      UINT32 Conf = MmioRead32 (0x11201800UL);
      if (Conf != LastConf) {
        LastConf = Conf;
        Print (
          L"USB: CONF=%08x EP0=%08x TX1=%08x RX1=%08x\r\n",
          Conf,
          MmioRead32 (0x11201100UL),
          MmioRead32 (0x11201110UL),
          MmioRead32 (0x11201210UL)
          );
      }
    }

    if (!EFI_ERROR (gST->ConIn->ReadKeyStroke (gST->ConIn, &Key))) {
      if (Key.ScanCode == SCAN_UP) {
        break;
      }
    }
  }

  UsbMsd->StopDevice (UsbMsd);
  Print (L"USB MSD stopped.\r\n");
}

EFI_STATUS
EFIAPI
UefiMain (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE *SystemTable
  )
{
  UINTN         EventIndex;
  EFI_INPUT_KEY Key;

  gST->ConOut->ClearScreen (gST->ConOut);
  Print (L"\r\n\r\n\r\n\r\n\r\n\r\n");
  Print (L"=== GalaxianInfo (MT6878) ===\r\n");
  Print (L"BOOTAA64.EFI loaded OK!\r\n\r\n");

  DumpAcpi (SystemTable);
  DumpMemory ();
  DumpStorage ();

  Print (L"\r\n[Vol Down] Start USB Mass Storage (microSD)\r\n");
  Print (L"[Power/Vol Up] Return to Boot Manager\r\n");

  gBS->WaitForEvent (1, &gST->ConIn->WaitForKey, &EventIndex);
  gST->ConIn->ReadKeyStroke (gST->ConIn, &Key);

  if (Key.ScanCode == SCAN_DOWN) {
    RunUsbMassStorage ();
    Print (L"\r\nPress any key to return...\r\n");
    gBS->WaitForEvent (1, &gST->ConIn->WaitForKey, &EventIndex);
    gST->ConIn->ReadKeyStroke (gST->ConIn, &Key);
  }

  return EFI_SUCCESS;
}
