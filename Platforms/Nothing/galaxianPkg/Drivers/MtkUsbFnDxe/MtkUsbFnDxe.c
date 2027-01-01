/** @file
  MediaTek MT6878 SSUSB (mtu3) PIO implementation of EFI_USBFN_IO_PROTOCOL.
  Supports USB 2.0 High-Speed / Full-Speed EP0 + Bulk IN/OUT endpoints.
**/

#include <Uefi.h>
#include <IndustryStandard/Usb.h>
#include <Protocol/UsbFunctionIo.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/IoLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/TimerLib.h>
#include <Library/UefiBootServicesTableLib.h>

//
// MT6878 MMIO Base Addresses
//
#define TOPCKGEN_BASE              0x10000000UL
#define CLK_CFG_UPDATE1            0x0008
#define CLK_CFG_8_CLR              0x0098
#define TOP_MUX_USB_TOP_PDN        BIT7
#define TOP_MUX_USB_XHCI_PDN       BIT15
#define TOP_MUX_USB_TOP_UPD        BIT1
#define TOP_MUX_USB_XHCI_UPD       BIT2

#define PERICFG_AO_BASE            0x11036000UL
#define PERI_AO1_CLR               0x0030
#define PERIAO1_SSUSB0_FRMCNT      BIT1

#define XSPHY_BASE                 0x11F40000UL
#define XSP_USBPHYACR0             0x0300
#define P2A0_RG_INTR_EN            BIT5
#define XSP_USBPHYACR6             0x0318
#define P2A6_RG_BC11_SW_EN         BIT23
#define P2A6_RG_OTG_VBUSCMP_EN     BIT20
#define XSP_U2PHYACR4              0x0320
#define P2C_U2_GPIO_CTR_MSK        (BIT9 | BIT8)
#define XSP_U2PHYDTM0              0x0368
#define P2C_DTM0_CLEAR_MASK        (BIT26 | BIT23 | BIT21 | BIT20 | BIT19 | BIT18 | BIT17 | (0xFU << 10) | BIT7 | BIT6 | (0x3U << 4) | BIT2)
#define XSP_U2PHYDTM1              0x036C
#define P2D_RG_UART_EN             BIT16
#define P2D_FORCE_VBUSVALID        BIT13
#define P2D_FORCE_SESSEND          BIT12
#define P2D_FORCE_AVALID           BIT10
#define P2D_FORCE_IDDIG            BIT9
#define P2D_RG_VBUSVALID           BIT5
#define P2D_RG_SESSEND             BIT4
#define P2D_RG_BVALID              BIT3
#define P2D_RG_AVALID              BIT2
#define P2D_RG_IDDIG               BIT1

#define MTU3_MAC_BASE              0x11201000UL
#define MTU3_IPPC_BASE             0x11203E00UL

//
// IPPC Registers (offset from MTU3_IPPC_BASE)
//
#define U3D_SSUSB_IP_PW_CTRL0      0x0000
#define SSUSB_IP_SW_RST            BIT0
#define U3D_SSUSB_IP_PW_CTRL2      0x0008
#define SSUSB_IP_DEV_PDN           BIT0
#define U3D_SSUSB_IP_PW_STS1       0x0010
#define SSUSB_SYS125_RST_B_STS     BIT10
#define SSUSB_REF_RST_B_STS        BIT8
#define SSUSB_SYSPLL_STABLE        BIT0
#define U3D_SSUSB_IP_PW_STS2       0x0014
#define SSUSB_U2_MAC_SYS_RST_B_STS BIT0
#define U3D_SSUSB_U2_CTRL_0P       0x0050
#define SSUSB_U2_PORT_RG_IDDIG     BIT12
#define SSUSB_U2_PORT_FORCE_IDDIG  BIT11
#define SSUSB_U2_PORT_VBUSVALID    BIT9
#define SSUSB_U2_PORT_OTG_SEL      BIT7
#define SSUSB_U2_PORT_HOST         BIT2
#define SSUSB_U2_PORT_PDN          BIT1
#define SSUSB_U2_PORT_DIS          BIT0
#define SSUSB_U2_PORT_HOST_SEL     (SSUSB_U2_PORT_VBUSVALID | SSUSB_U2_PORT_HOST)

//
// MAC Registers (offset from MTU3_MAC_BASE)
//
#define U3D_LV1ISR                 0x0000
#define U3D_LV1IESR                0x0008
#define U3D_LV1IECR                0x000C
#define U3D_EPISR                  0x0080
#define U3D_EPIESR                 0x0088
#define U3D_EPIECR                 0x008C
#define EP0ISR                     BIT0
#define SETUPENDISR                BIT16

#define U3D_EP0CSR                 0x0100
#define EP0_SENDSTALL              BIT25
#define EP0_FIFOFULL               BIT23
#define EP0_SENTSTALL              BIT22
#define EP0_DPHTX                  BIT20
#define EP0_DATAEND                BIT19
#define EP0_TXPKTRDY               BIT18
#define EP0_SETUPPKTRDY            BIT17
#define EP0_RXPKTRDY               BIT16
#define EP0_MAXPKTSZ(x)            ((x) & 0x3FFU)
#define EP0_W1C_BITS               (~(EP0_RXPKTRDY | EP0_SETUPPKTRDY | EP0_SENTSTALL))
#define U3D_RXCOUNT0               0x0108

#define U3D_TX1CSR0                0x0110
#define U3D_TX1CSR1                0x0114
#define U3D_TX1CSR2                0x0118
#define MU3D_EP_TXCR0(ep)          (U3D_TX1CSR0 + (((ep) - 1U) * 0x10U))
#define MU3D_EP_TXCR1(ep)          (U3D_TX1CSR1 + (((ep) - 1U) * 0x10U))
#define MU3D_EP_TXCR2(ep)          (U3D_TX1CSR2 + (((ep) - 1U) * 0x10U))
#define TX_FIFOFULL                BIT25
#define TX_FIFOEMPTY               BIT24
#define TX_SENTSTALL               BIT22
#define TX_SENDSTALL               BIT21
#define TX_FLUSHFIFO               BIT20
#define TX_TXPKTRDY                BIT16
#define TX_TXMAXPKTSZ(x)           ((x) & 0x7FFU)
#define TX_W1C_BITS                (~(TX_SENTSTALL))
#define TX_TYPE_BULK               (0U << 4)
#define TX_FIFOSEGSIZE(x)          (((x) & 0xFU) << 16)
#define TX_FIFOADDR(x)             (((x) & 0x1FFFU) << 0)

#define U3D_RX1CSR0                0x0210
#define U3D_RX1CSR1                0x0214
#define U3D_RX1CSR2                0x0218
#define U3D_RX1CSR3                0x021C
#define MU3D_EP_RXCR0(ep)          (U3D_RX1CSR0 + (((ep) - 1U) * 0x10U))
#define MU3D_EP_RXCR1(ep)          (U3D_RX1CSR1 + (((ep) - 1U) * 0x10U))
#define MU3D_EP_RXCR2(ep)          (U3D_RX1CSR2 + (((ep) - 1U) * 0x10U))
#define MU3D_EP_RXCR3(ep)          (U3D_RX1CSR3 + (((ep) - 1U) * 0x10U))
#define RX_SENTSTALL               BIT22
#define RX_SENDSTALL               BIT21
#define RX_RXPKTRDY                BIT16
#define RX_RXMAXPKTSZ(x)           ((x) & 0x7FFU)
#define RX_W1C_BITS                (~(RX_SENTSTALL | RX_RXPKTRDY))
#define RX_TYPE_BULK               (0U << 4)
#define RX_FIFOSEGSIZE(x)          (((x) & 0xFU) << 16)
#define RX_FIFOADDR(x)             (((x) & 0x1FFFU) << 0)

#define U3D_FIFO0                  0x0300
#define MU3D_EP_FIFO(ep)           (U3D_FIFO0 + ((ep) * 0x10U))

