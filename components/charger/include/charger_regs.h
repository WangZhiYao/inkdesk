/**
 * @file charger_regs.h
 * @brief SY6974B 充电芯片寄存器位域与码值换算 (纯逻辑, 主机端可测)。
 *
 * 事实源: SY6974B Rev 0.9 datasheet (Silergy) 与 Linux 主线驱动
 * drivers/power/supply/sy6974x_charger.c (Silergy 工程师提交), 两边交叉核对。
 * 寄存器布局接近 BQ25895 但字段宽度不同 (ICHG 6bit/60mA 步进、
 * IINLIM 5bit/100mA 步进), 不要照抄 BQ258xx 驱动。
 *
 * 本文件不依赖 ESP-IDF: ui 等渲染组件直接引用这里的枚举。
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---------------- 寄存器地址 (0x00-0x0B) ---------------- */
#define CHG_REG00_CTRL0 0x00 /* EN_HIZ[7] STAT_DIS[6:5] IINLIM[4:0] */
#define CHG_REG01_CTRL1 \
    0x01 /* PFM_DIS[7] WD_RST[6] OTG_CONFIG[5] CHG_CONFIG[4] SYS_MIN[3:1] OTG_BAT[0] */
#define CHG_REG02_CTRL2 0x02 /* BOOST_LIM[7] Q1_FULLON[6] ICHG[5:0] */
#define CHG_REG03_CTRL3 0x03 /* IPRECHG[7:4] ITERM[3:0] */
#define CHG_REG04_CTRL4 0x04 /* VREG[7:3] TOPOFF_TIMER[2:1] VRECHG[0] */
#define CHG_REG05_CTRL5 \
    0x05 /* EN_TERM[7] WATCHDOG[5:4] ENTIMER[3] CHG_TIMER[2] TREG[1] JEITA_ISET[0] */
#define CHG_REG06_CTRL6 0x06 /* OVP[7:6] BOOSTV[5:4] VINDPM[3:0] */
#define CHG_REG07_CTRL7 \
    0x07 /* FORCE_INDET[7] TMR2X_EN[6] BATFET_DIS[5] JEITA_VSET[4] BATFET_DLY[3] \
                                BATFET_RST_EN[2] VDPM_BAT_TRACK[1:0] */
#define CHG_REG08_STAT0 \
    0x08 /* BUS_STAT[7:5] CHRG_STAT[4:3] PG_STAT[2] THERM_STAT[1] VSYS_STAT[0] */
#define CHG_REG09_FAULT \
    0x09 /* WATCHDOG_FAULT[7] BOOST_FAULT[6] CHRG_FAULT[5:4] BAT_FAULT[3] NTC_FAULT[2:0] */
#define CHG_REG0A_STAT1 0x0A /* BUS_GD[7] VDPM_STAT[6] IDPM_STAT[5] TOPOFF_ACTIVE[3] ACOV_STAT[2] */
#define CHG_REG0B_CTRL8 0x0B /* REG_RST[7] PN[6:3] DEV_REV[1:0] */

#define CHG_REG_COUNT 12

/* ---------------- REG08 BUS_STAT 码值 ---------------- */
typedef enum {
    CHG_VBUS_NONE = 0,   /* 无输入 */
    CHG_VBUS_SDP = 1,    /* 标准 USB 口 (500mA 级) */
    CHG_VBUS_CDP = 2,    /* 充电下行口 (1.5A) */
    CHG_VBUS_DCP = 3,    /* 专用充电器 (2.4A 级) */
    CHG_VBUS_NONSTD = 4, /* 非标准适配器 */
    CHG_VBUS_OTG = 7,    /* OTG 模式 (本机对外供电) */
} chg_vbus_t;

/* ---------------- REG08 CHRG_STAT 码值 ----------------
 * CHG_IDLE 必须为 0: ui_bar_t 零初始化 (不接充电芯片/读取失败) 时
 * 语义就是"未充电", 与旧固件行为一致。 */
typedef enum {
    CHG_IDLE = 0,  /* 未充电 (未插电 / 已终止后掉电 / 暂停) */
    CHG_PRECHARGE, /* 预充 (低电量小电流) */
    CHG_FAST,      /* 快充 (恒流转恒压) */
    CHG_DONE,      /* 充电终止 (完成) */
} chg_state_t;

