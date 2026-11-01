/**
 * @file charger.c
 * @brief SY6974B I2C 读写薄封装。寄存器语义见 charger_regs.h。
 */
#include "charger.h"

#include "esp_log.h"

static const char *TAG = "charger";

#define CHG_XFER_TIMEOUT_MS 100 /* 与 board.c 上 RTC/SHT40 同档 */

static i2c_master_dev_handle_t s_dev;
static bool s_present;

static esp_err_t reg_read(uint8_t reg, uint8_t *val)
{
    if (!s_dev) {
        return ESP_ERR_INVALID_STATE;
    }
    /* 单寄存器读 (发地址 + 收 1 字节), 不用块读: 是否支持地址自增
     * datasheet 未明确, 逐个读最稳, 开销可忽略。 */
    esp_err_t err = i2c_master_transmit(s_dev, &reg, 1, CHG_XFER_TIMEOUT_MS);
    if (err != ESP_OK) {
        return err;
    }
    return i2c_master_receive(s_dev, val, 1, CHG_XFER_TIMEOUT_MS);
}

static esp_err_t reg_write(uint8_t reg, uint8_t val)
{
    uint8_t buf[2] = {reg, val};
    return i2c_master_transmit(s_dev, buf, sizeof(buf), CHG_XFER_TIMEOUT_MS);
}

/** mask 内的位替换为 val, 其余位保持 (读-改-写) */
static esp_err_t reg_rmw(uint8_t reg, uint8_t mask, uint8_t val)
{
    uint8_t old = 0;
    esp_err_t err = reg_read(reg, &old);
    if (err != ESP_OK) {
        return err;
    }
    const uint8_t merged = (old & (uint8_t)~mask) | (uint8_t)(val & mask);
    if (merged == old) {
        return ESP_OK; /* 幂等: 值已一致不产生写 */
    }
    return reg_write(reg, merged);
}

esp_err_t charger_init(i2c_master_bus_handle_t bus, uint8_t addr)
{
    if (!bus) {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_dev) {
        return ESP_OK; /* 同一次上电内重复调用 */
    }
    i2c_device_config_t dev = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = addr,
        .scl_speed_hz = 100000,
    };
    esp_err_t err = i2c_master_bus_add_device(bus, &dev, &s_dev);
    if (err != ESP_OK) {
        s_dev = NULL;
        return err;
    }
    /* 探测 = 读 REG0B (REG_RST/PN/REV); 无应答视为无此芯片。
     * PN 期望值 datasheet 未给出, 只打日志不校验。 */
    uint8_t id = 0;
    err = reg_read(CHG_REG0B_CTRL8, &id);
    if (err != ESP_OK) {
        i2c_master_bus_rm_device(s_dev); /* 让调用方可以安全删总线/重试 */
        s_dev = NULL;
        return err;
    }
    s_present = true;
    ESP_LOGI(TAG, "sy6974b @0x%02x pn=0x%x rev=%d", addr, (id >> 3) & 0x0F, id & 0x03);
    return ESP_OK;
}

bool charger_present(void)
{
    return s_present;
}

esp_err_t charger_status(charger_status_t *out)
{
    if (!out) {
        return ESP_ERR_INVALID_ARG;
    }
    out->state = CHG_IDLE;
    out->vbus = CHG_VBUS_NONE;
    out->power_good = false;
    out->bus_valid = false;
    out->faults = 0;
    if (!s_present) {
        return ESP_ERR_INVALID_STATE;
    }

    uint8_t r08 = 0;
    uint8_t r09 = 0;
    uint8_t r0a = 0;
    esp_err_t err = reg_read(CHG_REG08_STAT0, &r08);
    if (err == ESP_OK) {
        err = reg_read(CHG_REG09_FAULT, &r09);
    }
    if (err == ESP_OK) {
        err = reg_read(CHG_REG0A_STAT1, &r0a);
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "status read: %s", esp_err_to_name(err));
        return err;
    }

    out->state = chg_decode_state(r08);
    out->vbus = chg_decode_vbus(r08);
    out->power_good = chg_decode_pg(r08);
    out->bus_valid = chg_decode_bus_gd(r0a);
    out->faults = chg_decode_faults(r09);
    return ESP_OK;
}

esp_err_t charger_apply(const charger_cfg_t *cfg)
{
    if (!cfg) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!s_present) {
        return ESP_ERR_INVALID_STATE;
    }

    /* 看门狗无条件禁用 (REG05 WATCHDOG[5:4] = 00): 深睡设备唤醒间隔远大于
     * 档位, 超时即寄存器静默回 POR。官方 Linux 驱动 hw_init 同样先禁。 */
    esp_err_t err = reg_rmw(CHG_REG05_CTRL5, 0x30, 0x00);
    if (err == ESP_OK && cfg->ichg_ma > 0) {
        err = reg_rmw(CHG_REG02_CTRL2, 0x3F, chg_encode_ichg(cfg->ichg_ma));
    }
    if (err == ESP_OK && cfg->vreg_mv > 0) {
        err = reg_rmw(CHG_REG04_CTRL4, 0xF8, (uint8_t)(chg_encode_vreg(cfg->vreg_mv) << 3));
    }
    if (err == ESP_OK && cfg->iterm_ma > 0) {
        err = reg_rmw(CHG_REG03_CTRL3, 0x0F, chg_encode_iterm(cfg->iterm_ma));
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "apply: %s", esp_err_to_name(err));
    }
    return err;
}

void charger_dump(void)
{
    if (!s_present) {
        return;
    }
    uint8_t regs[CHG_REG_COUNT] = {0};
    for (int i = 0; i < CHG_REG_COUNT; i++) {
        const esp_err_t err = reg_read((uint8_t)i, &regs[i]);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "dump failed at reg 0x%02x: %s", i, esp_err_to_name(err));
            return;
        }
    }
    ESP_LOGI(TAG,
             "regs 00-0B: %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x"
             " (iinlim=%dmA ichg=%dmA vreg=%dmA iterm=%dmA)",
             regs[0], regs[1], regs[2], regs[3], regs[4], regs[5], regs[6], regs[7], regs[8],
             regs[9], regs[10], regs[11], chg_decode_iinlim(regs[0]), chg_decode_ichg(regs[2]),
             chg_decode_vreg(regs[4]), chg_decode_iterm(regs[3]));
}
