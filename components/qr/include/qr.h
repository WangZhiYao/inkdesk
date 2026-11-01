/**
 * @file qr.h
 * @brief 迷你 QR 编码器: 仅面向本固件两类短 URL (byte 模式, ECC-M, 掩码 0).
 *
 * 覆盖 Version 1-4 (单块), 足以编码 "http://<ip>/?t=<8hex>" (~35 字节)。
 * 参考实现 docs/redesign/qr.py (已用 zxing 解码验证), 主机端单测做金样对拍。
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** 最大边长 (Version 4 = 33x33 模块) */
#define QR_MAX_MODULES 33

/** 生成二维码矩阵。
 *
 * matrix 按 [y * n + x] 字节序存放, 每字节 1=黑 0=白, n 为返回的边长;
 * 只写前 n*n 字节, 不清零其余部分。cap 至少要 n*n (QR_MAX_MODULES*33 足够)。
 * 返回边长 (21..33); 文本含非 ASCII/NUL、为空或超过 Version 4-M 容量时返回 0。
 */
int qr_encode(const char *text, uint8_t *matrix, size_t cap);

#ifdef __cplusplus
}
#endif
