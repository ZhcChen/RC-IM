/* 依赖接入：版本串（零第三方依赖）、自写 JSON 解析服务端事件夹具。 */
#include <stdlib.h>

#include "../src/json.h"

#include "../include/chatly_core.h"
#include "test.h"

void test_version(void) {
    const char *v = cc_version();
    CHECK(strstr(v, "chatly_core " CC_CORE_VERSION) != NULL);
    CHECK(strstr(v, " · store 1") != NULL);
    CHECK(strstr(v, "SQLite") == NULL); /* 零依赖：已移除 */
    CHECK(strstr(v, "yyjson") == NULL);
    CHECK(strstr(v, "curl") == NULL);
#if defined(__APPLE__)
    CHECK(strstr(v, " · net NSURLSession") != NULL);
#elif defined(_WIN32)
    CHECK(strstr(v, " · net WinHTTP") != NULL);
#endif
    printf("  %s\n", v);
}

void test_json_ws_fixture(void) {
    char path[1024];
    snprintf(path, sizeof path, "%s/ws_server_events.json", t_fixtures_dir);
    cj_err err;
    cj_doc *d = cj_read_file(path, &err);
    CHECK(d != NULL);
    if (!d) {
        fprintf(stderr, "  读取 %s 失败：%s\n", path, err.msg);
        return;
    }
    cj_val *events = cj_obj_get(cj_doc_get_root(d), "events");
    CHECK(cj_is_arr(events));
    size_t n = cj_arr_size(events);
    CHECK(n >= 10);
    size_t idx, max, with_type = 0;
    cj_val *e;
    cj_arr_foreach(events, idx, max, e) {
        cj_val *json = cj_obj_get(e, "json");
        if (cj_get_str(cj_obj_get(json, "type"))) with_type++;
    }
    CHECK_INT(with_type, n); /* 每个事件都有 type */
    /* 第一条是含中文的文本消息：UTF-8 原样保留 */
    cj_val *first = cj_obj_get(cj_arr_get(events, 0), "json");
    CHECK_STR(cj_get_str(cj_obj_get(first, "content")), "hola 你好");
    cj_doc_free(d);
}
