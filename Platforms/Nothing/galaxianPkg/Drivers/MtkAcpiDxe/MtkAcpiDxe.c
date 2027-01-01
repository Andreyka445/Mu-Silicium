#include <Uefi.h>
#include <IndustryStandard/Acpi65.h>
#include <Protocol/AcpiTable.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/UefiBootServicesTableLib.h>

#include "Dsdt.hex"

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

//
// MT6878 DynamIQ MPIDR_EL1 values (Aff1 = 0..7, Aff0 = 0, MT = 1):
// Cluster 0 (Cortex-A55): 0x000..0x300
// Cluster 1 (Cortex-A78): 0x400..0x700
//
STATIC CONST UINT64 mCpuMpidrs[8] = {
  0x000, 0x100, 0x200, 0x300,
  0x400, 0x500, 0x600, 0x700
};

#pragma pack (1)
typedef struct {
  EFI_ACPI_6_5_MULTIPLE_APIC_DESCRIPTION_TABLE_HEADER Header;
  EFI_ACPI_6_5_GIC_STRUCTURE                          Gicc[8];
  EFI_ACPI_6_5_GIC_DISTRIBUTOR_STRUCTURE              Gicd;
  EFI_ACPI_6_5_GICR_STRUCTURE                         Gicr;
} MT6878_MADT_TABLE;

typedef struct {
  EFI_ACPI_6_5_PPTT_STRUCTURE_PROCESSOR Node;
  UINT32                                PrivateResources[1];
} PPTT_PROC_1RES;

typedef struct {
  EFI_ACPI_6_5_PPTT_STRUCTURE_PROCESSOR Node;
  UINT32                                PrivateResources[2];
} PPTT_PROC_2RES;

typedef struct {
  EFI_ACPI_6_5_PPTT_STRUCTURE_CACHE     L1D;
  EFI_ACPI_6_5_PPTT_STRUCTURE_CACHE     L1I;
  EFI_ACPI_6_5_PPTT_STRUCTURE_CACHE     L2;
  PPTT_PROC_2RES                        Core;
} PPTT_CORE_ENTRY;

typedef struct {
  EFI_ACPI_DESCRIPTION_HEADER           Header;
  EFI_ACPI_6_5_PPTT_STRUCTURE_CACHE     L3;
  PPTT_PROC_1RES                        Package;
  EFI_ACPI_6_5_PPTT_STRUCTURE_PROCESSOR Cluster0;
  EFI_ACPI_6_5_PPTT_STRUCTURE_PROCESSOR Cluster1;
  PPTT_CORE_ENTRY                       Cores[8];
} MT6878_PPTT_TABLE;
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

STATIC
VOID
InitPpttCache (
  OUT EFI_ACPI_6_5_PPTT_STRUCTURE_CACHE *Cache,
  IN  UINT32                             NextLevelOffset,
  IN  UINT32                             SizeBytes,
  IN  UINT8                              Associativity,
  IN  UINT16                             LineSize,
  IN  UINT8                              CacheType,
  IN  UINT32                             CacheId
  )
{
  ZeroMem (Cache, sizeof (*Cache));
  Cache->Type                         = EFI_ACPI_6_5_PPTT_TYPE_CACHE;
  Cache->Length                       = sizeof (*Cache);
  Cache->Flags.SizePropertyValid      = EFI_ACPI_6_5_PPTT_CACHE_SIZE_VALID;
  Cache->Flags.NumberOfSetsValid      = EFI_ACPI_6_5_PPTT_NUMBER_OF_SETS_VALID;
  Cache->Flags.AssociativityValid     = EFI_ACPI_6_5_PPTT_ASSOCIATIVITY_VALID;
  Cache->Flags.AllocationTypeValid    = EFI_ACPI_6_5_PPTT_ALLOCATION_TYPE_VALID;
  Cache->Flags.CacheTypeValid         = EFI_ACPI_6_5_PPTT_CACHE_TYPE_VALID;
  Cache->Flags.WritePolicyValid       = EFI_ACPI_6_5_PPTT_WRITE_POLICY_VALID;
  Cache->Flags.LineSizeValid          = EFI_ACPI_6_5_PPTT_LINE_SIZE_VALID;
  Cache->Flags.CacheIdValid           = EFI_ACPI_6_5_PPTT_CACHE_ID_VALID;
  Cache->NextLevelOfCache             = NextLevelOffset;
  Cache->Size                         = SizeBytes;
  Cache->NumberOfSets                 = SizeBytes / ((UINT32)Associativity * (UINT32)LineSize);
  Cache->Associativity                = Associativity;
  Cache->Attributes.AllocationType    = EFI_ACPI_6_5_CACHE_ATTRIBUTES_ALLOCATION_READ_WRITE;
  Cache->Attributes.CacheType         = CacheType;
  Cache->Attributes.WritePolicy       = EFI_ACPI_6_5_CACHE_ATTRIBUTES_WRITE_POLICY_WRITE_BACK;
  Cache->LineSize                     = LineSize;
  Cache->CacheId                      = CacheId;
}

