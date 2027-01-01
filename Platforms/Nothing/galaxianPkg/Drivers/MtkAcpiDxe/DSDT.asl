DefinitionBlock ("DSDT.aml", "DSDT", 2, "MTK   ", "MT6878  ", 0x00006878)
{
    Scope (\_SB)
    {
        //
        // Cluster 0: 4x Cortex-A55 (MPIDR 0x000..0x300)
        //
        Device (CL00)
        {
            Name (_HID, "ACPI0010")
            Name (_UID, 0)

            Device (CPU0) { Name (_HID, "ACPI0007") Name (_UID, 0) }
            Device (CPU1) { Name (_HID, "ACPI0007") Name (_UID, 1) }
            Device (CPU2) { Name (_HID, "ACPI0007") Name (_UID, 2) }
            Device (CPU3) { Name (_HID, "ACPI0007") Name (_UID, 3) }
        }

        //
        // Cluster 1: 4x Cortex-A78 (MPIDR 0x400..0x700)
        //
        Device (CL01)
        {
            Name (_HID, "ACPI0010")
            Name (_UID, 1)

            Device (CPU4) { Name (_HID, "ACPI0007") Name (_UID, 4) }
            Device (CPU5) { Name (_HID, "ACPI0007") Name (_UID, 5) }
            Device (CPU6) { Name (_HID, "ACPI0007") Name (_UID, 6) }
            Device (CPU7) { Name (_HID, "ACPI0007") Name (_UID, 7) }
        }

        //
        // UFS Host Controller (MT6878 UFSHCI 3.1 @ 0x112B0000, SPI 0x189 -> GSIV 425)
        // _CLS {0x01, 0x09, 0x01} -> ACPI\CC_010901 (Windows inbox storufs.sys)
        //
        Device (UFS0)
        {
            Name (_HID, "MTK6878")
            Name (_UID, 0)
            Name (_CCA, 0)
            Name (_CID, "CC_010901")
            Name (_CLS, Package (3) { 0x01, 0x09, 0x01 })
            Name (_STA, 0x0F)
            Name (_CRS, ResourceTemplate ()
            {
                Memory32Fixed (ReadWrite, 0x112B0000, 0x00002300)
                Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 425 }
            })
        }

        //
        // USB xHCI Host Controller (MT6878 @ 0x11200000, SPI 0x181 -> GSIV 417)
        // Disabled (_STA = 0) until SSUSB power domain & clocks are brought up in UEFI
        //
        Device (USB0)
        {
            Name (_HID, "MTK0D10")
            Name (_CID, "PNP0D10")
            Name (_UID, 0)
            Name (_CCA, 0)
            Name (_STA, 0x00)
            Name (_CRS, ResourceTemplate ()
            {
                Memory32Fixed (ReadWrite, 0x11200000, 0x00001000)
                Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 417 }
            })
        }
    }
}