/* ---------------- REG09 解码后的故障位 (chg_decode_faults) ---------------- */
#define CHG_FLT_WDT     0x0001 /* 看门狗超时: 全部寄存器已回 POR */
#define CHG_FLT_BOOST   0x0002 /* OTG 升压故障 */
#define CHG_FLT_INPUT   0x0004 /* CHRG_FAULT=1: 输入故障 */
#define CHG_FLT_THERMAL 0x0008 /* CHRG_FAULT=2: 热关断 */
#define CHG_FLT_TIMER   0x0010 /* CHRG_FAULT=3: 充电安全计时器超时 */
#define CHG_FLT_BAT_OV  0x0020 /* 电池过压 */
#define CHG_FLT_NTC     0x0040 /* NTC_FAULT != 0, 原始码见 chg_decode_ntc_code */

/* ---------------- 码值换算范围 (datasheet / Linux sy6974x 表) ---------------- */
#define CHG_IINLIM_MIN_MA     100
#define CHG_IINLIM_STEP_MA    100
#define CHG_IINLIM_MAX_MA     3200
#define CHG_IINLIM_DEFAULT_MA 500 /* POR: 00100 */

#define CHG_ICHG_STEP_MA 60
#define CHG_ICHG_MAX_MA  3000 /* 6bit 码 0..50 */

#define CHG_IPRECHG_MIN_MA  60
#define CHG_IPRECHG_STEP_MA 60
#define CHG_IPRECHG_MAX_MA  780

#define CHG_ITERM_MIN_MA  60
#define CHG_ITERM_STEP_MA 60
#define CHG_ITERM_MAX_MA  960 /* 4bit 码 0..15 恰好覆盖 */

#define CHG_VREG_MIN_MV     3856
#define CHG_VREG_STEP_MV    32
#define CHG_VREG_MAX_MV     4624
#define CHG_VREG_DEFAULT_MV 4208 /* POR: 码 11 (3856 + 11*32) */

/* ---------------- 状态解码 (输入原始寄存器字节) ---------------- */

/** REG08 -> 输入类型 (保留码按无输入处理) */
chg_vbus_t chg_decode_vbus(uint8_t reg08);

/** REG08 -> 充电状态 */
chg_state_t chg_decode_state(uint8_t reg08);

/** REG08 PG_STAT -> 输入电源好 (power good) */
bool chg_decode_pg(uint8_t reg08);

/** REG0A BUS_GD -> VBUS 有效 */
bool chg_decode_bus_gd(uint8_t reg0a);

/** REG09 -> CHG_FLT_* 故障位 */
uint16_t chg_decode_faults(uint8_t reg09);

/** REG09 NTC_FAULT 原始码 (0=正常; 具体含义按 datasheet 温度档, 暂不展开) */
uint8_t chg_decode_ntc_code(uint8_t reg09);

/* ---------------- 码值换算 (编码向下取整并钳位: 实际值决不超过请求值) ---------------- */

/** 快充电流 mA -> REG02 ICHG 码 (0..50) */
uint8_t chg_encode_ichg(int ma);
/** REG02 ICHG 码 -> mA */
int chg_decode_ichg(uint8_t reg02);

/** 充电截止电压 mV -> REG04 VREG 码 (0..24) */
uint8_t chg_encode_vreg(int mv);
/** REG04 VREG 码 -> mV */
int chg_decode_vreg(uint8_t reg04);

/** 终止电流 mA -> REG03 ITERM 码 (0..15) */
uint8_t chg_encode_iterm(int ma);
/** REG03 ITERM 码 -> mA */
int chg_decode_iterm(uint8_t reg03);

/** 预充电流 mA -> REG03 IPRECHG 码 (0..12) */
uint8_t chg_encode_iprechg(int ma);
/** REG03 IPRECHG 码 -> mA */
int chg_decode_iprechg(uint8_t reg03);

/** REG00 IINLIM 码 -> mA */
int chg_decode_iinlim(uint8_t reg00);
/** 输入限流 mA -> REG00 IINLIM 码 (0..31) */
uint8_t chg_encode_iinlim(int ma);

#ifdef __cplusplus
}
#endif