#define U3D_DEVICE_CONF            0x0800
#define DEV_ADDR_MSK               (0x7FU << 24)
#define DEV_ADDR(x)                (((UINT32)(x) & 0x7FU) << 24)
#define SSUSB_DEV_SPEED(x)         ((x) & 0x7U)
#define MTU3_SPEED_FULL            1U
#define MTU3_SPEED_HIGH            3U

#define U3D_EP_RST                 0x0804
#define EP_RST(is_in, ep)          (((is_in) ? BIT16 : BIT0) << (ep))
#define U3D_DEV_LINK_INTR_ENABLE   0x0850
#define U3D_DEV_LINK_INTR          0x0854
#define SSUSB_DEV_SPEED_CHG_INTR   BIT0

#define U3D_MISC_CTRL              0x0C84
#define VBUS_ON                    BIT1
#define VBUS_FRC_EN                BIT0

#define U3D_POWER_MANAGEMENT       0x2404
#define LPM_BESL_STALL             BIT14
#define LPM_BESLD_STALL            BIT13
#define LPM_HRWE                   BIT10
#define SOFT_CONN                  BIT6
#define HS_ENABLE                  BIT5

#define U3D_COMMON_USB_INTR_ENABLE 0x2418
#define U3D_COMMON_USB_INTR        0x241C
#define DISCONN_INTR               BIT5
#define CONN_INTR                  BIT4
#define RESET_INTR                 BIT2
#define RESUME_INTR                BIT1
#define SUSPEND_INTR               BIT0

#define U3D_LINK_RESET_INFO        0x2424
#define WTCHRP_MSK                 (0xFU << 16)

#define U3D_USB20_LPM_PARAMETER    0x2444
#define LPM_BESLCK_U3(x)           (((x) & 0xFU) << 12)
#define LPM_BESLCK(x)              (((x) & 0xFU) << 8)
#define LPM_BESLDCK(x)             (((x) & 0xFU) << 4)

#define MAX_ENDPOINTS              4
#define EVENT_QUEUE_SIZE           32
#define MAX_TRANSFER_SIZE          SIZE_1MB

typedef enum {
  Ep0StateSetup = 0,
  Ep0StateTxWait,
  Ep0StateTx,
  Ep0StateTxEnd,
  Ep0StateRxWait,
  Ep0StateRx,
  Ep0StateNoDataPending
} EP0_STATE;

typedef struct {
  BOOLEAN                       Active;
  BOOLEAN                       Stalled;
  BOOLEAN                       Enabled;
  UINT16                        MaxPacket;
  UINT8                        *Buffer;
  UINTN                         Length;
  UINTN                         Actual;
  BOOLEAN                       ZlpNeeded;
} EP_XFER;

typedef struct {
  EFI_USBFN_MESSAGE             Message;
  EFI_USBFN_MESSAGE_PAYLOAD     Payload;
} USBFN_EVENT;

typedef struct {
  EFI_USBFN_IO_PROTOCOL         Protocol;
  BOOLEAN                       Started;
  BOOLEAN                       Connected;
  EFI_USB_BUS_SPEED             Speed;
  EP0_STATE                     Ep0State;
  EP_XFER                       Ep0Xfer;
  EP_XFER                       TxEp[MAX_ENDPOINTS];
  EP_XFER                       RxEp[MAX_ENDPOINTS];
  USBFN_EVENT                   Queue[EVENT_QUEUE_SIZE];
  UINTN                         QueueHead;
  UINTN                         QueueTail;
  BOOLEAN                       ZeroLengthTerm;
} MTK_USBFN_DEV;

STATIC MTK_USBFN_DEV mUsbFnDev;

STATIC
VOID
QueuePush (
  IN MTK_USBFN_DEV                    *Dev,
  IN EFI_USBFN_MESSAGE                 Message,
  IN CONST EFI_USBFN_MESSAGE_PAYLOAD  *Payload OPTIONAL
  )
{
  UINTN NextTail = (Dev->QueueTail + 1) % EVENT_QUEUE_SIZE;
  if (NextTail == Dev->QueueHead) {
    return;
  }
  Dev->Queue[Dev->QueueTail].Message = Message;
  if (Payload != NULL) {
    CopyMem (&Dev->Queue[Dev->QueueTail].Payload, Payload, sizeof (EFI_USBFN_MESSAGE_PAYLOAD));
  } else {
    ZeroMem (&Dev->Queue[Dev->QueueTail].Payload, sizeof (EFI_USBFN_MESSAGE_PAYLOAD));
  }
  Dev->QueueTail = NextTail;
}

STATIC
BOOLEAN
QueuePop (
  IN  MTK_USBFN_DEV              *Dev,
  OUT EFI_USBFN_MESSAGE          *Message,
  OUT EFI_USBFN_MESSAGE_PAYLOAD  *Payload
  )
{
  if (Dev->QueueHead == Dev->QueueTail) {
    return FALSE;
  }
  *Message = Dev->Queue[Dev->QueueHead].Message;
  CopyMem (Payload, &Dev->Queue[Dev->QueueHead].Payload, sizeof (EFI_USBFN_MESSAGE_PAYLOAD));
  Dev->QueueHead = (Dev->QueueHead + 1) % EVENT_QUEUE_SIZE;
  return TRUE;
}

STATIC
VOID
WriteFifo (
  IN UINT8        EpNum,
  IN CONST UINT8 *Src,
  IN UINTN        Len
  )
{
  UINTN Fifo = MTU3_MAC_BASE + MU3D_EP_FIFO (EpNum);
  UINTN Idx  = 0;

  while (Len - Idx >= 4) {
    UINT32 Val;
    CopyMem (&Val, Src + Idx, 4);
    MmioWrite32 (Fifo, Val);
    Idx += 4;
  }
  if ((Len - Idx) >= 2) {
    UINT16 Val16;
    CopyMem (&Val16, Src + Idx, 2);
    MmioWrite16 (Fifo, Val16);
    Idx += 2;
  }
  if (Idx < Len) {
    MmioWrite8 (Fifo, Src[Idx]);
  }
}

STATIC
VOID
ReadFifo (
  IN  UINT8  EpNum,
  OUT UINT8 *Dst,
  IN  UINTN  Len
  )
{
  UINTN Fifo = MTU3_MAC_BASE + MU3D_EP_FIFO (EpNum);
  UINTN Idx  = 0;

  while (Len - Idx >= 4) {
    UINT32 Val = MmioRead32 (Fifo);
    CopyMem (Dst + Idx, &Val, 4);
    Idx += 4;
  }
  if (Idx < Len) {
    UINT32 Val = MmioRead32 (Fifo);
    CopyMem (Dst + Idx, &Val, Len - Idx);
  }
}

STATIC
VOID
ResetBulkEndpointHw (
  IN UINT8   EpNum,
  IN BOOLEAN IsIn
  )
{
  UINT32 Bit = EP_RST (IsIn, EpNum);
  MmioOr32 (MTU3_MAC_BASE + U3D_EP_RST, Bit);
  MicroSecondDelay (1);
  MmioAnd32 (MTU3_MAC_BASE + U3D_EP_RST, ~Bit);
}

