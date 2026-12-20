#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/DebugLib.h>
#include <Library/IoLib.h>
#include <Library/TimerLib.h>
#include <Library/MsdcImplLib.h>

//
// MT6878 GPIO (pinctrl base 0x10005000)
//   MODE0 = 0x300, stride 0x10, 8 pins per reg, 4 bits per pin
//   MSDC1 (mmc1default):
//     GPIO 77: CLK  (mode 1)
//     GPIO 78: CMD  (mode 1)
//     GPIO 79: DAT0 (mode 1)
//     GPIO 80: DAT1 (mode 1)
//     GPIO 81: DAT2 (mode 1)
//     GPIO 82: DAT3 (mode 1)
//
#define MT6878_GPIO_BASE           0x10005000UL
#define MT6878_GPIO_MODE_OFFSET    0x300UL

//
// MT6878 TOPCKGEN (0x10000000)
//   CLK_CFG_UPDATE = 0x0004
//   CLK_CFG_6      = 0x0070 (SET=0x0074, CLR=0x0078)
//     msdc30_1_sel: lsb 24, width 3, pdn bit 31, update shift 27
//     parents: 0=26MHz, 1=univpll_d6_d2 (~208MHz), 2=mainpll_d6_d2, ...
//   CLK_CFG_7      = 0x0080 (SET=0x0084, CLR=0x0088)
//     msdc30_1_h_sel: lsb 0, width 2, pdn bit 7, update shift 28
//
#define MT6878_TOPCKGEN_BASE       0x10000000UL
#define TOPCKGEN_CLK_CFG_UPDATE    0x0004UL
#define TOPCKGEN_CLK_CFG_6         0x0070UL
#define TOPCKGEN_CLK_CFG_6_SET     0x0074UL
#define TOPCKGEN_CLK_CFG_6_CLR     0x0078UL
#define TOPCKGEN_CLK_CFG_7         0x0080UL
#define TOPCKGEN_CLK_CFG_7_SET     0x0084UL
#define TOPCKGEN_CLK_CFG_7_CLR     0x0088UL

#define TOP_MUX_MSDC_1P_UPD        (1U << 26)
#define TOP_MUX_MSDC30_1_UPD       (1U << 27)
#define TOP_MUX_MSDC30_1_H_UPD     (1U << 28)

//
// MT6878 PERICFG_AO (0x11036000)
//   PERI_AO1 CG: SET=0x2C, CLR=0x30, STA=0x14
//     bit 12: MSDC1
//     bit 13: MSDC1_H
//     bit 14: MSDC1_MST_F
//     bit 15: MSDC1_SLV_H
//
#define MT6878_PERIAO_BASE         0x11036000UL
#define PERIAO1_CG_SET             0x002CUL
#define PERIAO1_CG_CLR             0x0030UL
#define PERIAO1_MSDC1_MASK         (BIT12 | BIT13 | BIT14 | BIT15)

//
// MT6878 PMIF / SPMI (0x1CC04000, soc_chan = 2)
//   MT6369 slave id = 5
//     VMCH_EINT_LOW: EN=0x1C95[0], EINT=0x1CA3 (EN=BIT0, POL=BIT2), VOSEL=0x1DA9[3:0]
//     VMC:           EN=0x1CA4[0],                                  VOSEL=0x1DAD[3:0]
//     ldo_volt_table2: 0x0D = 3300000 uV (3.3V)
//
#define MT6878_PMIF_SWINF2_ACC     0x1CC04880UL
#define MT6878_PMIF_SWINF2_WDATA   0x1CC04884UL
#define MT6878_PMIF_SWINF2_RDATA   0x1CC04894UL
#define MT6878_PMIF_SWINF2_VLD_CLR 0x1CC048A4UL
#define MT6878_PMIF_SWINF2_STA     0x1CC048A8UL

#define PMIF_SWINF_IDLE            0x00U
#define PMIF_SWINF_WFVLDCLR        0x06U
#define PMIF_GET_SWINF(x)          (((x) >> 1) & 0x7U)
#define PMIF_CMD_EXT_REG_LONG      3U
#define PMIF_CMD_EXT_REG_WR        1U
#define PMIF_POLL_LIMIT            10000U

#define MT6369_SID                 5U
#define MT6369_LDO_VMCH_EN         0x1C95U
#define MT6369_LDO_VMCH_EINT       0x1CA3U
#define MT6369_LDO_VMCH_VOSEL      0x1DA9U
#define MT6369_LDO_VMC_EN          0x1CA4U
#define MT6369_LDO_VMC_VOSEL       0x1DADU
#define MT6369_VOLT_3V3_SEL        0x0DU

