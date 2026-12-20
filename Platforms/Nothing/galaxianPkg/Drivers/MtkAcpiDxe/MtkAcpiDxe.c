#include <Uefi.h>
#include <IndustryStandard/Acpi65.h>
#include <Protocol/AcpiTable.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/UefiBootServicesTableLib.h>

#define MT6878_OEM_TABLE_ID   SIGNATURE_64 ('M', 'T', '6', '8', '7', '8', ' ', ' ')
#define MT6878_OEM_REV        0x00006878
#define MT6878_CREATOR_ID     SIGNATURE_32 ('M', 'U', 'S', 'I')
#define MT6878_CREATOR_REV    0x00000001

#define MT6878_GICD_BASE      0x0C000000ULL
#define MT6878_GICR_BASE      0x0C040000ULL
#define MT6878_GICR_SIZE      0x00200000U
#define MT6878_GICR_STRIDE    0x00020000ULL

#define MT6878_PPI_PMU_GSIV   23
#define MT6878_PPI_VGIC_GSIV  25
#define MT6878_TIMER_SEC_GSIV 29
#define MT6878_TIMER_NS_GSIV  30
#define MT6878_TIMER_VT_GSIV  27
#define MT6878_TIMER_HYP_GSIV 26

STATIC CONST UINT64 mCpuMpidrs[8] = {
  0x000, 0x001, 0x002, 0x003,
  0x100, 0x101, 0x102, 0x103
};

#pragma pack (1)
typedef struct {
  EFI_ACPI_DESCRIPTION_HEADER Header;
  UINT8                       Aml[7];
} MT6878_DSDT_TABLE;

typedef struct {
  EFI_ACPI_6_5_MULTIPLE_APIC_DESCRIPTION_TABLE_HEADER Header;
  EFI_ACPI_6_5_GIC_STRUCTURE                          Gicc[8];
  EFI_ACPI_6_5_GIC_DISTRIBUTOR_STRUCTURE              Gicd;
  EFI_ACPI_6_5_GICR_STRUCTURE                         Gicr;
} MT6878_MADT_TABLE;
#pragma pack ()

STATIC
VOID
InitAcpiHeader (
  OUT EFI_ACPI_DESCRIPTION_HEADER *Header,
  IN  UINT32                       Signature,
  IN  UINT32                       Length,
  IN  UINT8                        Revision
  )
{
  CONST UINT8 OemId[6] = { 'M', 'T', 'K', ' ', ' ', ' ' };

  ZeroMem (Header, sizeof (*Header));
  Header->Signature       = Signature;
  Header->Length          = Length;
  Header->Revision        = Revision;
  CopyMem (Header->OemId, OemId, sizeof (Header->OemId));
  Header->OemTableId      = MT6878_OEM_TABLE_ID;
  Header->OemRevision     = MT6878_OEM_REV;
  Header->CreatorId       = MT6878_CREATOR_ID;
  Header->CreatorRevision = MT6878_CREATOR_REV;
}