STATIC
VOID
ConfigureBulkEndpointHw (
  IN MTK_USBFN_DEV *Dev,
  IN UINT8          EpNum,
  IN BOOLEAN        IsIn,
  IN UINT16         MaxPkt
  )
{
  UINT32 FifoAddr;
  UINT32 SegSz;

  if (EpNum == 0 || EpNum >= MAX_ENDPOINTS) {
    return;
  }

  //
  // Non-overlapping 512-byte FIFO slots (in bytes; CSR2 takes 16-byte units via >> 4):
  // EP0: 0x000..0x03F. TX1..3: 0x0400, 0x0600, 0x0800. RX1..3: 0x0A00, 0x0C00, 0x0E00.
  //
  FifoAddr = (IsIn ? 0x0400U : 0x0A00U) + ((UINT32)(EpNum - 1U) * 0x0200U);
  SegSz    = (MaxPkt >= 512) ? 9U : 6U; // log2(512)=9, log2(64)=6

  ResetBulkEndpointHw (EpNum, IsIn);

  if (IsIn) {
    Dev->TxEp[EpNum].Enabled   = TRUE;
    Dev->TxEp[EpNum].MaxPacket = MaxPkt;
    Dev->TxEp[EpNum].Stalled   = FALSE;
    MmioWrite32 (MTU3_MAC_BASE + MU3D_EP_TXCR0 (EpNum), TX_TXMAXPKTSZ (MaxPkt));
    MmioWrite32 (MTU3_MAC_BASE + MU3D_EP_TXCR1 (EpNum), TX_TYPE_BULK);
    MmioWrite32 (MTU3_MAC_BASE + MU3D_EP_TXCR2 (EpNum), TX_FIFOSEGSIZE (SegSz) | TX_FIFOADDR (FifoAddr >> 4));
  } else {
    Dev->RxEp[EpNum].Enabled   = TRUE;
    Dev->RxEp[EpNum].MaxPacket = MaxPkt;
    Dev->RxEp[EpNum].Stalled   = FALSE;
    MmioWrite32 (MTU3_MAC_BASE + MU3D_EP_RXCR0 (EpNum), RX_RXMAXPKTSZ (MaxPkt));
    MmioWrite32 (MTU3_MAC_BASE + MU3D_EP_RXCR1 (EpNum), RX_TYPE_BULK);
    MmioWrite32 (MTU3_MAC_BASE + MU3D_EP_RXCR2 (EpNum), RX_FIFOSEGSIZE (SegSz) | RX_FIFOADDR (FifoAddr >> 4));
  }
}

STATIC
VOID
UpdateEndpointsForSpeed (
  IN MTK_USBFN_DEV *Dev
  )
{
  UINT16 BulkMaxPkt = (Dev->Speed == UsbBusSpeedHigh) ? 512 : 64;
  UINT8  Ep;

  for (Ep = 1; Ep < MAX_ENDPOINTS; Ep++) {
    if (Dev->TxEp[Ep].Enabled) {
      ConfigureBulkEndpointHw (Dev, Ep, TRUE, BulkMaxPkt);
    }
    if (Dev->RxEp[Ep].Enabled) {
      ConfigureBulkEndpointHw (Dev, Ep, FALSE, BulkMaxPkt);
    }
  }
}

STATIC
VOID
Ep0SendNextPacket (
  IN MTK_USBFN_DEV *Dev
  )
{
  UINTN  Remain = Dev->Ep0Xfer.Length - Dev->Ep0Xfer.Actual;
  UINTN  Chunk  = MIN (Remain, (UINTN)64);
  UINT32 Csr;

  if (Chunk > 0) {
    WriteFifo (0, Dev->Ep0Xfer.Buffer + Dev->Ep0Xfer.Actual, Chunk);
    Dev->Ep0Xfer.Actual += Chunk;
  }

  if (Chunk < 64 || (Dev->Ep0Xfer.Actual == Dev->Ep0Xfer.Length && !Dev->Ep0Xfer.ZlpNeeded)) {
    Dev->Ep0State = Ep0StateTxEnd;
  } else {
    Dev->Ep0State = Ep0StateTx;
  }

  Csr = MmioRead32 (MTU3_MAC_BASE + U3D_EP0CSR) & EP0_W1C_BITS;
  MmioWrite32 (MTU3_MAC_BASE + U3D_EP0CSR, Csr | EP0_TXPKTRDY);
}

STATIC
VOID
BulkTxSendNextPacket (
  IN MTK_USBFN_DEV *Dev,
  IN UINT8          EpNum
  )
{
  EP_XFER *Xfer = &Dev->TxEp[EpNum];
  UINT32   Csr0 = MmioRead32 (MTU3_MAC_BASE + MU3D_EP_TXCR0 (EpNum));
  UINTN    Remain;
  UINTN    Chunk;

  if (Xfer->Stalled) {
    return;
  }
  if ((Csr0 & (TX_TXPKTRDY | TX_FIFOFULL)) != 0 || (Csr0 & TX_FIFOEMPTY) == 0) {
    return;
  }

  Remain = Xfer->Length - Xfer->Actual;
  if (Remain == 0 && !Xfer->ZlpNeeded) {
    EFI_USBFN_MESSAGE_PAYLOAD Payload;
    if ((Csr0 & TX_FIFOEMPTY) == 0) {
      return;
    }
    Xfer->Active = FALSE;
    ZeroMem (&Payload, sizeof (Payload));
    Payload.utr.BytesTransferred = Xfer->Actual;
    Payload.utr.TransferStatus   = UsbTransferStatusComplete;
    Payload.utr.EndpointIndex    = EpNum;
    Payload.utr.Direction        = EfiUsbEndpointDirectionDeviceTx;
    Payload.utr.Buffer           = Xfer->Buffer;
    QueuePush (Dev, EfiUsbMsgEndpointStatusChangedTx, &Payload);
    return;
  }

  Chunk = MIN (Remain, (UINTN)Xfer->MaxPacket);
  if (Chunk > 0) {
    WriteFifo (EpNum, Xfer->Buffer + Xfer->Actual, Chunk);
    Xfer->Actual += Chunk;
  }
  if (Chunk < Xfer->MaxPacket) {
    Xfer->ZlpNeeded = FALSE;
  } else if (Xfer->Actual == Xfer->Length && Chunk == 0) {
    Xfer->ZlpNeeded = FALSE;
  }

  MmioWrite32 (MTU3_MAC_BASE + MU3D_EP_TXCR0 (EpNum), (Csr0 & TX_W1C_BITS) | TX_TXPKTRDY);
}