MSDC_PLATFORM_INFO gPlatformInfo = {
  .NumberOfHosts  = 1,
  .UseTop         = TRUE,
  .MsdcPadTuneReg = 0xF0,
  .TuningStep     = {32, 64},
  .AsyncFifo      = TRUE,
  .BusyCheck      = TRUE,
  .StopClkFix     = TRUE,
  .EnhanceRx      = TRUE
};

STATIC
BOOLEAN
PmicReadReg8 (
  IN  UINT8  Sid,
  IN  UINT16 Addr,
  OUT UINT8  *OutVal
  )
{
  UINT32 Sta;
  UINT32 Count;

  for (Count = 0; Count < PMIF_POLL_LIMIT; Count++) {
    Sta = MmioRead32 (MT6878_PMIF_SWINF2_STA);
    if (PMIF_GET_SWINF (Sta) == PMIF_SWINF_IDLE) {
      break;
    }
  }
  if (Count == PMIF_POLL_LIMIT) {
    if (PMIF_GET_SWINF (MmioRead32 (MT6878_PMIF_SWINF2_STA)) == PMIF_SWINF_WFVLDCLR) {
      MmioWrite32 (MT6878_PMIF_SWINF2_VLD_CLR, 1);
    }
    return FALSE;
  }

  MmioWrite32 (
    MT6878_PMIF_SWINF2_ACC,
    (PMIF_CMD_EXT_REG_LONG << 30) | ((UINT32)Sid << 24) | (0U << 16) | (UINT32)Addr
    );

  for (Count = 0; Count < PMIF_POLL_LIMIT; Count++) {
    Sta = MmioRead32 (MT6878_PMIF_SWINF2_STA);
    if (PMIF_GET_SWINF (Sta) == PMIF_SWINF_WFVLDCLR) {
      break;
    }
  }
  if (Count == PMIF_POLL_LIMIT) {
    return FALSE;
  }

  *OutVal = (UINT8)(MmioRead32 (MT6878_PMIF_SWINF2_RDATA) & 0xFFU);
  MmioWrite32 (MT6878_PMIF_SWINF2_VLD_CLR, 1);
  return TRUE;
}

STATIC
BOOLEAN
PmicWriteReg8 (
  IN UINT8  Sid,
  IN UINT16 Addr,
  IN UINT8  Val
  )
{
  UINT32 Sta;
  UINT32 Count;

  for (Count = 0; Count < PMIF_POLL_LIMIT; Count++) {
    Sta = MmioRead32 (MT6878_PMIF_SWINF2_STA);
    if (PMIF_GET_SWINF (Sta) == PMIF_SWINF_IDLE) {
      break;
    }
  }
  if (Count == PMIF_POLL_LIMIT) {
    if (PMIF_GET_SWINF (MmioRead32 (MT6878_PMIF_SWINF2_STA)) == PMIF_SWINF_WFVLDCLR) {
      MmioWrite32 (MT6878_PMIF_SWINF2_VLD_CLR, 1);
    }
    return FALSE;
  }

  MmioWrite32 (MT6878_PMIF_SWINF2_WDATA, (UINT32)Val);
  MmioWrite32 (
    MT6878_PMIF_SWINF2_ACC,
    (PMIF_CMD_EXT_REG_LONG << 30) | (PMIF_CMD_EXT_REG_WR << 29) | ((UINT32)Sid << 24) | (0U << 16) | (UINT32)Addr
    );

  for (Count = 0; Count < PMIF_POLL_LIMIT; Count++) {
    Sta = MmioRead32 (MT6878_PMIF_SWINF2_STA);
    if (PMIF_GET_SWINF (Sta) == PMIF_SWINF_IDLE) {
      break;
    }
  }
  return (Count < PMIF_POLL_LIMIT);
}

STATIC
VOID
PmicUpdateBits8 (
  IN UINT8  Sid,
  IN UINT16 Addr,
  IN UINT8  Mask,
  IN UINT8  Val
  )
{
  UINT8 Reg;

  if (!PmicReadReg8 (Sid, Addr, &Reg)) {
    return;
  }
  Reg = (UINT8)((Reg & (UINT8)(~Mask)) | (Val & Mask));
  (VOID)PmicWriteReg8 (Sid, Addr, Reg);
}

STATIC
VOID
GpioSetMode (
  IN UINT32 Pin,
  IN UINT32 Mode
  )
{
  UINTN  RegAddr = MT6878_GPIO_BASE + MT6878_GPIO_MODE_OFFSET + ((Pin / 8U) * 0x10U);
  UINT32 Shift   = (Pin % 8U) * 4U;
  UINT32 Val     = MmioRead32 (RegAddr);

  Val &= ~(0xFU << Shift);
  Val |= ((Mode & 0xFU) << Shift);
  MmioWrite32 (RegAddr, Val);
}

