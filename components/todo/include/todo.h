/**
 * @file todo.h
 * @brief 待办列表: 纯逻辑编解码 (todo.c, 主机端可测) + NVS 存取 (todo_nvs.c).
 *
 * 存储: NVS "todo"/"items" 单 blob, 整存整取 —— 单 key 一次写入是原子替换,
 * 不拆 t0..t7 多 key (写到一半掉电会留下半新半旧的列表)。
 * 线上格式 (版本 1, 全部单字节字段, 无大小端问题):
 *   [0] 格式版本  [1] 条数 N, 之后 N 条记录紧密排列:
 *     [0] flags (bit0 = 已完成, 其余保留 0)
 *     [1] 正文长度 L (UTF-8 字节数, 不含 NUL)
 *     [2..2+L-1] 正文
 * 容错: key 不存在或解码失败一律回空列表; 渲染端只管画, 不做恢复。
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/** 条数上限: 待办卡 8 行 x 行距 26px 放得下 (见 models/e1001/layout.h) */
#define TODO_ITEMS_MAX 8
/** 单条上限: 28 个汉字的 UTF-8 (84B) + NUL, 16px 字体一行放得下 */
#define TODO_TEXT_MAX 85
/** 版本 1 blob 的最大长度 */
#define TODO_BLOB_MAX (2 + TODO_ITEMS_MAX * (2 + TODO_TEXT_MAX - 1))

typedef struct {
    bool done;
    char text[TODO_TEXT_MAX]; /* NUL 结尾 UTF-8 */
} todo_item_t;

typedef struct {
    uint8_t count;                     /* 0..TODO_ITEMS_MAX */
    todo_item_t items[TODO_ITEMS_MAX]; /* 下标顺序 = 显示顺序 */
} todo_list_t;

/** 列表 -> blob; 返回写出字节数, 缓冲不足或入参非法返回 0。 */
size_t todo_encode(const todo_list_t *l, uint8_t *buf, size_t cap);

/** blob -> 列表; 版本未知/条数越界/记录越界/尾部有多余字节一律 false。 */
bool todo_decode(const uint8_t *buf, size_t len, todo_list_t *l);

/** 面板页 textarea 文本 -> 列表。
 *
 * 每行一条, 行首 "x "/"X " 表示已完成; 空行跳过; 行首尾空白
 * (含全角空格 U+3000) 去掉; \r\n 按 \n 处理 (浏览器 textarea 行尾是 CRLF)。
 * 失败返回 false 并把中文提示写进 err。
 */
bool todo_parse_text(const char *text, todo_list_t *l, char *err, size_t err_cap);

/** 列表 -> textarea 文本 (完成项加 "x " 前缀), 恒以 NUL 结尾, 放不下截断。 */
void todo_format_text(const todo_list_t *l, char *buf, size_t cap);

/* ---------------- NVS 存取 (固件侧; 主机端单测只编 todo.c) ---------------- */

/** 读 NVS; key 不存在或数据损坏 -> 空列表 (损坏时顺手擦掉该 key)。 */
esp_err_t todo_load(todo_list_t *out);

/** 编码后单次写入 NVS。 */
esp_err_t todo_save(const todo_list_t *list);

#ifdef __cplusplus
}
#endif
