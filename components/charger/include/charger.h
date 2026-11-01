/**
 * @file charger.h
 * @brief SY6974B 充电芯片驱动 (I2C 薄封装, 总线由板级注入)。
 *
 * 设计约束 (深睡设备):
 * - 充电芯片是独立供电的外设, ESP 深睡时寄存器保持; 但 VBUS 插拔、
 *   看门狗超时等事件会把寄存器打回 POR。因此任何配置都必须"每次唤醒
 *   幂等重写", 不能依赖持久。
 * - I2C 看门狗 (REG05 WATCHDOG) 必须保持禁用: 唤醒间隔 (分钟级) 远大于
 *   看门狗档位 (秒级), 超时即静默回 POR。官方 Linux 驱动初始化同样先禁。
 * - 只读状态 (charger_status / charger_dump) 零风险, 先行接入; 参数写入
 *   (charger_apply) 已实现并单测过编码, 待首轮寄存器对拍/插拔实验后
 *   再接入唤醒流程。
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "charger_regs.h"
#include "driver/i2c_master.h"
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/** 一次唤醒采到的充电芯片状态 (REG08/09/0A 解码) */
typedef struct {
    chg_state_t state; /* 充电状态 */
    chg_vbus_t vbus;   /* 输入类型 (SDP/CDP/DCP/OTG/无) */
    bool power_good;   /* REG08 PG_STAT: 输入电源好 */
    bool bus_valid;    /* REG0A BUS_GD: VBUS 有效 */
    uint16_t faults;   /* CHG_FLT_* 位 */
} charger_status_t;

/** 充电参数 (全部可选: <=0 表示该项不写、保持芯片当前值) */
typedef struct {
    int ichg_ma;  /* 快充电流 0..3000 (60mA 步进, 向下取整) */
    int vreg_mv;  /* 充电截止电压 3856..4624 (32mV 步进; POR 4208) */
    int iterm_ma; /* 充电终止电流 60..960 (60mA 步进) */
} charger_cfg_t;

/** 在总线上挂设备并探测 (读 REG0B)。无应答时移除设备句柄并返回错误,
 *  调用方可安全删除/复用总线 (板级用它做 SDA/SCL 自对调)。 */
esp_err_t charger_init(i2c_master_bus_handle_t bus, uint8_t addr);

/** 上电周期内芯片是否探测成功 (探测失败时 status 直接返回错误) */
bool charger_present(void);

/** 读 REG08/09/0A 并解码。芯片缺失/I2C 失败返回错误, *out 已复位为
 *  "未充电"安全值。 */
esp_err_t charger_status(charger_status_t *out);

/** 幂等写入配置: 先禁看门狗 (无条件), 再写出现的参数项 (读-改-写,
 *  值未变化不产生写)。当前固件未在唤醒流程调用, 见文件头说明。 */
esp_err_t charger_apply(const charger_cfg_t *cfg);

/** 一行日志打印 REG00-0B (每次唤醒调用一次)。用途: 与 datasheet POR
 *  表对拍、插拔 USB 前后对比哪些寄存器被复位, 决定 apply 接入时机。 */
void charger_dump(void);

#ifdef __cplusplus
}
#endif