STATIC
VOID
PollHardware (
  IN MTK_USBFN_DEV *Dev
  )
{
  UINT32 CommonIntr;
  UINT32 LinkIntr;
  UINT32 EpIsr;
  UINT32 Csr;
  UINT8  Ep;

  //
  // If previous no-data SETUP was not stalled by class driver, complete status stage now.
  //
  if (Dev->Ep0State == Ep0StateNoDataPending) {
    Csr = MmioRead32 (MTU3_MAC_BASE + U3D_EP0CSR) & EP0_W1C_BITS;
    MmioWrite32 (MTU3_MAC_BASE + U3D_EP0CSR, Csr | EP0_SETUPPKTRDY | EP0_DATAEND);
    Dev->Ep0State = Ep0StateSetup;
  }

  //
  // 1. Common USB2 interrupts (Reset / Disconnect / Suspend / Resume)
  //
  CommonIntr = MmioRead32 (MTU3_MAC_BASE + U3D_COMMON_USB_INTR);
  if (CommonIntr != 0) {
    MmioWrite32 (MTU3_MAC_BASE + U3D_COMMON_USB_INTR, CommonIntr);

    if ((CommonIntr & RESET_INTR) != 0) {
      UINT32 DevConf = MmioRead32 (MTU3_MAC_BASE + U3D_DEVICE_CONF);
      DevConf &= ~DEV_ADDR_MSK;
      MmioWrite32 (MTU3_MAC_BASE + U3D_DEVICE_CONF, DevConf);

      Dev->Ep0State       = Ep0StateSetup;
      Dev->Ep0Xfer.Active = FALSE;
      for (Ep = 1; Ep < MAX_ENDPOINTS; Ep++) {
        Dev->TxEp[Ep].Active = FALSE;
        Dev->RxEp[Ep].Active = FALSE;
      }

      QueuePush (Dev, EfiUsbMsgBusEventReset, NULL);
    }

    if ((CommonIntr & DISCONN_INTR) != 0) {
      QueuePush (Dev, EfiUsbMsgBusEventDetach, NULL);
    }
    if ((CommonIntr & SUSPEND_INTR) != 0) {
      QueuePush (Dev, EfiUsbMsgBusEventSuspend, NULL);
    }
    if ((CommonIntr & RESUME_INTR) != 0) {
      QueuePush (Dev, EfiUsbMsgBusEventResume, NULL);
    }
  }

  //
  // 2. Speed change interrupt
  //
  LinkIntr = MmioRead32 (MTU3_MAC_BASE + U3D_DEV_LINK_INTR);
  if ((LinkIntr & SSUSB_DEV_SPEED_CHG_INTR) != 0) {
    UINT32                    Spd;
    EFI_USBFN_MESSAGE_PAYLOAD Payload;

    MmioWrite32 (MTU3_MAC_BASE + U3D_DEV_LINK_INTR, SSUSB_DEV_SPEED_CHG_INTR);
    Spd = SSUSB_DEV_SPEED (MmioRead32 (MTU3_MAC_BASE + U3D_DEVICE_CONF));
    if (Spd == MTU3_SPEED_HIGH) {
      Dev->Speed = UsbBusSpeedHigh;
    } else if (Spd == MTU3_SPEED_FULL) {
      Dev->Speed = UsbBusSpeedFull;
    } else {
      Dev->Speed = UsbBusSpeedUnknown;
    }

    if (Dev->Speed == UsbBusSpeedHigh || Dev->Speed == UsbBusSpeedFull) {
      MmioWrite32 (
        MTU3_MAC_BASE + U3D_USB20_LPM_PARAMETER,
        LPM_BESLDCK (0xF) | LPM_BESLCK (4) | LPM_BESLCK_U3 (0xA)
        );
      MmioOr32 (MTU3_MAC_BASE + U3D_POWER_MANAGEMENT, LPM_BESL_STALL | LPM_BESLD_STALL);
      UpdateEndpointsForSpeed (Dev);
      ZeroMem (&Payload, sizeof (Payload));
      Payload.ubs = Dev->Speed;
      QueuePush (Dev, EfiUsbMsgBusEventSpeed, &Payload);
    }
  }

  //
  // 3. EP0 state machine
  //
  EpIsr = MmioRead32 (MTU3_MAC_BASE + U3D_EPISR);
  if (EpIsr != 0) {
    MmioWrite32 (MTU3_MAC_BASE + U3D_EPISR, EpIsr);
    if ((EpIsr & SETUPENDISR) != 0) {
      Dev->Ep0State       = Ep0StateSetup;
      Dev->Ep0Xfer.Active = FALSE;
    }
  }

  Csr = MmioRead32 (MTU3_MAC_BASE + U3D_EP0CSR);
  if ((Csr & EP0_SENTSTALL) != 0) {
    MmioWrite32 (MTU3_MAC_BASE + U3D_EP0CSR, (Csr & EP0_W1C_BITS) | EP0_SENTSTALL);
    Csr = MmioRead32 (MTU3_MAC_BASE + U3D_EP0CSR);
    Dev->Ep0State       = Ep0StateSetup;
    Dev->Ep0Xfer.Active = FALSE;
  }

  switch (Dev->Ep0State) {
    case Ep0StateTx:
      if ((EpIsr & EP0ISR) != 0 && (Csr & EP0_FIFOFULL) == 0 && Dev->Ep0Xfer.Active) {
        Ep0SendNextPacket (Dev);
      }
      break;

    case Ep0StateTxEnd:
      if ((EpIsr & EP0ISR) != 0 && (Csr & EP0_FIFOFULL) == 0) {
        EFI_USBFN_MESSAGE_PAYLOAD Payload;
        MmioWrite32 (MTU3_MAC_BASE + U3D_EP0CSR, (Csr & EP0_W1C_BITS) | EP0_DATAEND);
        Dev->Ep0State = Ep0StateSetup;
        if (Dev->Ep0Xfer.Active) {
          Dev->Ep0Xfer.Active = FALSE;
          ZeroMem (&Payload, sizeof (Payload));
          Payload.utr.BytesTransferred = Dev->Ep0Xfer.Actual;
          Payload.utr.TransferStatus   = UsbTransferStatusComplete;
          Payload.utr.EndpointIndex    = 0;
          Payload.utr.Direction        = EfiUsbEndpointDirectionDeviceTx;
          Payload.utr.Buffer           = Dev->Ep0Xfer.Buffer;
          QueuePush (Dev, EfiUsbMsgEndpointStatusChangedTx, &Payload);
        }
      }
      break;

    case Ep0StateRx:
      if ((Csr & EP0_RXPKTRDY) != 0 && Dev->Ep0Xfer.Active) {
        UINT32 Count = MmioRead32 (MTU3_MAC_BASE + U3D_RXCOUNT0) & 0xFFFFU;
        UINTN  Space = Dev->Ep0Xfer.Length - Dev->Ep0Xfer.Actual;
        UINTN  Copy  = MIN ((UINTN)Count, Space);
        UINT32 Ack   = (Csr & EP0_W1C_BITS) | EP0_RXPKTRDY;

        if (Copy > 0) {
          ReadFifo (0, Dev->Ep0Xfer.Buffer + Dev->Ep0Xfer.Actual, Copy);
          Dev->Ep0Xfer.Actual += Copy;
        }

        if (Count < 64 || Dev->Ep0Xfer.Actual >= Dev->Ep0Xfer.Length) {
          EFI_USBFN_MESSAGE_PAYLOAD Payload;
          Ack |= EP0_DATAEND;
          Dev->Ep0State       = Ep0StateSetup;
          Dev->Ep0Xfer.Active = FALSE;
          ZeroMem (&Payload, sizeof (Payload));
          Payload.utr.BytesTransferred = Dev->Ep0Xfer.Actual;
          Payload.utr.TransferStatus   = UsbTransferStatusComplete;
          Payload.utr.EndpointIndex    = 0;
          Payload.utr.Direction        = EfiUsbEndpointDirectionDeviceRx;
          Payload.utr.Buffer           = Dev->Ep0Xfer.Buffer;
          QueuePush (Dev, EfiUsbMsgEndpointStatusChangedRx, &Payload);
        }
        MmioWrite32 (MTU3_MAC_BASE + U3D_EP0CSR, Ack);
      }
      break;

    case Ep0StateSetup:
      if ((Csr & EP0_SETUPPKTRDY) != 0) {
        UINT32 Len = MmioRead32 (MTU3_MAC_BASE + U3D_RXCOUNT0) & 0xFFFFU;
        if (Len == sizeof (EFI_USB_DEVICE_REQUEST)) {
          EFI_USB_DEVICE_REQUEST Req;
          ReadFifo (0, (UINT8 *)&Req, sizeof (Req));

          if ((Req.RequestType & 0x60) == USB_REQ_TYPE_STANDARD &&
              Req.Request == USB_REQ_SET_ADDRESS) {
            UINT32 DevConf = MmioRead32 (MTU3_MAC_BASE + U3D_DEVICE_CONF);
            DevConf = (DevConf & ~DEV_ADDR_MSK) | DEV_ADDR (Req.Value & 0x7FU);
            MmioWrite32 (MTU3_MAC_BASE + U3D_DEVICE_CONF, DevConf);
            MmioWrite32 (MTU3_MAC_BASE + U3D_EP0CSR, (Csr & EP0_W1C_BITS) | EP0_SETUPPKTRDY | EP0_DATAEND);
          } else {
            EFI_USBFN_MESSAGE_PAYLOAD Payload;
            if ((Req.RequestType & 0x7FU) == (USB_REQ_TYPE_STANDARD | USB_TARGET_ENDPOINT) &&
                Req.Request == USB_REQ_CLEAR_FEATURE &&
                Req.Value == USB_FEATURE_ENDPOINT_HALT) {
              UINT8   TargetEp = (UINT8)(Req.Index & 0x0FU);
              BOOLEAN IsIn     = (Req.Index & 0x80U) != 0;
              if (TargetEp > 0 && TargetEp < MAX_ENDPOINTS) {
                if (IsIn) {
                  UINT32 TxC0 = MmioRead32 (MTU3_MAC_BASE + MU3D_EP_TXCR0 (TargetEp)) & TX_W1C_BITS;
                  MmioWrite32 (MTU3_MAC_BASE + MU3D_EP_TXCR0 (TargetEp), (TxC0 & ~TX_SENDSTALL) | TX_SENTSTALL);
                  ResetBulkEndpointHw (TargetEp, TRUE);
                  Dev->TxEp[TargetEp].Stalled = FALSE;
                  Dev->TxEp[TargetEp].Actual  = 0;
                } else {
                  UINT32 RxC0 = MmioRead32 (MTU3_MAC_BASE + MU3D_EP_RXCR0 (TargetEp)) & RX_W1C_BITS;
                  MmioWrite32 (MTU3_MAC_BASE + MU3D_EP_RXCR0 (TargetEp), (RxC0 & ~RX_SENDSTALL) | RX_SENTSTALL);
                  ResetBulkEndpointHw (TargetEp, FALSE);
                  Dev->RxEp[TargetEp].Stalled = FALSE;
                  Dev->RxEp[TargetEp].Actual  = 0;
                }
              }
            } else if ((Req.RequestType & 0x7FU) == (USB_REQ_TYPE_STANDARD | USB_TARGET_DEVICE) &&
                       Req.Request == USB_REQ_SET_CONFIG) {
              for (Ep = 1; Ep < MAX_ENDPOINTS; Ep++) {
                if (Dev->TxEp[Ep].Enabled) {
                  UINT32 TxC0 = MmioRead32 (MTU3_MAC_BASE + MU3D_EP_TXCR0 (Ep)) & TX_W1C_BITS;
                  MmioWrite32 (MTU3_MAC_BASE + MU3D_EP_TXCR0 (Ep), (TxC0 & ~TX_SENDSTALL) | TX_SENTSTALL);
                  ResetBulkEndpointHw (Ep, TRUE);
                  Dev->TxEp[Ep].Stalled = FALSE;
                  Dev->TxEp[Ep].Active  = FALSE;
                }
                if (Dev->RxEp[Ep].Enabled) {
                  UINT32 RxC0 = MmioRead32 (MTU3_MAC_BASE + MU3D_EP_RXCR0 (Ep)) & RX_W1C_BITS;
                  MmioWrite32 (MTU3_MAC_BASE + MU3D_EP_RXCR0 (Ep), (RxC0 & ~RX_SENDSTALL) | RX_SENTSTALL);
                  ResetBulkEndpointHw (Ep, FALSE);
                  Dev->RxEp[Ep].Stalled = FALSE;
                  Dev->RxEp[Ep].Active  = FALSE;
                }
              }
            }
            if (Req.Length == 0) {
              Dev->Ep0State = Ep0StateNoDataPending;
            } else if ((Req.RequestType & 0x80) != 0) {
              MmioWrite32 (MTU3_MAC_BASE + U3D_EP0CSR, (Csr & EP0_W1C_BITS) | EP0_SETUPPKTRDY | EP0_DPHTX);
              Dev->Ep0State = Ep0StateTxWait;
            } else {
              MmioWrite32 (MTU3_MAC_BASE + U3D_EP0CSR, (Csr & EP0_W1C_BITS) | EP0_SETUPPKTRDY);
              Dev->Ep0State = Ep0StateRxWait;
            }
            ZeroMem (&Payload, sizeof (Payload));
            CopyMem (&Payload.udr, &Req, sizeof (Req));
            QueuePush (Dev, EfiUsbMsgSetupPacket, &Payload);
          }
        } else {
          MmioWrite32 (MTU3_MAC_BASE + U3D_EP0CSR, (Csr & EP0_W1C_BITS) | EP0_SETUPPKTRDY | EP0_SENDSTALL);
        }
      }
      break;

    default:
      break;
  }

  //
  // 4. Bulk Endpoints PIO polling
  //
  for (Ep = 1; Ep < MAX_ENDPOINTS; Ep++) {
    if (Dev->TxEp[Ep].Active) {
      BulkTxSendNextPacket (Dev, Ep);
    }
    if (Dev->RxEp[Ep].Active && !Dev->RxEp[Ep].Stalled) {
      UINT32 RxCsr0 = MmioRead32 (MTU3_MAC_BASE + MU3D_EP_RXCR0 (Ep));
      if ((RxCsr0 & RX_RXPKTRDY) != 0) {
        EP_XFER *Xfer   = &Dev->RxEp[Ep];
        UINT32   RxCsr3 = MmioRead32 (MTU3_MAC_BASE + MU3D_EP_RXCR3 (Ep));
        UINTN    PktLen = (RxCsr3 >> 16) & 0xFFFFU;
        if (PktLen == 0) {
          PktLen = RxCsr3 & 0xFFFFU;
        }
        UINTN    Space  = Xfer->Length - Xfer->Actual;
        UINTN    Copy   = MIN (PktLen, Space);

        if (Copy > 0) {
          ReadFifo (Ep, Xfer->Buffer + Xfer->Actual, Copy);
          Xfer->Actual += Copy;
        }
        MmioWrite32 (MTU3_MAC_BASE + MU3D_EP_RXCR0 (Ep), (RxCsr0 & RX_W1C_BITS) | RX_RXPKTRDY);

        if (Xfer->Actual >= Xfer->Length || PktLen < Xfer->MaxPacket) {
          EFI_USBFN_MESSAGE_PAYLOAD Payload;
          Xfer->Active = FALSE;
          ZeroMem (&Payload, sizeof (Payload));
          Payload.utr.BytesTransferred = Xfer->Actual;
          Payload.utr.TransferStatus   = UsbTransferStatusComplete;
          Payload.utr.EndpointIndex    = Ep;
          Payload.utr.Direction        = EfiUsbEndpointDirectionDeviceRx;
          Payload.utr.Buffer           = Xfer->Buffer;
          QueuePush (Dev, EfiUsbMsgEndpointStatusChangedRx, &Payload);
        }
      }
    }
  }
}

