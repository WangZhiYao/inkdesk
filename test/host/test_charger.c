/* SY6974B 寄存器纯逻辑单测: 位域解码 / 码值换算 / 默认值金样。
 * 事实源: datasheet Rev 0.9 + Linux sy6974x 驱动, 见 charger_regs.h。 */
#include <assert.h>
#include <stdio.h>

#include "charger_regs.h"

/* REG08 = BUS_STAT[7:5] | CHRG_STAT[4:3] | PG_STAT[2] | THERM_STAT[1] | VSYS_STAT[0] */
#define REG08(bus, chrg, pg) ((uint8_t)(((bus) << 5) | ((chrg) << 3) | ((pg) ? 0x04 : 0x00)))

static void test_state_decode(void)
{
    /* 无输入 + 未充电 (深睡电池供电的常态) */
    assert(chg_decode_state(REG08(0, 0, 0)) == CHG_IDLE);
    assert(chg_decode_vbus(REG08(0, 0, 0)) == CHG_VBUS_NONE);
    assert(!chg_decode_pg(REG08(0, 0, 0)));

    /* DCP 充电器 + 快充 + 电源好 */
    const uint8_t r = REG08(3, 2, 1);
    assert(chg_decode_state(r) == CHG_FAST);
    assert(chg_decode_vbus(r) == CHG_VBUS_DCP);
    assert(chg_decode_pg(r));

    /* SDP + 预充 */
    assert(chg_decode_state(REG08(1, 1, 1)) == CHG_PRECHARGE);
    assert(chg_decode_vbus(REG08(1, 1, 1)) == CHG_VBUS_SDP);

    /* CDP + 充电终止 */
    assert(chg_decode_state(REG08(2, 3, 1)) == CHG_DONE);
    assert(chg_decode_vbus(REG08(2, 3, 1)) == CHG_VBUS_CDP);

    /* OTG 与非标准口 */
    assert(chg_decode_vbus(REG08(7, 0, 0)) == CHG_VBUS_OTG);
    assert(chg_decode_vbus(REG08(4, 0, 0)) == CHG_VBUS_NONSTD);
    /* 保留码 5/6 按无输入处理 */
    assert(chg_decode_vbus(REG08(5, 0, 0)) == CHG_VBUS_NONE);

    /* CHG_IDLE 必须为 0: ui_bar_t 零初始化的默认语义 */
    assert(CHG_IDLE == 0);
}

static void test_fault_decode(void)
{
    assert(chg_decode_faults(0x00) == 0);
    assert(chg_decode_faults(0x80) == CHG_FLT_WDT);
    assert(chg_decode_faults(0x40) == CHG_FLT_BOOST);
    /* CHRG_FAULT[5:4]: 1=输入 2=热关断 3=计时器 */
    assert(chg_decode_faults(0x10) == CHG_FLT_INPUT);
    assert(chg_decode_faults(0x20) == CHG_FLT_THERMAL);
    assert(chg_decode_faults(0x30) == CHG_FLT_TIMER);
    assert(chg_decode_faults(0x08) == CHG_FLT_BAT_OV);
    /* NTC 码非零 -> 位 + 原始码可取回 */
    assert(chg_decode_faults(0x05) == CHG_FLT_NTC);
    assert(chg_decode_ntc_code(0x05) == 5);
    assert(chg_decode_ntc_code(0x00) == 0);
    /* 组合 */
    assert(chg_decode_faults(0x88) == (CHG_FLT_WDT | CHG_FLT_BAT_OV));
}

static void test_bus_gd(void)
{
    assert(chg_decode_bus_gd(0x80));
    assert(!chg_decode_bus_gd(0x00));
    assert(!chg_decode_bus_gd(0x7F));
}

static void test_ichg(void)
{
    /* 编码向下取整: 请求 1000mA 实际 960mA, 决不超过请求值 */
    assert(chg_encode_ichg(1000) == 16);
    assert(chg_decode_ichg(16) == 960);
    assert(chg_decode_ichg(chg_encode_ichg(1000)) <= 1000);
    /* 边界钳位 */
    assert(chg_encode_ichg(0) == 0);
    assert(chg_encode_ichg(-5) == 0);
    assert(chg_encode_ichg(5000) == 50);
    assert(chg_decode_ichg(50) == 3000);
    assert(chg_decode_ichg(0x3F) == 3000); /* 脏码钳位到最大档 */
    /* 步进整点往返 */
    assert(chg_encode_ichg(1800) == 30);
    assert(chg_decode_ichg(30) == 1800);
}

static void test_vreg(void)
{
    /* POR 默认 4208mV = 码 11 (3856 + 11*32) */
    assert(chg_encode_vreg(CHG_VREG_DEFAULT_MV) == 11);
    assert(chg_decode_vreg(11 << 3) == 4208);
    assert(chg_decode_vreg(0xF8) == 4624); /* 码 31 脏值 -> 钳到码 24 */
    assert(chg_decode_vreg(0x00) == 3856);
    /* 钳位 */
    assert(chg_encode_vreg(3000) == 0);
    assert(chg_encode_vreg(5000) == 24);
    /* 步进整点往返 */
    assert(chg_encode_vreg(3984) == 4);
    assert(chg_decode_vreg(4 << 3) == 3984);
    /* 非整点向下取整 */
    assert(chg_encode_vreg(4000) == 4);
}

static void test_iterm_iprechg(void)
{
    assert(chg_encode_iterm(240) == 3);
    assert(chg_decode_iterm(3) == 240);
    assert(chg_encode_iterm(0) == 0); /* 低于下限抬到 60 */
    assert(chg_decode_iterm(0) == 60);
    assert(chg_encode_iterm(2000) == 15);
    assert(chg_decode_iterm(15) == 960);

    assert(chg_encode_iprechg(180) == 2);
    assert(chg_decode_iprechg(2 << 4) == 180);
    assert(chg_decode_iprechg(0xF0) == 780); /* 码 15 脏值 -> 钳到码 12 */
    assert(chg_encode_iprechg(1000) == 12);
}

static void test_iinlim(void)
{
    /* POR 默认: 码 00100 = 500mA */
    assert(chg_decode_iinlim(0x04) == 500);
    assert(chg_decode_iinlim(0x00) == 100);
    assert(chg_decode_iinlim(0x1F) == 3200);
    assert(chg_encode_iinlim(500) == 4);
    assert(chg_encode_iinlim(50) == 0); /* 低于下限抬到 100 */
    assert(chg_encode_iinlim(4000) == 31);
}

int main(void)
{
    test_state_decode();
    test_fault_decode();
    test_bus_gd();
    test_ichg();
    test_vreg();
    test_iterm_iprechg();
    test_iinlim();
    puts("charger regs ok");
    return 0;
}
