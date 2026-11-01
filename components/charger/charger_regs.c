/**
 * @file charger_regs.c
 * @brief SY6974B 寄存器位域纯逻辑实现, 不含任何 I2C 依赖 (主机端可测)。
 */
#include "charger_regs.h"

chg_vbus_t chg_decode_vbus(uint8_t reg08)
{
    switch ((reg08 >> 5) & 0x07) {
    case 1:
        return CHG_VBUS_SDP;
    case 2:
        return CHG_VBUS_CDP;
    case 3:
        return CHG_VBUS_DCP;
    case 4:
        return CHG_VBUS_NONSTD;
    case 7:
        return CHG_VBUS_OTG;
    default: /* 0 与保留码 5/6: 按无输入处理 */
        return CHG_VBUS_NONE;
    }
}

chg_state_t chg_decode_state(uint8_t reg08)
{
    switch ((reg08 >> 3) & 0x03) {
    case 1:
        return CHG_PRECHARGE;
    case 2:
        return CHG_FAST;
    case 3:
        return CHG_DONE;
    default:
        return CHG_IDLE;
    }
}

bool chg_decode_pg(uint8_t reg08)
{
    return (reg08 & 0x04) != 0;
}

bool chg_decode_bus_gd(uint8_t reg0a)
{
    return (reg0a & 0x80) != 0;
}

uint16_t chg_decode_faults(uint8_t reg09)
{
    uint16_t f = 0;
    if (reg09 & 0x80) {
        f |= CHG_FLT_WDT;
    }
    if (reg09 & 0x40) {
        f |= CHG_FLT_BOOST;
    }
    switch ((reg09 >> 4) & 0x03) {
    case 1:
        f |= CHG_FLT_INPUT;
        break;
    case 2:
        f |= CHG_FLT_THERMAL;
        break;
    case 3:
        f |= CHG_FLT_TIMER;
        break;
    default: /* 0 = 无充电故障 */
        break;
    }
    if (reg09 & 0x08) {
        f |= CHG_FLT_BAT_OV;
    }
    if (reg09 & 0x07) {
        f |= CHG_FLT_NTC;
    }
    return f;
}

uint8_t chg_decode_ntc_code(uint8_t reg09)
{
    return reg09 & 0x07;
}

/* ---------------- 码值换算 ---------------- */

uint8_t chg_encode_ichg(int ma)
{
    if (ma <= 0) {
        return 0;
    }
    if (ma > CHG_ICHG_MAX_MA) {
        ma = CHG_ICHG_MAX_MA;
    }
    return (uint8_t)(ma / CHG_ICHG_STEP_MA);
}

int chg_decode_ichg(uint8_t reg02)
{
    int code = reg02 & 0x3F;
    const int max_code = CHG_ICHG_MAX_MA / CHG_ICHG_STEP_MA;
    if (code > max_code) {
        code = max_code;
    }
    return code * CHG_ICHG_STEP_MA;
}

uint8_t chg_encode_vreg(int mv)
{
    if (mv < CHG_VREG_MIN_MV) {
        mv = CHG_VREG_MIN_MV;
    }
    if (mv > CHG_VREG_MAX_MV) {
        mv = CHG_VREG_MAX_MV;
    }
    return (uint8_t)((mv - CHG_VREG_MIN_MV) / CHG_VREG_STEP_MV);
}

int chg_decode_vreg(uint8_t reg04)
{
    int code = (reg04 >> 3) & 0x1F;
    const int max_code = (CHG_VREG_MAX_MV - CHG_VREG_MIN_MV) / CHG_VREG_STEP_MV;
    if (code > max_code) {
        code = max_code;
    }
    return CHG_VREG_MIN_MV + code * CHG_VREG_STEP_MV;
}

uint8_t chg_encode_iterm(int ma)
{
    if (ma < CHG_ITERM_MIN_MA) {
        ma = CHG_ITERM_MIN_MA;
    }
    if (ma > CHG_ITERM_MAX_MA) {
        ma = CHG_ITERM_MAX_MA;
    }
    return (uint8_t)((ma - CHG_ITERM_MIN_MA) / CHG_ITERM_STEP_MA);
}

int chg_decode_iterm(uint8_t reg03)
{
    /* 4bit 码 0..15, 60 + 15*60 = 960 恰好是最大值, 无需钳位 */
    return CHG_ITERM_MIN_MA + (reg03 & 0x0F) * CHG_ITERM_STEP_MA;
}

uint8_t chg_encode_iprechg(int ma)
{
    if (ma < CHG_IPRECHG_MIN_MA) {
        ma = CHG_IPRECHG_MIN_MA;
    }
    if (ma > CHG_IPRECHG_MAX_MA) {
        ma = CHG_IPRECHG_MAX_MA;
    }
    return (uint8_t)((ma - CHG_IPRECHG_MIN_MA) / CHG_IPRECHG_STEP_MA);
}

int chg_decode_iprechg(uint8_t reg03)
{
    int code = (reg03 >> 4) & 0x0F;
    const int max_code = (CHG_IPRECHG_MAX_MA - CHG_IPRECHG_MIN_MA) / CHG_IPRECHG_STEP_MA;
    if (code > max_code) {
        code = max_code;
    }
    return CHG_IPRECHG_MIN_MA + code * CHG_IPRECHG_STEP_MA;
}

int chg_decode_iinlim(uint8_t reg00)
{
    /* 5bit 码 0..31, 100 + 31*100 = 3200 恰好是最大值, 无需钳位 */
    return CHG_IINLIM_MIN_MA + (reg00 & 0x1F) * CHG_IINLIM_STEP_MA;
}

uint8_t chg_encode_iinlim(int ma)
{
    if (ma < CHG_IINLIM_MIN_MA) {
        ma = CHG_IINLIM_MIN_MA;
    }
    if (ma > CHG_IINLIM_MAX_MA) {
        ma = CHG_IINLIM_MAX_MA;
    }
    return (uint8_t)((ma - CHG_IINLIM_MIN_MA) / CHG_IINLIM_STEP_MA);
}
