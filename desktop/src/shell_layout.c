#include "shell_layout.h"

static float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }
static float minf(float a, float b) { return a < b ? a : b; }

/* 宽度按 MAX(0, W - 分组栏) 分配（复核 L6）：任何宽度下各列之和都等于 W、没有负宽度。
 * 正常窗口最小 800，不会走到会话列被压到 260 以下的分支；那是窗口尚未套用最小尺寸时的兜底。 */
void shell_layout_calc(float W, bool info_open, shell_layout *o) {
    if (!(W > 0)) W = 0;
    o->rail = minf(SHELL_RAIL_W, W);
    float avail = W - o->rail; /* ≥ 0 */
    o->info = 0;
    o->info_over_chat = false;
    o->list = minf(clampf(avail - SHELL_CHAT_MIN, SHELL_LIST_MIN, SHELL_LIST_W), avail);
    if (info_open) {
        float room = avail - SHELL_INFO_W - SHELL_CHAT_MIN; /* 留给会话列的宽度 */
        if (room >= SHELL_LIST_MIN) {
            o->list = clampf(room, SHELL_LIST_MIN, SHELL_LIST_W);
            o->info = SHELL_INFO_W;
        } else {
            o->list = 0; /* 先收起会话列 */
            if (avail - SHELL_INFO_W < SHELL_CHAT_MIN_TIGHT) o->info_over_chat = true;
            else o->info = SHELL_INFO_W;
        }
    }
    if (o->info_over_chat) {
        o->chat = 0;
        o->info = avail - o->list; /* 盖住聊天区：资料面板占满分组栏以外 */
    } else {
        o->chat = avail - o->list - o->info;
    }
}