STATIC
EFI_STATUS
EFIAPI
MtkUsbFnDetectPort (
  IN  EFI_USBFN_IO_PROTOCOL *This,
  OUT EFI_USBFN_PORT_TYPE   *PortType
  )
{
  if (PortType == NULL) {
    return EFI_INVALID_PARAMETER;
  }
  *PortType = EfiUsbStandardDownstreamPort;
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
MtkUsbFnConfigureEnableEndpoints (
  IN  EFI_USBFN_IO_PROTOCOL *This,
  OUT EFI_USB_DEVICE_INFO   *DeviceInfo
  )
{
  MTK_USBFN_DEV *Dev = &mUsbFnDev;
  UINTN          CfgIdx;
  UINTN          IfcIdx;
  UINTN          EpIdx;

  if (DeviceInfo == NULL || DeviceInfo->DeviceDescriptor == NULL || DeviceInfo->ConfigInfoTable == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  for (CfgIdx = 0; CfgIdx < DeviceInfo->DeviceDescriptor->NumConfigurations; CfgIdx++) {
    EFI_USB_CONFIG_INFO *Cfg = DeviceInfo->ConfigInfoTable[CfgIdx];
    if (Cfg == NULL || Cfg->ConfigDescriptor == NULL || Cfg->InterfaceInfoTable == NULL) {
      continue;
    }
    for (IfcIdx = 0; IfcIdx < Cfg->ConfigDescriptor->NumInterfaces; IfcIdx++) {
      EFI_USB_INTERFACE_INFO *Ifc = Cfg->InterfaceInfoTable[IfcIdx];
      if (Ifc == NULL || Ifc->InterfaceDescriptor == NULL || Ifc->EndpointDescriptorTable == NULL) {
        continue;
      }
      for (EpIdx = 0; EpIdx < Ifc->InterfaceDescriptor->NumEndpoints; EpIdx++) {
        EFI_USB_ENDPOINT_DESCRIPTOR *EpDesc = Ifc->EndpointDescriptorTable[EpIdx];
        UINT8                        EpNum;
        BOOLEAN                      IsIn;
        if (EpDesc == NULL) {
          continue;
        }
        EpNum = EpDesc->EndpointAddress & 0x0FU;
        IsIn  = (EpDesc->EndpointAddress & 0x80U) != 0;
        if (EpNum > 0 && EpNum < MAX_ENDPOINTS) {
          ConfigureBulkEndpointHw (Dev, EpNum, IsIn, 512);
        }
      }
    }
  }

  //
  // Force VBUS valid and pull up D+ (SOFT_CONN)
  //
  MmioAnd32 (MTU3_IPPC_BASE + U3D_SSUSB_U2_CTRL_0P, ~SSUSB_U2_PORT_OTG_SEL);
  MmioOr32 (MTU3_MAC_BASE + U3D_MISC_CTRL, VBUS_FRC_EN | VBUS_ON);
  MmioOr32 (MTU3_MAC_BASE + U3D_POWER_MANAGEMENT, SOFT_CONN);
  Dev->Connected = TRUE;

  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
MtkUsbFnGetEndpointMaxPacketSize (
  IN  EFI_USBFN_IO_PROTOCOL *This,
  IN  EFI_USB_ENDPOINT_TYPE  EndpointType,
  IN  EFI_USB_BUS_SPEED      BusSpeed,
  OUT UINT16                *MaxPacketSize
  )
{
  if (MaxPacketSize == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  if (EndpointType == UsbEndpointControl) {
    *MaxPacketSize = 64;
  } else if (EndpointType == UsbEndpointBulk) {
    *MaxPacketSize = (BusSpeed == UsbBusSpeedFull) ? 64 : 512;
  } else {
    return EFI_UNSUPPORTED;
  }

  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
MtkUsbFnGetDeviceInfo (
  IN     EFI_USBFN_IO_PROTOCOL    *This,
  IN     EFI_USBFN_DEVICE_INFO_ID  Id,
  IN OUT UINTN                    *BufferSize,
  OUT    VOID                     *Buffer OPTIONAL
  )
{
  CONST CHAR16 *Str;
  UINTN         Len;

  if (BufferSize == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  switch (Id) {
    case EfiUsbDeviceInfoSerialNumber:
      Str = L"MT6878GALAXIAN01";
      break;
    case EfiUsbDeviceInfoManufacturerName:
      Str = L"Nothing";
      break;
    case EfiUsbDeviceInfoProductName:
      Str = L"Phone 3a Lite UEFI";
      break;
    default:
      return EFI_INVALID_PARAMETER;
  }

  Len = StrSize (Str);
  if (Buffer == NULL || *BufferSize < Len) {
    *BufferSize = Len;
    return EFI_BUFFER_TOO_SMALL;
  }

  CopyMem (Buffer, Str, Len);
  *BufferSize = Len;
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
MtkUsbFnGetVendorIdProductId (
  IN  EFI_USBFN_IO_PROTOCOL *This,
  OUT UINT16                *Vid,
  OUT UINT16                *Pid
  )
{
  if (Vid == NULL || Pid == NULL) {
    return EFI_INVALID_PARAMETER;
  }
  *Vid = 0x0E8D;
  *Pid = 0x201C;
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
MtkUsbFnAbortTransfer (
  IN EFI_USBFN_IO_PROTOCOL        *This,
  IN UINT8                         EndpointIndex,
  IN EFI_USBFN_ENDPOINT_DIRECTION  Direction
  )
{
  MTK_USBFN_DEV *Dev = &mUsbFnDev;

  if (EndpointIndex >= MAX_ENDPOINTS) {
    return EFI_INVALID_PARAMETER;
  }

  if (EndpointIndex == 0) {
    Dev->Ep0Xfer.Active = FALSE;
    Dev->Ep0State       = Ep0StateSetup;
    return EFI_SUCCESS;
  }

  if (Direction == EfiUsbEndpointDirectionDeviceTx) {
    Dev->TxEp[EndpointIndex].Active = FALSE;
    ResetBulkEndpointHw (EndpointIndex, TRUE);
  } else {
    Dev->RxEp[EndpointIndex].Active = FALSE;
    ResetBulkEndpointHw (EndpointIndex, FALSE);
  }

  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
MtkUsbFnGetEndpointStallState (
  IN     EFI_USBFN_IO_PROTOCOL        *This,
  IN     UINT8                         EndpointIndex,
  IN     EFI_USBFN_ENDPOINT_DIRECTION  Direction,
  IN OUT BOOLEAN                      *State
  )
{
  MTK_USBFN_DEV *Dev = &mUsbFnDev;

  if (State == NULL || EndpointIndex >= MAX_ENDPOINTS) {
    return EFI_INVALID_PARAMETER;
  }

  if (EndpointIndex == 0) {
    *State = FALSE;
  } else if (Direction == EfiUsbEndpointDirectionDeviceTx) {
    *State = Dev->TxEp[EndpointIndex].Stalled;
  } else {
    *State = Dev->RxEp[EndpointIndex].Stalled;
  }

  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
MtkUsbFnSetEndpointStallState (
  IN     EFI_USBFN_IO_PROTOCOL        *This,
  IN     UINT8                         EndpointIndex,
  IN     EFI_USBFN_ENDPOINT_DIRECTION  Direction,
  IN OUT BOOLEAN                      *State
  )
{
  MTK_USBFN_DEV *Dev = &mUsbFnDev;

  if (State == NULL || EndpointIndex >= MAX_ENDPOINTS) {
    return EFI_INVALID_PARAMETER;
  }

  if (EndpointIndex == 0) {
    if (*State) {
      UINT32 Csr = MmioRead32 (MTU3_MAC_BASE + U3D_EP0CSR) & EP0_W1C_BITS;
      if (Dev->Ep0State == Ep0StateNoDataPending) {
        Csr |= EP0_SETUPPKTRDY;
      }
      MmioWrite32 (MTU3_MAC_BASE + U3D_EP0CSR, Csr | EP0_SENDSTALL);
      Dev->Ep0State       = Ep0StateSetup;
      Dev->Ep0Xfer.Active = FALSE;
    }
    return EFI_SUCCESS;
  }

  if (Direction == EfiUsbEndpointDirectionDeviceTx) {
    UINT32 Csr0 = MmioRead32 (MTU3_MAC_BASE + MU3D_EP_TXCR0 (EndpointIndex)) & TX_W1C_BITS;
    if (*State) {
      MmioWrite32 (MTU3_MAC_BASE + MU3D_EP_TXCR0 (EndpointIndex), Csr0 | TX_SENDSTALL);
    } else {
      MmioWrite32 (MTU3_MAC_BASE + MU3D_EP_TXCR0 (EndpointIndex), (Csr0 & ~TX_SENDSTALL) | TX_SENTSTALL);
      ResetBulkEndpointHw (EndpointIndex, TRUE);
    }
    Dev->TxEp[EndpointIndex].Stalled = *State;
  } else {
    UINT32 Csr0 = MmioRead32 (MTU3_MAC_BASE + MU3D_EP_RXCR0 (EndpointIndex)) & RX_W1C_BITS;
    if (*State) {
      MmioWrite32 (MTU3_MAC_BASE + MU3D_EP_RXCR0 (EndpointIndex), Csr0 | RX_SENDSTALL);
    } else {
      MmioWrite32 (MTU3_MAC_BASE + MU3D_EP_RXCR0 (EndpointIndex), (Csr0 & ~RX_SENDSTALL) | RX_SENTSTALL);
      ResetBulkEndpointHw (EndpointIndex, FALSE);
    }
    Dev->RxEp[EndpointIndex].Stalled = *State;
  }

  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
MtkUsbFnEventHandler (
  IN     EFI_USBFN_IO_PROTOCOL      *This,
  OUT    EFI_USBFN_MESSAGE          *Message,
  IN OUT UINTN                      *PayloadSize,
  OUT    EFI_USBFN_MESSAGE_PAYLOAD  *Payload
  )
{
  MTK_USBFN_DEV *Dev = &mUsbFnDev;

  if (Message == NULL || PayloadSize == NULL || Payload == NULL) {
    return EFI_INVALID_PARAMETER;
  }
  if (*PayloadSize < sizeof (EFI_USBFN_MESSAGE_PAYLOAD)) {
    *PayloadSize = sizeof (EFI_USBFN_MESSAGE_PAYLOAD);
    return EFI_BUFFER_TOO_SMALL;
  }

  if (Dev->Started) {
    PollHardware (Dev);
  }

  if (!QueuePop (Dev, Message, Payload)) {
    *Message = EfiUsbMsgNone;
  }
  *PayloadSize = sizeof (EFI_USBFN_MESSAGE_PAYLOAD);
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
MtkUsbFnTransfer (
  IN     EFI_USBFN_IO_PROTOCOL        *This,
  IN     UINT8                         EndpointIndex,
  IN     EFI_USBFN_ENDPOINT_DIRECTION  Direction,
  IN OUT UINTN                        *BufferSize,
  IN OUT VOID                         *Buffer
  )
{
  MTK_USBFN_DEV *Dev = &mUsbFnDev;

  if (BufferSize == NULL || EndpointIndex >= MAX_ENDPOINTS) {
    return EFI_INVALID_PARAMETER;
  }
  if (*BufferSize > 0 && Buffer == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  if (EndpointIndex == 0) {
    Dev->Ep0Xfer.Active    = TRUE;
    Dev->Ep0Xfer.Buffer    = (UINT8 *)Buffer;
    Dev->Ep0Xfer.Length    = *BufferSize;
    Dev->Ep0Xfer.Actual    = 0;
    Dev->Ep0Xfer.ZlpNeeded = FALSE;

    if (Direction == EfiUsbEndpointDirectionDeviceTx) {
      Ep0SendNextPacket (Dev);
    } else {
      Dev->Ep0State = Ep0StateRx;
    }
    return EFI_SUCCESS;
  }

  if (Direction == EfiUsbEndpointDirectionDeviceTx) {
    EP_XFER *Xfer = &Dev->TxEp[EndpointIndex];
    Xfer->Active    = TRUE;
    Xfer->Buffer    = (UINT8 *)Buffer;
    Xfer->Length    = *BufferSize;
    Xfer->Actual    = 0;
    Xfer->ZlpNeeded = Dev->ZeroLengthTerm && (*BufferSize > 0) && ((*BufferSize % Xfer->MaxPacket) == 0);
    BulkTxSendNextPacket (Dev, EndpointIndex);
  } else {
    EP_XFER *Xfer = &Dev->RxEp[EndpointIndex];
    Xfer->Active    = TRUE;
    Xfer->Buffer    = (UINT8 *)Buffer;
    Xfer->Length    = *BufferSize;
    Xfer->Actual    = 0;
    Xfer->ZlpNeeded = FALSE;
  }

  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
MtkUsbFnGetMaxTransferSize (
  IN  EFI_USBFN_IO_PROTOCOL *This,
  OUT UINTN                 *MaxTransferSize
  )
{
  if (MaxTransferSize == NULL) {
    return EFI_INVALID_PARAMETER;
  }
  *MaxTransferSize = MAX_TRANSFER_SIZE;
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
MtkUsbFnAllocateTransferBuffer (
  IN  EFI_USBFN_IO_PROTOCOL *This,
  IN  UINTN                  Size,
  OUT VOID                 **Buffer
  )
{
  if (Buffer == NULL || Size == 0) {
    return EFI_INVALID_PARAMETER;
  }
  *Buffer = AllocatePool (Size);
  return (*Buffer != NULL) ? EFI_SUCCESS : EFI_OUT_OF_RESOURCES;
}

STATIC
EFI_STATUS
EFIAPI
MtkUsbFnFreeTransferBuffer (
  IN EFI_USBFN_IO_PROTOCOL *This,
  IN VOID                  *Buffer
  )
{
  if (Buffer == NULL) {
    return EFI_INVALID_PARAMETER;
  }
  FreePool (Buffer);
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
MtkUsbFnStartController (
  IN EFI_USBFN_IO_PROTOCOL *This
  )
{
  MTK_USBFN_DEV *Dev = &mUsbFnDev;
  UINTN          Retry;
  UINT32         Sts1;
  UINT32         Sts2;

  if (Dev->Started) {
    return EFI_SUCCESS;
  }

  //
  // 1. Ungate USB clocks (topckgen CLK_CFG_8 + pericfg_ao PERI_AO1)
  //
  MmioWrite32 (TOPCKGEN_BASE + CLK_CFG_8_CLR, TOP_MUX_USB_TOP_PDN | TOP_MUX_USB_XHCI_PDN);
  MmioWrite32 (TOPCKGEN_BASE + CLK_CFG_UPDATE1, TOP_MUX_USB_TOP_UPD | TOP_MUX_USB_XHCI_UPD);
  MmioWrite32 (PERICFG_AO_BASE + PERI_AO1_CLR, PERIAO1_SSUSB0_FRMCNT);
  MicroSecondDelay (50);

  //
  // 2. Initialize xsphy USB2 PHY in device mode (clear LK suspend/pulldown/uart/gpio overrides)
  //
  MmioAnd32 (XSPHY_BASE + XSP_U2PHYDTM0, ~P2C_DTM0_CLEAR_MASK);
  MmioAnd32 (XSPHY_BASE + XSP_U2PHYACR4, ~P2C_U2_GPIO_CTR_MSK);
  MmioAnd32 (XSPHY_BASE + XSP_USBPHYACR6, ~P2A6_RG_BC11_SW_EN);
  MmioOr32 (XSPHY_BASE + XSP_USBPHYACR0, P2A0_RG_INTR_EN);
  MmioOr32 (XSPHY_BASE + XSP_USBPHYACR6, P2A6_RG_OTG_VBUSCMP_EN);
  MmioAndThenOr32 (
    XSPHY_BASE + XSP_U2PHYDTM1,
    ~(P2D_RG_UART_EN | P2D_RG_VBUSVALID | P2D_RG_AVALID | P2D_RG_SESSEND),
    P2D_FORCE_VBUSVALID | P2D_FORCE_AVALID | P2D_FORCE_SESSEND | P2D_FORCE_IDDIG |
    P2D_RG_VBUSVALID | P2D_RG_AVALID | P2D_RG_BVALID | P2D_RG_IDDIG
    );

  //
  // 3. Reset & power up IPPC device IP + U2 port 0
  //
  MmioOr32 (MTU3_IPPC_BASE + U3D_SSUSB_IP_PW_CTRL0, SSUSB_IP_SW_RST);
  MicroSecondDelay (100);
  MmioAnd32 (MTU3_IPPC_BASE + U3D_SSUSB_IP_PW_CTRL0, ~SSUSB_IP_SW_RST);
  MicroSecondDelay (50);

  MmioAnd32 (MTU3_IPPC_BASE + U3D_SSUSB_IP_PW_CTRL2, ~SSUSB_IP_DEV_PDN);
  MmioAndThenOr32 (
    MTU3_IPPC_BASE + U3D_SSUSB_U2_CTRL_0P,
    ~(SSUSB_U2_PORT_DIS | SSUSB_U2_PORT_PDN | SSUSB_U2_PORT_HOST_SEL),
    SSUSB_U2_PORT_FORCE_IDDIG | SSUSB_U2_PORT_RG_IDDIG
    );

  for (Retry = 0; Retry < 500; Retry++) {
    Sts1 = MmioRead32 (MTU3_IPPC_BASE + U3D_SSUSB_IP_PW_STS1);
    Sts2 = MmioRead32 (MTU3_IPPC_BASE + U3D_SSUSB_IP_PW_STS2);
    if ((Sts1 & (SSUSB_SYSPLL_STABLE | SSUSB_REF_RST_B_STS | SSUSB_SYS125_RST_B_STS)) ==
        (SSUSB_SYSPLL_STABLE | SSUSB_REF_RST_B_STS | SSUSB_SYS125_RST_B_STS) &&
        (Sts2 & SSUSB_U2_MAC_SYS_RST_B_STS) != 0) {
      break;
    }
    MicroSecondDelay (100);
  }

  //
  // 4. Configure MAC for USB 2.0 High-Speed Device (PIO, polling mode)
  //
  MmioWrite32 (MTU3_MAC_BASE + U3D_LV1IECR, 0xFFFFFFFFU);
  MmioWrite32 (MTU3_MAC_BASE + U3D_EPIECR, 0xFFFFFFFFU);
  MmioWrite32 (MTU3_MAC_BASE + U3D_COMMON_USB_INTR_ENABLE, 0);
  MmioWrite32 (MTU3_MAC_BASE + U3D_DEV_LINK_INTR_ENABLE, 0);

  // Clear pending status bits (W1C)
  MmioWrite32 (MTU3_MAC_BASE + U3D_EPISR, 0xFFFFFFFFU);
  MmioWrite32 (MTU3_MAC_BASE + U3D_COMMON_USB_INTR, 0xFFFFFFFFU);
  MmioWrite32 (MTU3_MAC_BASE + U3D_DEV_LINK_INTR, 0xFFFFFFFFU);

  MmioAnd32 (MTU3_MAC_BASE + U3D_LINK_RESET_INFO, ~WTCHRP_MSK);
  MmioAndThenOr32 (
    MTU3_MAC_BASE + U3D_POWER_MANAGEMENT,
    ~SOFT_CONN,
    HS_ENABLE | LPM_HRWE
    );
  MmioWrite32 (MTU3_MAC_BASE + U3D_EP0CSR, EP0_MAXPKTSZ (64));

  // Enable status generation (we poll ISR registers directly without GIC IRQ)
  MmioWrite32 (MTU3_MAC_BASE + U3D_COMMON_USB_INTR_ENABLE, RESET_INTR | DISCONN_INTR | SUSPEND_INTR | RESUME_INTR);
  MmioWrite32 (MTU3_MAC_BASE + U3D_DEV_LINK_INTR_ENABLE, SSUSB_DEV_SPEED_CHG_INTR);
  MmioWrite32 (MTU3_MAC_BASE + U3D_EPIESR, EP0ISR | SETUPENDISR);

  Dev->QueueHead = 0;
  Dev->QueueTail = 0;
  Dev->Ep0State  = Ep0StateSetup;
  Dev->Speed     = UsbBusSpeedUnknown;
  Dev->Started   = TRUE;

  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
MtkUsbFnStopController (
  IN EFI_USBFN_IO_PROTOCOL *This
  )
{
  MTK_USBFN_DEV *Dev = &mUsbFnDev;

  if (!Dev->Started) {
    return EFI_SUCCESS;
  }

  MmioAnd32 (MTU3_MAC_BASE + U3D_POWER_MANAGEMENT, ~SOFT_CONN);
  MmioAnd32 (MTU3_MAC_BASE + U3D_MISC_CTRL, ~(VBUS_FRC_EN | VBUS_ON));
  MmioWrite32 (MTU3_MAC_BASE + U3D_COMMON_USB_INTR_ENABLE, 0);
  MmioWrite32 (MTU3_MAC_BASE + U3D_DEV_LINK_INTR_ENABLE, 0);
  MmioWrite32 (MTU3_MAC_BASE + U3D_EPIECR, 0xFFFFFFFFU);

  Dev->Connected = FALSE;
  Dev->Started   = FALSE;
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
MtkUsbFnSetEndpointPolicy (
  IN EFI_USBFN_IO_PROTOCOL        *This,
  IN UINT8                         EndpointIndex,
  IN EFI_USBFN_ENDPOINT_DIRECTION  Direction,
  IN EFI_USBFN_POLICY_TYPE         PolicyType,
  IN UINTN                         BufferSize,
  IN VOID                         *Buffer
  )
{
  if (Buffer == NULL) {
    return EFI_INVALID_PARAMETER;
  }
  if (PolicyType == EfiUsbPolicyZeroLengthTermination && BufferSize >= sizeof (BOOLEAN)) {
    mUsbFnDev.ZeroLengthTerm = *(BOOLEAN *)Buffer;
    return EFI_SUCCESS;
  }
  return EFI_UNSUPPORTED;
}

STATIC
EFI_STATUS
EFIAPI
MtkUsbFnGetEndpointPolicy (
  IN     EFI_USBFN_IO_PROTOCOL        *This,
  IN     UINT8                         EndpointIndex,
  IN     EFI_USBFN_ENDPOINT_DIRECTION  Direction,
  IN     EFI_USBFN_POLICY_TYPE         PolicyType,
  IN OUT UINTN                        *BufferSize,
  IN OUT VOID                         *Buffer
  )
{
  if (BufferSize == NULL || Buffer == NULL) {
    return EFI_INVALID_PARAMETER;
  }
  if (PolicyType == EfiUsbPolicyMaxTransactionSize) {
    if (*BufferSize < sizeof (UINTN)) {
      *BufferSize = sizeof (UINTN);
      return EFI_BUFFER_TOO_SMALL;
    }
    *(UINTN *)Buffer = MAX_TRANSFER_SIZE;
    *BufferSize      = sizeof (UINTN);
    return EFI_SUCCESS;
  }
  if (PolicyType == EfiUsbPolicyZeroLengthTerminationSupport ||
      PolicyType == EfiUsbPolicyZeroLengthTermination) {
    if (*BufferSize < sizeof (BOOLEAN)) {
      *BufferSize = sizeof (BOOLEAN);
      return EFI_BUFFER_TOO_SMALL;
    }
    *(BOOLEAN *)Buffer = (PolicyType == EfiUsbPolicyZeroLengthTerminationSupport) ? TRUE : mUsbFnDev.ZeroLengthTerm;
    *BufferSize        = sizeof (BOOLEAN);
    return EFI_SUCCESS;
  }
  return EFI_UNSUPPORTED;
}

EFI_STATUS
EFIAPI
MtkUsbFnDxeEntryPoint (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE *SystemTable
  )
{
  EFI_HANDLE Handle = NULL;

  ZeroMem (&mUsbFnDev, sizeof (mUsbFnDev));
  mUsbFnDev.Protocol.Revision                 = EFI_USBFN_IO_PROTOCOL_REVISION;
  mUsbFnDev.Protocol.DetectPort               = MtkUsbFnDetectPort;
  mUsbFnDev.Protocol.ConfigureEnableEndpoints = MtkUsbFnConfigureEnableEndpoints;
  mUsbFnDev.Protocol.GetEndpointMaxPacketSize = MtkUsbFnGetEndpointMaxPacketSize;
  mUsbFnDev.Protocol.GetDeviceInfo            = MtkUsbFnGetDeviceInfo;
  mUsbFnDev.Protocol.GetVendorIdProductId     = MtkUsbFnGetVendorIdProductId;
  mUsbFnDev.Protocol.AbortTransfer            = MtkUsbFnAbortTransfer;
  mUsbFnDev.Protocol.GetEndpointStallState    = MtkUsbFnGetEndpointStallState;
  mUsbFnDev.Protocol.SetEndpointStallState    = MtkUsbFnSetEndpointStallState;
  mUsbFnDev.Protocol.EventHandler             = MtkUsbFnEventHandler;
  mUsbFnDev.Protocol.Transfer                 = MtkUsbFnTransfer;
  mUsbFnDev.Protocol.GetMaxTransferSize       = MtkUsbFnGetMaxTransferSize;
  mUsbFnDev.Protocol.AllocateTransferBuffer   = MtkUsbFnAllocateTransferBuffer;
  mUsbFnDev.Protocol.FreeTransferBuffer       = MtkUsbFnFreeTransferBuffer;
  mUsbFnDev.Protocol.StartController          = MtkUsbFnStartController;
  mUsbFnDev.Protocol.StopController           = MtkUsbFnStopController;
  mUsbFnDev.Protocol.SetEndpointPolicy        = MtkUsbFnSetEndpointPolicy;
  mUsbFnDev.Protocol.GetEndpointPolicy        = MtkUsbFnGetEndpointPolicy;

  return gBS->InstallMultipleProtocolInterfaces (
                &Handle,
                &gEfiUsbFunctionIoProtocolGuid,
                &mUsbFnDev.Protocol,
                NULL
                );
}
