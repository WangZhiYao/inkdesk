#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "todo.h"

static todo_list_t make_list(void)
{
    todo_list_t l = {0};
    l.count = 3;
    l.items[0].done = false;
    strcpy(l.items[0].text, "买牛奶");
    l.items[1].done = true;
    strcpy(l.items[1].text, "取快递");
    l.items[2].done = false;
    strcpy(l.items[2].text, "给爸妈打电话");
    return l;
}

static void test_roundtrip(void)
{
    todo_list_t a = make_list();
    uint8_t buf[TODO_BLOB_MAX];
    size_t len = todo_encode(&a, buf, sizeof(buf));
    assert(len ==
           2 + (2 + strlen("买牛奶")) + (2 + strlen("取快递")) + (2 + strlen("给爸妈打电话")));

    todo_list_t b;
    assert(todo_decode(buf, len, &b));
    assert(b.count == a.count);
    for (uint8_t i = 0; i < a.count; i++) {
        assert(b.items[i].done == a.items[i].done);
        assert(strcmp(b.items[i].text, a.items[i].text) == 0);
    }
}

static void test_empty(void)
{
    todo_list_t e = {0};
    uint8_t buf[TODO_BLOB_MAX];
    size_t len = todo_encode(&e, buf, sizeof(buf));
    assert(len == 2);
    todo_list_t out;
    assert(todo_decode(buf, len, &out));
    assert(out.count == 0);

    /* 空文本 = 清空待办 */
    assert(todo_parse_text("", &out, NULL, 0));
    assert(out.count == 0);
}

static void test_max_boundary(void)
{
    /* 8 条, 每条 84 字节 (28 个汉字) */
    todo_list_t l = {0};
    char big[TODO_TEXT_MAX];
    memset(big, 0xE4, 84); /* 合法 UTF-8 起始字节, 内容无所谓 */
    big[84] = '\0';
    l.count = TODO_ITEMS_MAX;
    for (uint8_t i = 0; i < l.count; i++) {
        strcpy(l.items[i].text, big);
    }
    uint8_t buf[TODO_BLOB_MAX];
    size_t len = todo_encode(&l, buf, sizeof(buf));
    assert(len == TODO_BLOB_MAX);

    todo_list_t out;
    assert(todo_decode(buf, len, &out));
    assert(out.count == TODO_ITEMS_MAX);

    /* 缓冲差 1 字节: 放不下 */
    assert(todo_encode(&l, buf, TODO_BLOB_MAX - 1) == 0);
}

static void test_decode_rejects(void)
{
    todo_list_t out;
    uint8_t buf[TODO_BLOB_MAX];

    /* 版本号不对 */
    todo_list_t l = make_list();
    size_t len = todo_encode(&l, buf, sizeof(buf));
    buf[0] = 2;
    assert(!todo_decode(buf, len, &out));

    /* 条数 > 上限 */
    buf[0] = 1;
    buf[1] = TODO_ITEMS_MAX + 1;
    assert(!todo_decode(buf, 2, &out));

    /* 记录被截断 */
    buf[1] = 1;
    assert(!todo_decode(buf, 3, &out));

    /* 尾部多余字节 */
    l = make_list();
    len = todo_encode(&l, buf, sizeof(buf));
    assert(todo_decode(buf, len, &out));
    assert(!todo_decode(buf, len + 1, &out)); /* len+1 越界读由调用方 buf 保证, 这里只验长度校验 */
    assert(!todo_decode(buf, len - 1, &out));

    /* 太短 */
    assert(!todo_decode(buf, 1, &out));
    assert(!todo_decode(NULL, 0, &out));
}

static void test_parse_text(void)
{
    todo_list_t l;
    char err[96];

    /* CRLF + 空行 + 前后空白 + 全角空格 + x 前缀 */
    assert(todo_parse_text("  买牛奶 \r\n\r\nx 取快递\r\nX  交房租\r\n", &l, err, sizeof(err)));
    assert(l.count == 3);
    assert(!l.items[0].done && strcmp(l.items[0].text, "买牛奶") == 0);
    assert(l.items[1].done && strcmp(l.items[1].text, "取快递") == 0);
    assert(l.items[2].done && strcmp(l.items[2].text, "交房租") == 0);

    /* 尾部全角空格 (U+3000 = E3 80 80) */
    assert(todo_parse_text("测试\xe3\x80\x80", &l, err, sizeof(err)));
    assert(l.count == 1 && strcmp(l.items[0].text, "测试") == 0);

    /* "x" 不带空格是普通条目; 尾行没有 \n 也要收 */
    assert(todo_parse_text("x\r\nxylophone", &l, err, sizeof(err)));
    assert(l.count == 2);
    assert(strcmp(l.items[0].text, "x") == 0 && !l.items[0].done);
    assert(strcmp(l.items[1].text, "xylophone") == 0 && !l.items[1].done);

    /* 全空行只算 1 条: "x " 前缀后没有内容 */
    assert(todo_parse_text("x \n", &l, err, sizeof(err)));
    assert(l.count == 0);
}

static void test_parse_errors(void)
{
    todo_list_t l;
    char err[96];

    /* 第 9 条报错 */
    char nine[128];
    int n = 0;
    n += snprintf(nine + n, sizeof(nine) - (size_t)n, "1\n2\n3\n4\n5\n6\n7\n8\n9");
    assert(n > 0);
    assert(!todo_parse_text(nine, &l, err, sizeof(err)));
    assert(strstr(err, "最多 8 条") != NULL);

    /* 第 2 条超长 (85 字节) 报错, 提示行号 */
    char big[128];
    n = snprintf(big, sizeof(big), "ok\n");
    memset(big + n, 'A', 85);
    big[n + 85] = '\0';
    assert(!todo_parse_text(big, &l, err, sizeof(err)));
    assert(strstr(err, "第 2 条") != NULL);
}

static void test_format_roundtrip(void)
{
    todo_list_t a = make_list();
    char text[1024];
    todo_format_text(&a, text, sizeof(text));
    assert(strcmp(text, "买牛奶\nx 取快递\n给爸妈打电话") == 0);

    todo_list_t b;
    assert(todo_parse_text(text, &b, NULL, 0));
    assert(b.count == a.count);
    for (uint8_t i = 0; i < a.count; i++) {
        assert(b.items[i].done == a.items[i].done);
        assert(strcmp(b.items[i].text, a.items[i].text) == 0);
    }

    /* 空列表 <-> 空文本 */
    todo_list_t e = {0};
    todo_format_text(&e, text, sizeof(text));
    assert(text[0] == '\0');
}

int main(void)
{
    test_roundtrip();
    test_empty();
    test_max_boundary();
    test_decode_rejects();
    test_parse_text();
    test_parse_errors();
    test_format_roundtrip();
    printf("todo: all tests passed\n");
    return 0;
}