VOID
GetSourceClockRate (
  UINT32 Index,
  UINTN  *Hz
  )
{
  UINT32 Sel;

  (VOID)Index;

  if (Hz == NULL) {
    return;
  }

  //
  // msdc30_1_sel in CLK_CFG_6[26:24]:
  //   0 = 26 MHz (tck_26m_mx9_ck)
  //   1 = univpll_d6_d2 (~208 MHz)
  //   4 = msdcpll_d2 (~192-200 MHz)
  //
  Sel = (MmioRead32 (MT6878_TOPCKGEN_BASE + TOPCKGEN_CLK_CFG_6) >> 24) & 0x7U;
  if (Sel == 0U) {
    *Hz = 26000000UL;
  } else {
    *Hz = 200000000UL;
  }
}

VOID
SourceClockControl (
  UINT32  Index,
  BOOLEAN Enable
  )
{
  (VOID)Index;

  if (Enable) {
    MmioWrite32 (MT6878_PERIAO_BASE + PERIAO1_CG_CLR, BIT12);
  } else {
    MmioWrite32 (MT6878_PERIAO_BASE + PERIAO1_CG_SET, BIT12);
  }
  MemoryFence ();
}

VOID
ClockControl (
  UINT32  Index,
  BOOLEAN Enable
  )
{
  (VOID)Index;

  if (Enable) {
    MmioWrite32 (MT6878_TOPCKGEN_BASE + TOPCKGEN_CLK_CFG_6_CLR, BIT23 | BIT31);
    MmioWrite32 (MT6878_TOPCKGEN_BASE + TOPCKGEN_CLK_CFG_7_CLR, BIT7);
    MmioWrite32 (MT6878_TOPCKGEN_BASE + TOPCKGEN_CLK_CFG_UPDATE, TOP_MUX_MSDC_1P_UPD | TOP_MUX_MSDC30_1_UPD | TOP_MUX_MSDC30_1_H_UPD);
    MicroSecondDelay (10);

    MmioWrite32 (MT6878_PERIAO_BASE + PERIAO1_CG_CLR, PERIAO1_MSDC1_MASK);
  } else {
    MmioWrite32 (MT6878_PERIAO_BASE + PERIAO1_CG_SET, PERIAO1_MSDC1_MASK);
    MmioWrite32 (MT6878_TOPCKGEN_BASE + TOPCKGEN_CLK_CFG_6_SET, BIT31);
    MmioWrite32 (MT6878_TOPCKGEN_BASE + TOPCKGEN_CLK_CFG_7_SET, BIT7);
    MmioWrite32 (MT6878_TOPCKGEN_BASE + TOPCKGEN_CLK_CFG_UPDATE, TOP_MUX_MSDC30_1_UPD | TOP_MUX_MSDC30_1_H_UPD);
  }
  MemoryFence ();
}

VOID
PowerControl (
  UINT32  Index,
  BOOLEAN Enable
  )
{
  (VOID)Index;

  if (Enable) {
    // Configure VMCH_EINT_LOW = 3.3V, polarity = LOW (bit 2 = 0)
    PmicUpdateBits8 (MT6369_SID, MT6369_LDO_VMCH_VOSEL, 0x0FU, MT6369_VOLT_3V3_SEL);
    PmicUpdateBits8 (MT6369_SID, MT6369_LDO_VMCH_EINT, 0x05U, 0x01U);
    PmicUpdateBits8 (MT6369_SID, MT6369_LDO_VMCH_EN, 0x01U, 0x01U);

    // Configure VMC = 3.3V and enable
    PmicUpdateBits8 (MT6369_SID, MT6369_LDO_VMC_VOSEL, 0x0FU, MT6369_VOLT_3V3_SEL);
    PmicUpdateBits8 (MT6369_SID, MT6369_LDO_VMC_EN, 0x01U, 0x01U);

    MicroSecondDelay (2000);
  } else {
    PmicUpdateBits8 (MT6369_SID, MT6369_LDO_VMC_EN, 0x01U, 0x00U);
    PmicUpdateBits8 (MT6369_SID, MT6369_LDO_VMCH_EN, 0x01U, 0x00U);
    PmicUpdateBits8 (MT6369_SID, MT6369_LDO_VMCH_EINT, 0x01U, 0x00U);
  }
}

VOID
InitGpio (
  UINT32 Index
  )
{
  (VOID)Index;

  // MT6878 MSDC1 (mmc1default): GPIO 77..82 -> mode 1
  GpioSetMode (77, 1); // CLK
  GpioSetMode (78, 1); // CMD
  GpioSetMode (79, 1); // DAT0
  GpioSetMode (80, 1); // DAT1
  GpioSetMode (81, 1); // DAT2
  GpioSetMode (82, 1); // DAT3
}
