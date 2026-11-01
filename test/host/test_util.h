/**
 * @file test_util.h
 * @brief 极简断言宏: 失败只累加并打印, 退出码 = 失败数。
 */
#pragma once

#include <stdio.h>

static int g_failures;

#define CHECK(cond) \
    do { \
        if (!(cond)) { \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            g_failures++; \
        } \
    } while (0)

#define TEST_MAIN() \
    int main(void) \
    { \
        run_tests(); \
        if (g_failures) { \
            printf("%d check(s) failed\n", g_failures); \
            return 1; \
        } \
        printf("all checks passed\n"); \
        return 0; \
    }