STATIC
VOID
BuildPptt (
  OUT MT6878_PPTT_TABLE *Pptt
  )
{
  UINT32 Index;
  UINT32 L3Offset;
  UINT32 PkgOffset;
  UINT32 Cl0Offset;
  UINT32 Cl1Offset;
  UINT32 CacheId;

  ZeroMem (Pptt, sizeof (*Pptt));
  InitAcpiHeader (
    &Pptt->Header,
    SIGNATURE_32 ('P', 'P', 'T', 'T'),
    sizeof (*Pptt),
    3
    );

  L3Offset  = (UINT32)OFFSET_OF (MT6878_PPTT_TABLE, L3);
  PkgOffset = (UINT32)OFFSET_OF (MT6878_PPTT_TABLE, Package);
  Cl0Offset = (UINT32)OFFSET_OF (MT6878_PPTT_TABLE, Cluster0);
  Cl1Offset = (UINT32)OFFSET_OF (MT6878_PPTT_TABLE, Cluster1);
  CacheId   = 1;

  // Shared 2 MB DSU L3 cache
  InitPpttCache (
    &Pptt->L3,
    0,
    2 * 1024 * 1024,
    16,
    64,
    EFI_ACPI_6_5_CACHE_ATTRIBUTES_CACHE_TYPE_UNIFIED,
    CacheId++
    );

  // Physical SoC Package
  Pptt->Package.Node.Type                     = EFI_ACPI_6_5_PPTT_TYPE_PROCESSOR;
  Pptt->Package.Node.Length                   = sizeof (Pptt->Package);
  Pptt->Package.Node.Flags.PhysicalPackage    = EFI_ACPI_6_5_PPTT_PACKAGE_PHYSICAL;
  Pptt->Package.Node.Parent                   = 0;
  Pptt->Package.Node.NumberOfPrivateResources = 1;
  Pptt->Package.PrivateResources[0]           = L3Offset;

  // Cluster 0 (4x Cortex-A55)
  Pptt->Cluster0.Type                          = EFI_ACPI_6_5_PPTT_TYPE_PROCESSOR;
  Pptt->Cluster0.Length                        = sizeof (Pptt->Cluster0);
  Pptt->Cluster0.Flags.IdenticalImplementation = EFI_ACPI_6_5_PPTT_IMPLEMENTATION_IDENTICAL;
  Pptt->Cluster0.Parent                        = PkgOffset;
  Pptt->Cluster0.NumberOfPrivateResources      = 0;

  // Cluster 1 (4x Cortex-A78)
  Pptt->Cluster1.Type                          = EFI_ACPI_6_5_PPTT_TYPE_PROCESSOR;
  Pptt->Cluster1.Length                        = sizeof (Pptt->Cluster1);
  Pptt->Cluster1.Flags.IdenticalImplementation = EFI_ACPI_6_5_PPTT_IMPLEMENTATION_IDENTICAL;
  Pptt->Cluster1.Parent                        = PkgOffset;
  Pptt->Cluster1.NumberOfPrivateResources      = 0;

  for (Index = 0; Index < 8; Index++) {
    PPTT_CORE_ENTRY *Entry   = &Pptt->Cores[Index];
    BOOLEAN          IsBig   = (Index >= 4);
    UINT32           L1Size  = IsBig ? (64 * 1024) : (32 * 1024);
    UINT32           L2Size  = IsBig ? (256 * 1024) : (128 * 1024);
    UINT8            L2Ways  = IsBig ? 8 : 4;
    UINT32           BaseOff = (UINT32)OFFSET_OF (MT6878_PPTT_TABLE, Cores) +
                               (Index * (UINT32)sizeof (PPTT_CORE_ENTRY));
    UINT32           L1DOff  = BaseOff + (UINT32)OFFSET_OF (PPTT_CORE_ENTRY, L1D);
    UINT32           L1IOff  = BaseOff + (UINT32)OFFSET_OF (PPTT_CORE_ENTRY, L1I);
    UINT32           L2Off   = BaseOff + (UINT32)OFFSET_OF (PPTT_CORE_ENTRY, L2);

    InitPpttCache (&Entry->L1D, L2Off, L1Size, 4, 64, EFI_ACPI_6_5_CACHE_ATTRIBUTES_CACHE_TYPE_DATA, CacheId++);
    InitPpttCache (&Entry->L1I, L2Off, L1Size, 4, 64, EFI_ACPI_6_5_CACHE_ATTRIBUTES_CACHE_TYPE_INSTRUCTION, CacheId++);
    InitPpttCache (&Entry->L2,  0,     L2Size, L2Ways, 64, EFI_ACPI_6_5_CACHE_ATTRIBUTES_CACHE_TYPE_UNIFIED, CacheId++);

    Entry->Core.Node.Type                          = EFI_ACPI_6_5_PPTT_TYPE_PROCESSOR;
    Entry->Core.Node.Length                        = sizeof (Entry->Core);
    Entry->Core.Node.Flags.AcpiProcessorIdValid    = EFI_ACPI_6_5_PPTT_PROCESSOR_ID_VALID;
    Entry->Core.Node.Flags.NodeIsALeaf             = EFI_ACPI_6_5_PPTT_NODE_IS_LEAF;
    Entry->Core.Node.Flags.IdenticalImplementation = EFI_ACPI_6_5_PPTT_IMPLEMENTATION_IDENTICAL;
    Entry->Core.Node.Parent                        = IsBig ? Cl1Offset : Cl0Offset;
    Entry->Core.Node.AcpiProcessorId               = Index;
    Entry->Core.Node.NumberOfPrivateResources      = 2;
    Entry->Core.PrivateResources[0]                = L1DOff;
    Entry->Core.PrivateResources[1]                = L1IOff;
  }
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
  EFI_ACPI_6_5_FIXED_ACPI_DESCRIPTION_TABLE    Fadt;
  MT6878_MADT_TABLE                            Madt;
  EFI_ACPI_6_5_GENERIC_TIMER_DESCRIPTION_TABLE Gtdt;
  MT6878_PPTT_TABLE                            Pptt;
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
  // DSDT (compiled from DSDT.asl via iasl)
  //
  Status = AcpiTable->InstallAcpiTable (
                        AcpiTable,
                        dsdt_aml_code,
                        sizeof (dsdt_aml_code),
                        &TableKey
                        );
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "MtkAcpiDxe: DSDT install failed: %r\n", Status));
  }

  //
  // FADT (HW-reduced, PSCI 1.0 SMC, Slate profile)
  //
  ZeroMem (&Fadt, sizeof (Fadt));
  InitAcpiHeader (
    &Fadt.Header,
    EFI_ACPI_6_5_FIXED_ACPI_DESCRIPTION_TABLE_SIGNATURE,
    sizeof (Fadt),
    EFI_ACPI_6_5_FIXED_ACPI_DESCRIPTION_TABLE_REVISION
    );
  Fadt.PreferredPmProfile = 8 /* Tablet */;
  Fadt.Flags              = EFI_ACPI_6_5_HW_REDUCED_ACPI |
                            EFI_ACPI_6_5_LOW_POWER_S0_IDLE_CAPABLE;
  Fadt.ArmBootArch        = EFI_ACPI_6_5_ARM_PSCI_COMPLIANT;
  Fadt.MinorVersion       = EFI_ACPI_6_5_FIXED_ACPI_DESCRIPTION_TABLE_MINOR_REVISION;

  Status = AcpiTable->InstallAcpiTable (AcpiTable, &Fadt, sizeof (Fadt), &TableKey);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "MtkAcpiDxe: FADT install failed: %r\n", Status));
  }

  //
  // MADT (8 cores across 2 clusters, GICv3, real MT6878 MPIDR 0x000..0x700)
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
  // GTDT (ARM Generic Timer, level-triggered active-high)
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

  //
  // PPTT (MT6878 4x Cortex-A55 + 4x Cortex-A78 + shared 2 MB L3)
  //
  BuildPptt (&Pptt);
  Status = AcpiTable->InstallAcpiTable (AcpiTable, &Pptt, sizeof (Pptt), &TableKey);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "MtkAcpiDxe: PPTT install failed: %r\n", Status));
  }

  return EFI_SUCCESS;
}
