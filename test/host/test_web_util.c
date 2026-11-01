/**
 * @file test_web_util.c
 * @brief portal 的转义/表单解析工具测试。
 */
#include <string.h>

#include "test_util.h"
#include "web_util.h"

static void test_html_escape(void)
{
    char out[64];

    web_html_escape("<a&b\"c'd>", out, sizeof(out));
    CHECK(strcmp(out, "&lt;a&amp;b&quot;c&#39;d&gt;") == 0);

    /* 缓冲不足时截断, 但仍须 NUL 结尾且不越界 */
    char small[8];
    size_t n = web_html_escape("<&><&><&>", small, sizeof(small));
    CHECK(n < sizeof(small));
    CHECK(small[n] == '\0');
    CHECK(strlen(small) == n);
}

static void test_json_escape(void)
{
    char out[32];

    web_json_escape("a\"b\\c\td", out, sizeof(out));
    CHECK(strcmp(out, "a\\\"b\\\\cd") == 0);

    char small[6];
    web_json_escape("abcdefgh", small, sizeof(small));
    CHECK(strlen(small) < sizeof(small));
}

static void test_urldecode(void)
{
    char out[32];

    CHECK(web_urldecode("a+b%20c%2F", 10, out, sizeof(out)) == 6);
    CHECK(strcmp(out, "a b c/") == 0);

    /* 非法转义直接报错, 不静默吞掉 */
    CHECK(web_urldecode("%zz", 3, out, sizeof(out)) == -1);
    /* 尾部截断的转义 ('%4') 也是非法, 不能原样漏过 */
    CHECK(web_urldecode("p%4", 3, out, sizeof(out)) == -1);
    CHECK(web_urldecode("%", 1, out, sizeof(out)) == -1);
    /* %00 解出 NUL 会截断字段, 拒绝 */
    CHECK(web_urldecode("a%00b", 5, out, sizeof(out)) == -1);
    /* 完整转义位于串尾要正常解出 */
    CHECK(web_urldecode("pw%2F", 5, out, sizeof(out)) == 3);
    CHECK(strcmp(out, "pw/") == 0);
    /* 输出区放不下: 返回 -1, 不静默截断 (截掉的尾巴会被存进 NVS) */
    char tiny[8];
    CHECK(web_urldecode("aaaaaaaaaaaaaaaa", 16, tiny, sizeof(tiny)) == -1);
    /* 恰好装满 (缓冲-1 个字符 + NUL) 是合法的 */
    CHECK(web_urldecode("1234567", 7, tiny, sizeof(tiny)) == 7);
    CHECK(strcmp(tiny, "1234567") == 0);
    /* 多留 1 字节仍放不下 */
    CHECK(web_urldecode("12345678", 8, tiny, sizeof(tiny)) == -1);
}

static void test_form_field(void)
{
    char out[32];
    const char *body = "ssid=abc&pass=p%40ss";

    CHECK(web_form_field(body, "ssid", out, sizeof(out)) == 3);
    CHECK(strcmp(out, "abc") == 0);
    CHECK(web_form_field(body, "pass", out, sizeof(out)) == 4);
    CHECK(strcmp(out, "p@ss") == 0);
    CHECK(web_form_field(body, "missing", out, sizeof(out)) == -1);

    /* 字段名必须是完整的一段, 不能被 ssid_manual 或前缀匹配骗到 */
    CHECK(web_form_field("ssid_manual=x&ssid=", "ssid", out, sizeof(out)) == 0);
    CHECK(web_form_field("xssid=no&ssid=yes", "ssid", out, sizeof(out)) == 3);
    CHECK(strcmp(out, "yes") == 0);

    /* 值放不下: -1 拒绝而非截断; web_form_has_field 可区分缺失与被拒 */
    char small[8];
    const char *long_body = "ssid=aaaaaaaaaaaaaaaaaaaa";
    CHECK(web_form_field(long_body, "ssid", small, sizeof(small)) == -1);
    CHECK(!web_form_has_field(long_body, "missing"));
    CHECK(web_form_has_field(long_body, "ssid"));
    /* 合法长度 (缓冲-1) 照常解出 */
    CHECK(web_form_field("ssid=abc", "ssid", small, sizeof(small)) == 3);
}

static void run_tests(void)
{
    test_html_escape();
    test_json_escape();
    test_urldecode();
    test_form_field();
}

TEST_MAIN()
