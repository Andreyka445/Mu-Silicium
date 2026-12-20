#include <Uefi.h>
#include <Library/BaseMemoryLib.h>
#include <Library/IoLib.h>
#include <Library/KeypadDeviceLib.h>
#include <Library/DebugLib.h>

//
// MT6878 GPIO (Pinctrl base 0x10005000, mapped in MemoryMapLib)
//   DIN0 (GPIO  0..31): 0x10005200
//   DIN1 (GPIO 32..63): 0x10005210
//
#define MT6878_GPIO_DIN1       0x10005210UL
#define GALAXIAN_VOLDOWN_BIT   (1U << (54 - 32))   // GPIO 54

//
// MT6878 PMIF / SPMI (base 0x1CC04000, soc_chan = 2)
//   MT6363 slave id = 4, TOPSTATUS = 0x1E
//   PWRKEY = bit 1, HOMEKEY/VOLUP = bit 3
//
#define MT6878_PMIF_SWINF2_ACC     0x1CC04880UL
#define MT6878_PMIF_SWINF2_RDATA   0x1CC04894UL
#define MT6878_PMIF_SWINF2_VLD_CLR 0x1CC048A4UL
#define MT6878_PMIF_SWINF2_STA     0x1CC048A8UL

#define PMIF_SWINF_IDLE            0x00U
#define PMIF_SWINF_WFVLDCLR        0x06U
#define PMIF_GET_SWINF(x)          (((x) >> 1) & 0x7U)
#define PMIF_CMD_EXT_REG_LONG      3U
#define PMIF_POLL_LIMIT            10000U

#define MT6363_SID                 4U
#define MT6363_TOPSTATUS_ADDR      0x1EU
#define MT6363_PWRKEY_BIT          (1U << 1)
#define MT6363_HOMEKEY_BIT         (1U << 3)

#define MS2NS(ms)                  (((UINT64)(ms)) * 1000000ULL)

typedef enum {
  KEY_SRC_GPIO_VOLDOWN,
  KEY_SRC_PMIC_VOLUP,
  KEY_SRC_PMIC_POWER,
} KEY_SRC;

typedef struct {
  KEY_CONTEXT Ctx;
  KEY_SRC     Src;
} KEY_ENTRY;

STATIC KEY_ENTRY mKeys[] = {
  { .Src = KEY_SRC_PMIC_VOLUP   },
  { .Src = KEY_SRC_GPIO_VOLDOWN },
  { .Src = KEY_SRC_PMIC_POWER   },
};

STATIC BOOLEAN mHaveBase   = FALSE;
STATIC BOOLEAN mBaseVdHigh = TRUE;
STATIC BOOLEAN mBaseVuHigh = TRUE;
STATIC BOOLEAN mBasePwHigh = TRUE;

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
VOID
UpdateKeyState (
  IN OUT KEY_CONTEXT       *Ctx,
  IN     KEYPAD_RETURN_API *KeypadReturnApi,
  IN     BOOLEAN            IsPressed,
  IN     UINT64             Delta
  )
{
  Ctx->Time += Delta;

  switch (Ctx->State) {
    case KEYSTATE_RELEASED:
      if (IsPressed) {
        Ctx->Time      = 0;
        Ctx->Repeat    = FALSE;
        Ctx->Longpress = FALSE;
        Ctx->State     = KEYSTATE_PRESSED;
        KeypadReturnApi->PushEfikeyBufTail (KeypadReturnApi, &Ctx->KeyData);
      }
      break;

    case KEYSTATE_PRESSED:
      if (!IsPressed) {
        Ctx->Time      = 0;
        Ctx->Repeat    = FALSE;
        Ctx->Longpress = FALSE;
        Ctx->State     = KEYSTATE_RELEASED;
      } else {
        UINT64 Threshold = Ctx->Repeat ? MS2NS (150) : MS2NS (500);
        if (Ctx->Time >= Threshold) {
          Ctx->Time   = 0;
          Ctx->Repeat = TRUE;
          KeypadReturnApi->PushEfikeyBufTail (KeypadReturnApi, &Ctx->KeyData);
        }
      }
      break;

    default:
      Ctx->State     = KEYSTATE_RELEASED;
      Ctx->Time      = 0;
      Ctx->Repeat    = FALSE;
      Ctx->Longpress = FALSE;
      break;
  }
}

EFI_STATUS
EFIAPI
KeypadDeviceReset (KEYPAD_DEVICE_PROTOCOL *This)
{
  for (UINTN i = 0; i < ARRAY_SIZE (mKeys); i++) {
    ZeroMem (&mKeys[i].Ctx, sizeof (mKeys[i].Ctx));
    mKeys[i].Ctx.State = KEYSTATE_RELEASED;
  }

  mKeys[0].Ctx.KeyData.Key.ScanCode    = SCAN_UP;
  mKeys[1].Ctx.KeyData.Key.ScanCode    = SCAN_DOWN;
  mKeys[2].Ctx.KeyData.Key.UnicodeChar = CHAR_CARRIAGE_RETURN;

  mHaveBase = FALSE;
  return EFI_SUCCESS;
}

EFI_STATUS
KeypadDeviceGetKeys (
  KEYPAD_DEVICE_PROTOCOL *This,
  KEYPAD_RETURN_API      *KeypadReturnApi,
  UINT64                  Delta
  )
{
  UINT32  Din1    = MmioRead32 (MT6878_GPIO_DIN1);
  UINT8   TopStat = 0;
  BOOLEAN PmicOk  = PmicReadReg8 (MT6363_SID, MT6363_TOPSTATUS_ADDR, &TopStat);

  BOOLEAN VdHigh = ((Din1 & GALAXIAN_VOLDOWN_BIT) != 0);
  BOOLEAN VuHigh = PmicOk ? ((TopStat & MT6363_HOMEKEY_BIT) != 0) : TRUE;
  BOOLEAN PwHigh = PmicOk ? ((TopStat & MT6363_PWRKEY_BIT) != 0) : TRUE;

  if (!mHaveBase) {
    mBaseVdHigh = VdHigh;
    mBaseVuHigh = VuHigh;
    mBasePwHigh = PwHigh;
    mHaveBase   = TRUE;
  }

  for (UINTN i = 0; i < ARRAY_SIZE (mKeys); i++) {
    BOOLEAN IsPressed = FALSE;
    switch (mKeys[i].Src) {
      case KEY_SRC_GPIO_VOLDOWN:
        IsPressed = (VdHigh != mBaseVdHigh);
        break;
      case KEY_SRC_PMIC_VOLUP:
        IsPressed = PmicOk && (VuHigh != mBaseVuHigh);
        break;
      case KEY_SRC_PMIC_POWER:
        IsPressed = PmicOk && (PwHigh != mBasePwHigh);
        break;
    }
    UpdateKeyState (&mKeys[i].Ctx, KeypadReturnApi, IsPressed, Delta);
  }

  return EFI_SUCCESS;
}