EFI_STATUS
EFIAPI
MtkAcpiDxeInitialize (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE *SystemTable
  )
{
  EFI_STATUS                                   Status;
  EFI_ACPI_TABLE_PROTOCOL                     *AcpiTable;
  UINTN                                        TableKey;
  MT6878_DSDT_TABLE                            Dsdt;
  EFI_ACPI_6_5_FIXED_ACPI_DESCRIPTION_TABLE    Fadt;
  MT6878_MADT_TABLE                            Madt;
  EFI_ACPI_6_5_GENERIC_TIMER_DESCRIPTION_TABLE Gtdt;
  UINTN                                        Index;

  Status = gBS->LocateProtocol (
                  &gEfiAcpiTableProtocolGuid,
                  NULL,
                  (VOID **)&AcpiTable
                  );
  if (EFI_ERROR (Status)) {
    return Status;
  }

  //
  // Minimal DSDT: Scope (\_SB_) {}
  //
  ZeroMem (&Dsdt, sizeof (Dsdt));
  InitAcpiHeader (
    &Dsdt.Header,
    EFI_ACPI_6_5_DIFFERENTIATED_SYSTEM_DESCRIPTION_TABLE_SIGNATURE,
    sizeof (Dsdt),
    2
    );
  Dsdt.Aml[0] = 0x10; // ScopeOp
  Dsdt.Aml[1] = 0x06; // PkgLength (self + 5 bytes name)
  Dsdt.Aml[2] = 0x5C; // '\'
  Dsdt.Aml[3] = '_';
  Dsdt.Aml[4] = 'S';
  Dsdt.Aml[5] = 'B';
  Dsdt.Aml[6] = '_';

  Status = AcpiTable->InstallAcpiTable (AcpiTable, &Dsdt, sizeof (Dsdt), &TableKey);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "MtkAcpiDxe: DSDT install failed: %r\n", Status));
  }

  //
  // FADT (HW-reduced, PSCI 1.0 SMC)
  //
  ZeroMem (&Fadt, sizeof (Fadt));
  InitAcpiHeader (
    &Fadt.Header,
    EFI_ACPI_6_5_FIXED_ACPI_DESCRIPTION_TABLE_SIGNATURE,
    sizeof (Fadt),
    EFI_ACPI_6_5_FIXED_ACPI_DESCRIPTION_TABLE_REVISION
    );
  Fadt.Flags = EFI_ACPI_6_5_HW_REDUCED_ACPI |
               EFI_ACPI_6_5_LOW_POWER_S0_IDLE_CAPABLE;
  Fadt.ArmBootArch  = EFI_ACPI_6_5_ARM_PSCI_COMPLIANT;
  Fadt.MinorVersion = EFI_ACPI_6_5_FIXED_ACPI_DESCRIPTION_TABLE_MINOR_REVISION;

  Status = AcpiTable->InstallAcpiTable (AcpiTable, &Fadt, sizeof (Fadt), &TableKey);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "MtkAcpiDxe: FADT install failed: %r\n", Status));
  }

  //
  // MADT (8 cores across 2 clusters, GICv3)
  //
  ZeroMem (&Madt, sizeof (Madt));
  InitAcpiHeader (
    &Madt.Header.Header,
    EFI_ACPI_6_5_MULTIPLE_APIC_DESCRIPTION_TABLE_SIGNATURE,
    sizeof (Madt),
    EFI_ACPI_6_5_MULTIPLE_APIC_DESCRIPTION_TABLE_REVISION
    );

  for (Index = 0; Index < ARRAY_SIZE (mCpuMpidrs); Index++) {
    EFI_ACPI_6_5_GIC_STRUCTURE *Gicc = &Madt.Gicc[Index];
    Gicc->Type                     = EFI_ACPI_6_5_GIC;
    Gicc->Length                   = sizeof (EFI_ACPI_6_5_GIC_STRUCTURE);
    Gicc->CPUInterfaceNumber       = (UINT32)Index;
    Gicc->AcpiProcessorUid         = (UINT32)Index;
    Gicc->Flags                    = EFI_ACPI_6_5_GIC_ENABLED;
    Gicc->PerformanceInterruptGsiv = MT6878_PPI_PMU_GSIV;
    Gicc->VGICMaintenanceInterrupt = MT6878_PPI_VGIC_GSIV;
    Gicc->GICRBaseAddress          = MT6878_GICR_BASE + (Index * MT6878_GICR_STRIDE);
    Gicc->MPIDR                    = mCpuMpidrs[Index];
  }

  Madt.Gicd.Type                = EFI_ACPI_6_5_GICD;
  Madt.Gicd.Length              = sizeof (EFI_ACPI_6_5_GIC_DISTRIBUTOR_STRUCTURE);
  Madt.Gicd.PhysicalBaseAddress = MT6878_GICD_BASE;
  Madt.Gicd.GicVersion          = EFI_ACPI_6_5_GIC_V3;

  Madt.Gicr.Type                      = EFI_ACPI_6_5_GICR;
  Madt.Gicr.Length                    = sizeof (EFI_ACPI_6_5_GICR_STRUCTURE);
  Madt.Gicr.DiscoveryRangeBaseAddress = MT6878_GICR_BASE;
  Madt.Gicr.DiscoveryRangeLength      = MT6878_GICR_SIZE;

  Status = AcpiTable->InstallAcpiTable (AcpiTable, &Madt, sizeof (Madt), &TableKey);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "MtkAcpiDxe: MADT install failed: %r\n", Status));
  }

  //
  // GTDT (ARM Generic Timer, level-triggered active-high from DTS IRQ_TYPE_LEVEL_HIGH)
  //
  ZeroMem (&Gtdt, sizeof (Gtdt));
  InitAcpiHeader (
    &Gtdt.Header,
    EFI_ACPI_6_5_GENERIC_TIMER_DESCRIPTION_TABLE_SIGNATURE,
    sizeof (Gtdt),
    EFI_ACPI_6_5_GENERIC_TIMER_DESCRIPTION_TABLE_REVISION
    );
  Gtdt.CntControlBasePhysicalAddress = 0xFFFFFFFFFFFFFFFFULL;
  Gtdt.SecurePL1TimerGSIV            = MT6878_TIMER_SEC_GSIV;
  Gtdt.SecurePL1TimerFlags           = 0;
  Gtdt.NonSecurePL1TimerGSIV         = MT6878_TIMER_NS_GSIV;
  Gtdt.NonSecurePL1TimerFlags        = 0;
  Gtdt.VirtualTimerGSIV              = MT6878_TIMER_VT_GSIV;
  Gtdt.VirtualTimerFlags             = 0;
  Gtdt.NonSecurePL2TimerGSIV         = MT6878_TIMER_HYP_GSIV;
  Gtdt.NonSecurePL2TimerFlags        = 0;

  Status = AcpiTable->InstallAcpiTable (AcpiTable, &Gtdt, sizeof (Gtdt), &TableKey);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "MtkAcpiDxe: GTDT install failed: %r\n", Status));
  }

  return EFI_SUCCESS;
}
