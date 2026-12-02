// main/app_shooter.c —— 射手游戏的界面与运行任务。
//
// 画面按 320x240 横屏排,几何取自 main/shooter_game.h 的同一组常量,
// 所以引擎判定和像素位置不会各自算一套。本文件只管"把它画出来":
// 主页(玩到哪了 + 继续/新开)、战斗页(顶部状态 + 三条车道)、商店页,
// 外加暂停与失败两张独立整页:进页时战场整页卸掉,回来再按引擎状态原地重画。
// 买枪与换枪都在商店页完成,而商店只能从暂停页进,所以购物时战斗一定是停的。
//
// 线程模型:按键回调只入队(它跑在 esp_timer 任务上);唯一一个应用任务串行做
// 三件事——处理按键、推进引擎、同步 LVGL 对象。引擎因此不需要额外的数据锁,
// 只有 LVGL 调用要包在 bsp_lvgl_lock() 里。写 NVS 也在同一个任务,但放在锁外。
//
// 每一个动态对象都带一份"上次写过的值",只有真变了才碰 LVGL:这套界面每 33ms
// 同步一次,不加过滤的话每次都会把全场 invalid 一遍,SPI 屏扛不住。
#include "app_shooter.h"

#include "shooter_game.h"
#include "shooter_sprites.h"
#include "bsp_display.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "lvgl.h"
#include "nvs.h"
#include "nvs_flash.h"

#include <stdio.h>
#include <string.h>

LV_FONT_DECLARE(app_font_16);
LV_FONT_DECLARE(app_font_20);

static const char *TAG = "shooter";

#define APP_TICK_MS       33   // ~30fps:引擎按实测 dt 推进,这里只是节拍上限
#define APP_TASK_STACK  5120   // 建一屏几十个 LVGL 对象 + 偶尔一次 nvs 写都在这条任务上
#define APP_KEY_QUEUE_LEN   16
#define APP_NVS_NS     "shooter"
#define APP_NVS_KEY      "save"
#define APP_NVS_KEY_BEST "best"

// ---- 配色:夜色靶场,深色底 + 琥珀状态色 ----
// 战场上的角色、房子、子弹和特效现在都是 shooter_sprites.h 里的位图,自带的
// 明暗就是它们的颜色;这里只留 HUD、车道分隔线、商店页和两张独立整页的底色。
#define C_BG          0x12161F
#define C_FIELD       0x1A2230
#define C_LANE_EDGE   0x27324A
#define C_HUD_TEXT    0xE8E3D5
#define C_MONEY       0xF2C14E
#define C_HP_FULL     0xD65B5B
#define C_HP_EMPTY    0x3A2630
#define C_BAR_BG      0x2B3242
#define C_BAR_FILL    0x9BE86B
#define C_DEATH       0x8FE07A
#define C_SHOP_BG     0x0D1220
#define C_CELL        0x223046
#define C_CELL_ON     0x2F4666
#define C_OWNED       0x8FA3C0
#define C_PRICE       0x6FE3A1
#define C_DENY        0xFF6B6B
#define C_SELECT      0xF2C14E
#define C_DIM         0x080B12
#define C_PANEL       0x1E2A3C
#define C_HINT        0x8FA3C0

// 商店图标与"手持哪把枪"两张表都按 sg_weapon_t 的顺序排,新增武器时两处一起加。
static const lv_image_dsc_t *const WPN_ICON[SG_WPN_COUNT] = {
    &spr_wpn_pistol, &spr_wpn_rifle, &spr_wpn_ak, &spr_wpn_mg, &spr_wpn_gatling,
};
static const lv_image_dsc_t *const WPN_HELD[SG_WPN_COUNT] = {
    &spr_player_pistol, &spr_player_rifle, &spr_player_ak, &spr_player_mg,
    &spr_player_gatling,
};

typedef enum {
    PAGE_HOME = 0,
    PAGE_PLAY,
    PAGE_PAUSE,
    PAGE_SHOP,
    PAGE_OVER,
} app_page_t;

typedef struct {
    bsp_btn_t btn;
    bsp_btn_ev_t ev;
} key_msg_t;

// 只在"这一拍和上一拍不一样"时才写 LVGL 的最小状态:位置、可见性、贴图、血条宽。
typedef struct {
    int16_t x, y;
    int16_t w;
    int16_t hp_max;
    int16_t fill;
    uint8_t type;      // 僵尸槽位:存 type+1,0 表示这个槽还没用过
    uint8_t flash;
    bool shown;
} slot_state_t;

static sg_game_t s_game;
static app_page_t s_page = PAGE_HOME;

static QueueHandle_t s_keys;
static TaskHandle_t s_task;

// ---- 主页 ----
static lv_obj_t *s_home_scr;
static lv_obj_t *s_home_summary;
static lv_obj_t *s_home_gear;
static lv_obj_t *s_home_best;
static lv_obj_t *s_home_best_label;
static lv_obj_t *s_home_items[2];
static lv_obj_t *s_home_item_labels[2];
static int s_home_cursor;
static int s_home_count;
static sg_snapshot_t s_saved;

// ---- 战斗页 ----
static lv_obj_t *s_play_scr;
static lv_obj_t *s_money;
static lv_obj_t *s_status;
static lv_obj_t *s_pips[SG_HP_MAX];
static lv_obj_t *s_house;
static lv_obj_t *s_player;                          // 身体 + 当前装备的那把枪,一张图
static lv_obj_t *s_zombie[SG_POOL_ZOMBIES][2];      // 0=贴图 1=血条
static lv_obj_t *s_bullet[SG_POOL_BULLETS];
static lv_obj_t *s_barrel[SG_POOL_HAZARDS];          // 滚筒:打不坏,所以没有血条
static lv_obj_t *s_card[SG_POOL_CARDS];              // 飘过来的卡片,吃到才消失
static lv_obj_t *s_fx[SG_POOL_FX][2];               // 0=特效贴图 1=飘字/色块
static lv_obj_t *s_banner;

static slot_state_t s_zst[SG_POOL_ZOMBIES];
static slot_state_t s_bst[SG_POOL_BULLETS];
static slot_state_t s_hst[SG_POOL_HAZARDS];
static slot_state_t s_cst[SG_POOL_CARDS];
static slot_state_t s_xst[SG_POOL_FX];
static int16_t s_player_y = -1;
static const lv_image_dsc_t *s_player_src;   // 上一次真正写进 image 的贴图
static uint8_t s_player_blink;               // 无敌闪烁:0 画,1 藏
static uint8_t s_pip_bits = 0xFF;
static uint16_t s_fx_ttl[SG_POOL_FX];      // 用于判断槽位是不是被重新压入
static uint8_t s_fx_kind[SG_POOL_FX];
static bool s_banner_on;

// 一局结束只处理一次:并成绩、落盘、进失败页。不然每拍都会往 NVS 重写一遍。
static bool s_over_handled;
static bool s_over_new_record;

// ---- 暂停页(和失败页一样是独立整页,战场页在此期间被卸掉) ----
#define PAUSE_ITEMS 3
static lv_obj_t *s_pause_scr;
static lv_obj_t *s_pause_items[PAUSE_ITEMS];
static lv_obj_t *s_pause_item_labels[PAUSE_ITEMS];
static int s_pause_cursor;

// ---- 商店页(只能从暂停页进,战斗一直是冻住的) ----
// 一行一把枪:图标 + 名字 + 伤害 + 价格/已有/已装备,最后一行是"返回暂停"。
#define SHOP_ITEMS    (SG_WPN_COUNT + 1)
#define SHOP_ROW_X    12
#define SHOP_ROW_W    296
#define SHOP_ROW_H    28
#define SHOP_ROW_GAP   2
#define SHOP_ROW_TOP  40
#define SHOP_MSG_MS  900   // "金币不足"在选中行停留多久
static lv_obj_t *s_shop_scr;
static lv_obj_t *s_shop_money;
static lv_obj_t *s_shop_rows[SHOP_ITEMS];
static lv_obj_t *s_shop_status[SG_WPN_COUNT];
static int s_shop_cursor;
static int8_t s_shop_msg_row = -1;
static uint16_t s_shop_msg_ms;

// ---- 失败页(独立整页,战场整页卸掉后才画,不跟 HUD 抢对象池) ----
#define OVER_ITEMS        2
#define OVER_FLASH_MS     270   // 进页红闪的总时长
#define OVER_FLASH_STEP    90   // 每 90ms 换一次明暗,大约闪三下
static lv_obj_t *s_over_scr;
static lv_obj_t *s_over_title;
static lv_obj_t *s_over_badge;
static lv_obj_t *s_over_values[3];
static lv_obj_t *s_over_items[OVER_ITEMS];
static lv_obj_t *s_over_item_labels[OVER_ITEMS];
static int s_over_cursor;
static uint16_t s_over_flash_ms;
static uint8_t s_over_tint = 0xFF;   // 0 常态底色 1 红闪底色;0xFF 表示还没画过

// label 文本影子:内容没变就不动 label(下面 set_text 的说明)。
#define TEXT_BYTES 32
#define TEXT_SLOTS 40
static char s_text_shadow[TEXT_SLOTS][TEXT_BYTES];
static int s_text_used;

static lv_obj_t *panel_style(lv_obj_t *o, uint32_t hex, int radius)
{
    lv_obj_remove_style_all(o);
    lv_obj_set_style_bg_color(o, lv_color_hex(hex), 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(o, radius, 0);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    return o;
}

static lv_obj_t *make_label(lv_obj_t *parent, const lv_font_t *font, uint32_t color)
{
    lv_obj_t *label = lv_label_create(parent);
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(color), 0);
    // 影子是按页从头复用的,而 LVGL 的新 label 自带 "Text" 占位:槽位不清空的话,
    // 重建战场页时武器名和价格跟上一局同字同槽,set_text 直接 return,屏幕上就留下
    // 那两行 "Text"。所以发槽位的同时把文字一起归零,别让两者各说各话。
    if (s_text_used < TEXT_SLOTS) {
        char *shadow = s_text_shadow[s_text_used++];
        shadow[0] = '\0';
        lv_obj_set_user_data(label, shadow);
        lv_label_set_text_static(label, shadow);
    } else {
        lv_label_set_text(label, "");
    }
    return label;
}

// LVGL 换文本会重排并重画那块区域,所以先跟影子比一次。影子满了(不太可能)
// 就退回 set_text 的拷贝语义,正确性不变,只是少了一点省。
static void set_text(lv_obj_t *label, const char *text)
{
    char *shadow = (char *)lv_obj_get_user_data(label);
    if (!shadow) {
        lv_label_set_text(label, text);
        return;
    }
    if (strcmp(shadow, text) == 0) return;
    snprintf(shadow, TEXT_BYTES, "%s", text);
    lv_label_set_text_static(label, shadow);
}

static void show_obj(lv_obj_t *o, bool visible)
{
    if (visible) lv_obj_clear_flag(o, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
}

// ---- 存档:断点(save) + 历史最高(best),都在游戏结束时自动落盘 ----
static sg_best_t s_best;

static void store_read(void)
{
    sg_snapshot_decode(NULL, 0, &s_saved);   // 先把结构清成"没有存档"
    sg_best_decode(NULL, 0, &s_best);        // 同理:没有记录就按"第一次玩"显示
    nvs_handle_t h;
    if (nvs_open(APP_NVS_NS, NVS_READONLY, &h) != ESP_OK) return;
    uint8_t buf[SG_SNAP_BYTES];
    size_t size = sizeof(buf);
    if (nvs_get_blob(h, APP_NVS_KEY, buf, &size) == ESP_OK) {
        (void)sg_snapshot_decode(buf, (uint8_t)size, &s_saved);
    }
    uint8_t best_buf[SG_BEST_BYTES];
    size = sizeof(best_buf);
    if (nvs_get_blob(h, APP_NVS_KEY_BEST, best_buf, &size) == ESP_OK) {
        (void)sg_best_decode(best_buf, (uint8_t)size, &s_best);
    }
    nvs_close(h);
}

static void store_write(void)
{
    sg_snapshot_t snap;
    sg_snapshot_from_game(&s_game, &snap);
    uint8_t buf[SG_SNAP_BYTES];
    const uint8_t len = sg_snapshot_encode(&snap, buf);
    if (len == 0) return;

    nvs_handle_t h;
    if (nvs_open(APP_NVS_NS, NVS_READWRITE, &h) != ESP_OK) {
        ESP_LOGW(TAG, "存档命名空间打不开,本局进度不落盘");
        return;
    }
    if (nvs_set_blob(h, APP_NVS_KEY, buf, len) == ESP_OK) {
        (void)nvs_commit(h);
    } else {
        // 写盘失败只丢这一份断点:这一局照打,下一次过关卡会再存;失败页读的仍是内存里的成绩。
        ESP_LOGW(TAG, "存档写入失败");
    }
    // 历史最高和断点同批落盘:失败页要显示的那份成绩,必须和下次开机看到的一致。
    uint8_t best_buf[SG_BEST_BYTES];
    const uint8_t best_len = sg_best_encode(&s_best, best_buf);
    if (best_len > 0 && nvs_set_blob(h, APP_NVS_KEY_BEST, best_buf, best_len) != ESP_OK) {
        ESP_LOGW(TAG, "最高成绩写入失败,不影响本局结算");
    }
    nvs_close(h);
}

// 换页前把还没写的断点写完:下一页的 store_read 读的是盘上那份,晚一拍就来不及。
static void store_flush(void)
{
    if (!s_game.save_dirty) return;
    s_game.save_dirty = false;
    store_write();
}

// ---- 主页 ----
// 竖向按"标题 10 / 战绩带 40..128 / 两个条目 136..210 / 按键提示 216..236"排,
// 每块都留出下一块的起点,免得提示行压在按钮上、两行战绩互相叠字。
#define HOME_BAND_H      88
#define HOME_ITEM_TOP    136
#define HOME_ITEM_H       34
#define HOME_ITEM_STRIDE  40
#define HOME_KEYS_Y      216
static void home_set_cursor(int idx)
{
    if (s_home_count <= 0) return;
    if (idx < 0) idx = 0;
    if (idx >= s_home_count) idx = s_home_count - 1;
    s_home_cursor = idx;
    for (int i = 0; i < s_home_count; i++) {
        const bool on = (i == s_home_cursor);
        lv_obj_set_style_bg_color(s_home_items[i], lv_color_hex(on ? C_CELL_ON : C_CELL), 0);
        lv_obj_set_style_border_color(s_home_items[i], lv_color_hex(on ? C_SELECT : C_LANE_EDGE), 0);
        lv_obj_set_style_border_width(s_home_items[i], on ? 2 : 1, 0);
    }
}

static void home_refresh(void)
{
    char text[TEXT_BYTES];
    if (s_saved.valid) {
        snprintf(text, sizeof(text), "第 %u 关 · $%u", s_saved.level, s_saved.money);
        set_text(s_home_summary, text);
        set_text(s_home_gear, sg_weapon_info((sg_weapon_t)s_saved.equipped)->name);
        s_home_count = 2;
        set_text(s_home_item_labels[0], "继续游戏");
        set_text(s_home_item_labels[1], "新游戏");
    } else {
        set_text(s_home_summary, "还没有战绩");
        set_text(s_home_gear, "手枪");
        s_home_count = 1;
        set_text(s_home_item_labels[0], "新游戏");
    }
    // 历史最高单独一行:断点是"打到哪",这行是"最好打到哪",两者可以完全不同。
    if (s_best.valid) {
        snprintf(text, sizeof(text), "第%u关 击杀%u 金%u",
                 s_best.level, (unsigned)s_best.kills, (unsigned)s_best.earned);
        set_text(s_home_best, text);
        show_obj(s_home_best_label, true);
        show_obj(s_home_best, true);
    } else {
        show_obj(s_home_best_label, false);
        show_obj(s_home_best, false);
    }
    // 只有一个条目时往上挪一格,别让"新游戏"孤零零地压在第二格的位置上。
    for (int i = 0; i < 2; i++) {
        if (i < s_home_count) {
            show_obj(s_home_items[i], true);
            lv_obj_set_y(s_home_items[i], s_home_count > 1
                                              ? HOME_ITEM_TOP + i * HOME_ITEM_STRIDE
                                              : HOME_ITEM_TOP + (HOME_ITEM_STRIDE + HOME_ITEM_H) / 2
                                                    - HOME_ITEM_H / 2);
        } else {
            show_obj(s_home_items[i], false);
        }
    }
    home_set_cursor(s_home_cursor < s_home_count ? s_home_cursor : 0);
}

static void home_build(void)
{
    s_text_used = 0;
    s_home_scr = lv_obj_create(NULL);
    panel_style(s_home_scr, C_BG, 0);
    lv_obj_set_size(s_home_scr, SG_FIELD_W, SG_FIELD_H);

    lv_obj_t *title = make_label(s_home_scr, &app_font_20, C_MONEY);
    set_text(title, "射手游戏");
    lv_obj_set_pos(title, 24, 10);

    // 背景这块就是"玩到哪了":三行各占一条,关卡 / 装备+玩法 / 历史最高互不叠字。
    lv_obj_t *band = panel_style(lv_obj_create(s_home_scr), C_FIELD, 6);
    lv_obj_set_pos(band, 16, 40);
    lv_obj_set_size(band, 288, HOME_BAND_H);
    lv_obj_set_style_border_width(band, 1, 0);
    lv_obj_set_style_border_color(band, lv_color_hex(C_LANE_EDGE), 0);

    s_home_summary = make_label(band, &app_font_20, C_HUD_TEXT);
    lv_obj_set_pos(s_home_summary, 14, 8);

    lv_obj_t *gear_label = make_label(band, &app_font_16, C_HINT);
    set_text(gear_label, "装备");
    lv_obj_set_pos(gear_label, 14, 40);
    s_home_gear = make_label(band, &app_font_16, C_MONEY);
    lv_obj_align_to(s_home_gear, gear_label, LV_ALIGN_OUT_RIGHT_MID, 6, 0);

    lv_obj_t *hint = make_label(band, &app_font_16, C_HINT);
    set_text(hint, "自动开火 · 打死拿钱");
    lv_obj_align(hint, LV_ALIGN_TOP_RIGHT, -14, 40);

    // 历史最高单独一行:断点是"打到哪",这行是"最好打到哪",两者可以完全不同。
    // 和"装备"行一样左锚定 —— 数值是右对齐的话,填字后向左变宽会把"最高"压住。
    s_home_best_label = make_label(band, &app_font_16, C_HINT);
    set_text(s_home_best_label, "最高");
    lv_obj_set_pos(s_home_best_label, 14, 64);
    s_home_best = make_label(band, &app_font_16, C_HUD_TEXT);
    lv_obj_align_to(s_home_best, s_home_best_label, LV_ALIGN_OUT_RIGHT_MID, 6, 0);

    for (int i = 0; i < 2; i++) {
        lv_obj_t *item = panel_style(lv_obj_create(s_home_scr), C_CELL, 6);
        lv_obj_set_size(item, 272, HOME_ITEM_H);
        lv_obj_set_pos(item, 24, HOME_ITEM_TOP + i * HOME_ITEM_STRIDE);
        lv_obj_set_style_border_width(item, 1, 0);
        lv_obj_set_style_border_color(item, lv_color_hex(C_LANE_EDGE), 0);
        s_home_items[i] = item;
        s_home_item_labels[i] = make_label(item, &app_font_20, C_HUD_TEXT);
        lv_obj_center(s_home_item_labels[i]);
    }

    lv_obj_t *keys = make_label(s_home_scr, &app_font_16, C_HINT);
    set_text(keys, "上/下 选择,确定 开始");
    lv_obj_set_pos(keys, 24, HOME_KEYS_Y);

    s_home_cursor = 0;
    home_refresh();
    lv_screen_load(s_home_scr);
}

// ---- 战斗页 ----
static void play_destroy(void)
{
    if (!s_play_scr) return;
    lv_obj_delete(s_play_scr);
    s_play_scr = NULL;
}

static void play_build(void)
{
    s_text_used = 0;
    memset(s_zst, 0, sizeof(s_zst));
    memset(s_bst, 0, sizeof(s_bst));
    memset(s_hst, 0, sizeof(s_hst));
    memset(s_cst, 0, sizeof(s_cst));
    memset(s_xst, 0, sizeof(s_xst));
    memset(s_fx_ttl, 0, sizeof(s_fx_ttl));
    for (int i = 0; i < SG_POOL_FX; i++) s_fx_kind[i] = SG_FX_KIND_COUNT;
    s_player_y = -1;
    s_player_src = NULL;
    s_player_blink = 0xFF;
    s_pip_bits = 0xFF;
    s_banner_on = false;

    s_play_scr = lv_obj_create(NULL);
    panel_style(s_play_scr, C_FIELD, 0);
    lv_obj_set_size(s_play_scr, SG_FIELD_W, SG_FIELD_H);

    // 顶部状态:左上金钱、中间关卡与本波进度、右上五格血
    s_money = make_label(s_play_scr, &app_font_20, C_MONEY);
    lv_obj_set_pos(s_money, 24, 2);
    s_status = make_label(s_play_scr, &app_font_16, C_HUD_TEXT);
    lv_obj_set_pos(s_status, 104, 5);
    for (int i = 0; i < SG_HP_MAX; i++) {
        lv_obj_t *pip = panel_style(lv_obj_create(s_play_scr), C_HP_FULL, 2);
        lv_obj_set_size(pip, 10, 10);
        lv_obj_set_pos(pip, 246 + i * 12, 7);
        s_pips[i] = pip;
    }

    for (int i = 1; i < SG_LANE_COUNT; i++) {
        lv_obj_t *sep = panel_style(lv_obj_create(s_play_scr), C_LANE_EDGE, 0);
        lv_obj_set_size(sep, SG_FIELD_W, 1);
        lv_obj_set_y(sep, SG_LANE_TOP + i * SG_LANE_H - 2);
    }

    // 家:一整栋楼,从 HUD 下方铺到最下一道的底边,三条车道的左边界都归它。
    // 贴图自己带尺寸,所以只定位不设大小。
    s_house = lv_image_create(s_play_scr);
    lv_image_set_src(s_house, &spr_house);
    lv_obj_set_pos(s_house, SG_HOUSE_X, SG_LANE_TOP + 2);

    // 小人:身体和手里的枪在同一张图里,枪口列正好压在子弹出膛列上。
    // 换枪 = 换 src,所以同步时只需要比较一个指针。
    s_player = lv_image_create(s_play_scr);
    lv_image_set_src(s_player, WPN_HELD[SG_WPN_PISTOL]);

    for (int i = 0; i < SG_POOL_ZOMBIES; i++) {
        // 一只僵尸一张贴图,血条另算:中弹帧换图时不会动到条子的位置。
        lv_obj_t *img = lv_image_create(s_play_scr);
        lv_image_set_src(img, &spr_zombie);
        lv_obj_t *bar = panel_style(lv_obj_create(s_play_scr), C_BAR_FILL, 1);
        lv_obj_set_size(bar, 18, 3);
        show_obj(img, false);
        show_obj(bar, false);
        s_zombie[i][0] = img;
        s_zombie[i][1] = bar;
    }

    for (int i = 0; i < SG_POOL_BULLETS; i++) {
        lv_obj_t *b = lv_image_create(s_play_scr);
        lv_image_set_src(b, &spr_bullet);
        show_obj(b, false);
        s_bullet[i] = b;
    }

    // 滚筒与卡片:各一张贴图,尺寸就是引擎那张表里的碰撞盒,所以同步时只挪不改大小。
    // 两者都不带血条:滚筒打不坏,卡片是被吃的而不是被打的。
    for (int i = 0; i < SG_POOL_HAZARDS; i++) {
        lv_obj_t *img = lv_image_create(s_play_scr);
        lv_image_set_src(img, &spr_barrel);
        show_obj(img, false);
        s_barrel[i] = img;
    }
    for (int i = 0; i < SG_POOL_CARDS; i++) {
        lv_obj_t *img = lv_image_create(s_play_scr);
        lv_image_set_src(img, &spr_card_fire);
        show_obj(img, false);
        s_card[i] = img;
    }

    // 特效槽:贴图管火闪、火星、尘团、疼号,label 管 "+2" 与吃卡的飘字、买卖的色块。
    for (int i = 0; i < SG_POOL_FX; i++) {
        lv_obj_t *img = lv_image_create(s_play_scr);
        lv_image_set_src(img, &spr_spark);
        show_obj(img, false);
        lv_obj_t *f = make_label(s_play_scr, &app_font_16, C_DEATH);
        lv_obj_set_style_bg_opa(f, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(f, 4, 0);
        lv_obj_set_style_pad_all(f, 0, 0);
        lv_obj_set_style_min_width(f, 0, 0);
        lv_obj_set_size(f, 8, 8);
        show_obj(f, false);
        s_fx[i][0] = img;
        s_fx[i][1] = f;
    }

    s_banner = make_label(s_play_scr, &app_font_20, C_MONEY);
    lv_obj_set_style_bg_color(s_banner, lv_color_hex(C_PANEL), 0);
    lv_obj_set_style_bg_opa(s_banner, LV_OPA_80, 0);
    lv_obj_set_style_pad_all(s_banner, 6, 0);
    lv_obj_set_style_radius(s_banner, 6, 0);
    lv_obj_align(s_banner, LV_ALIGN_TOP_MID, 0, 44);
    show_obj(s_banner, false);

    // 底部武器条已经撤掉:买枪换枪都在暂停里的商店页,车道直接用满剩下的高度。
    lv_screen_load(s_play_scr);

    // 战场页对象最多,而 lv_image 又比原来的矩形面板占得多一点(像素本身在 Flash,
    // 不占池子),所以每次改美术都在这儿量一次余量。
    lv_mem_monitor_t mon;
    lv_mem_monitor(&mon);
    ESP_LOGI(TAG, "战场页 LVGL 池:已用 %u / 峰值 %u / 共 %u 字节",
             (unsigned)(mon.total_size - mon.free_size), (unsigned)mon.max_used,
             (unsigned)mon.total_size);
}

static void pause_destroy(void)
{
    if (!s_pause_scr) return;
    lv_obj_delete(s_pause_scr);
    s_pause_scr = NULL;
}

static void pause_set_cursor(int idx)
{
    if (idx < 0) idx = 0;
    if (idx >= PAUSE_ITEMS) idx = PAUSE_ITEMS - 1;
    s_pause_cursor = idx;
    for (int i = 0; i < PAUSE_ITEMS; i++) {
        const bool on = (i == s_pause_cursor);
        lv_obj_set_style_bg_color(s_pause_items[i], lv_color_hex(on ? C_CELL_ON : C_CELL), 0);
        lv_obj_set_style_border_color(s_pause_items[i], lv_color_hex(on ? C_SELECT : C_LANE_EDGE), 0);
        lv_obj_set_style_border_width(s_pause_items[i], on ? 2 : 1, 0);
    }
}

// 暂停也是独立整页:战场页先卸掉,回来时按引擎里的状态原地重画,所以这一局不会走形。
// cursor 是进页时光标停哪一项:从战斗进来停在"继续游戏",从商店退回则停在"商店"。
static void pause_build(int cursor)
{
    s_text_used = 0;
    s_pause_scr = lv_obj_create(NULL);
    panel_style(s_pause_scr, C_FIELD, 0);
    lv_obj_set_size(s_pause_scr, SG_FIELD_W, SG_FIELD_H);

    lv_obj_t *accent = panel_style(lv_obj_create(s_pause_scr), C_SELECT, 2);
    lv_obj_set_size(accent, 6, 26);
    lv_obj_set_pos(accent, 16, 8);
    lv_obj_t *title = make_label(s_pause_scr, &app_font_20, C_HUD_TEXT);
    set_text(title, "已暂停");
    lv_obj_set_pos(title, 32, 8);

    lv_obj_t *hint = make_label(s_pause_scr, &app_font_16, C_HINT);
    set_text(hint, "上/下 选择,确定 确认");
    lv_obj_align(hint, LV_ALIGN_TOP_RIGHT, -16, 12);

    // 停下来先看清自己的家底:打到哪、还剩几格血、兜里多少、手上哪把。
    lv_obj_t *box = panel_style(lv_obj_create(s_pause_scr), C_PANEL, 6);
    lv_obj_set_pos(box, 16, 44);
    lv_obj_set_size(box, 288, 90);
    lv_obj_set_style_border_width(box, 1, 0);
    lv_obj_set_style_border_color(box, lv_color_hex(C_LANE_EDGE), 0);

    static const char *const row_caps[4] = { "关卡", "生命", "金币", "装备" };
    char text[TEXT_BYTES], hp_text[TEXT_BYTES], money_text[TEXT_BYTES];
    snprintf(text, sizeof(text), "第%u关 %u/%u", s_game.level,
             s_game.wave_spawned, s_game.wave_total);
    snprintf(hp_text, sizeof(hp_text), "%u/%u", s_game.hp, (unsigned)SG_HP_MAX);
    snprintf(money_text, sizeof(money_text), "$%u", s_game.money);
    const char *const values[4] = {
        text, hp_text, money_text, sg_weapon_info(s_game.equipped)->name
    };

    for (int i = 0; i < 4; i++) {
        lv_obj_t *cap = make_label(box, &app_font_16, C_HINT);
        set_text(cap, row_caps[i]);
        lv_obj_set_pos(cap, 14, 5 + i * 21);
        lv_obj_t *val = make_label(box, &app_font_16, i == 2 ? C_MONEY : C_HUD_TEXT);
        set_text(val, values[i]);
        lv_obj_align_to(val, cap, LV_ALIGN_OUT_RIGHT_MID, 10, 0);
    }

    for (int i = 0; i < PAUSE_ITEMS; i++) {
        lv_obj_t *item = panel_style(lv_obj_create(s_pause_scr), C_CELL, 6);
        lv_obj_set_size(item, 272, SHOP_ROW_H);
        lv_obj_set_pos(item, 24, 140 + i * 32);
        lv_obj_set_style_border_width(item, 1, 0);
        lv_obj_set_style_border_color(item, lv_color_hex(C_LANE_EDGE), 0);
        s_pause_items[i] = item;
        s_pause_item_labels[i] = make_label(item, &app_font_20, C_HUD_TEXT);
        lv_obj_center(s_pause_item_labels[i]);
    }
    set_text(s_pause_item_labels[0], "继续游戏");
    set_text(s_pause_item_labels[1], "商店");
    set_text(s_pause_item_labels[2], "回主页");

    pause_set_cursor(cursor);
    lv_screen_load(s_pause_scr);
}

// ---- 商店页 ----
static void shop_destroy(void)
{
    if (!s_shop_scr) return;
    lv_obj_delete(s_shop_scr);
    s_shop_scr = NULL;
}

// 商店页只有按键改状态和"金币不足"到点才重写这几行,不参与每拍同步。
static void shop_refresh(void)
{
    char text[TEXT_BYTES];
    snprintf(text, sizeof(text), "$%u", s_game.money);
    set_text(s_shop_money, text);

    for (int i = 0; i < SG_WPN_COUNT; i++) {
        const sg_weapon_t weapon = (sg_weapon_t)i;
        const sg_weapon_info_t *info = sg_weapon_info(weapon);
        const uint8_t state = sg_shop_cell_state(&s_game, weapon);
        const bool equipped = s_game.equipped == weapon;
        const bool selected = (i == s_shop_cursor);
        const bool denied = (s_shop_msg_ms > 0 && s_shop_msg_row == i);

        if (denied) {
            set_text(s_shop_status[i], "金币不足");
        } else if (state == 2) {
            set_text(s_shop_status[i], equipped ? "已装备" : "已有");
        } else {
            snprintf(text, sizeof(text), "$%u", info->price);
            set_text(s_shop_status[i], text);
        }
        lv_obj_set_style_text_color(s_shop_status[i],
            lv_color_hex(denied || state == 0 ? C_DENY :
                         (state == 2 ? C_OWNED : C_PRICE)), 0);

        lv_obj_set_style_bg_color(s_shop_rows[i],
            lv_color_hex(selected ? C_CELL_ON : C_CELL), 0);
        lv_obj_set_style_border_color(s_shop_rows[i],
            lv_color_hex(selected ? C_SELECT : (equipped ? C_PRICE : C_LANE_EDGE)), 0);
        lv_obj_set_style_border_width(s_shop_rows[i], selected ? 2 : 1, 0);
    }

    // 最后一行是"返回暂停":只有光标样式会变,文案固定。
    const bool back = (s_shop_cursor == SG_WPN_COUNT);
    lv_obj_set_style_bg_color(s_shop_rows[SG_WPN_COUNT],
        lv_color_hex(back ? C_CELL_ON : C_CELL), 0);
    lv_obj_set_style_border_color(s_shop_rows[SG_WPN_COUNT],
        lv_color_hex(back ? C_SELECT : C_LANE_EDGE), 0);
    lv_obj_set_style_border_width(s_shop_rows[SG_WPN_COUNT], back ? 2 : 1, 0);
}

static void shop_clear_msg(void)
{
    s_shop_msg_row = -1;
    s_shop_msg_ms = 0;
}

static void shop_set_cursor(int idx)
{
    if (idx < 0) idx = 0;
    if (idx >= SHOP_ITEMS) idx = SHOP_ITEMS - 1;
    s_shop_cursor = idx;
    shop_clear_msg();
    shop_refresh();
}

static void shop_build(int cursor)
{
    s_text_used = 0;
    s_shop_scr = lv_obj_create(NULL);
    panel_style(s_shop_scr, C_SHOP_BG, 0);
    lv_obj_set_size(s_shop_scr, SG_FIELD_W, SG_FIELD_H);

    lv_obj_t *accent = panel_style(lv_obj_create(s_shop_scr), C_SELECT, 2);
    lv_obj_set_size(accent, 6, 26);
    lv_obj_set_pos(accent, 16, 8);
    lv_obj_t *title = make_label(s_shop_scr, &app_font_20, C_HUD_TEXT);
    set_text(title, "商店");
    lv_obj_set_pos(title, 32, 8);
    s_shop_money = make_label(s_shop_scr, &app_font_20, C_MONEY);
    lv_obj_align(s_shop_money, LV_ALIGN_TOP_RIGHT, -16, 8);

    for (int i = 0; i < SG_WPN_COUNT; i++) {
        const sg_weapon_info_t *info = sg_weapon_info((sg_weapon_t)i);
        lv_obj_t *row = panel_style(lv_obj_create(s_shop_scr), C_CELL, 4);
        lv_obj_set_pos(row, SHOP_ROW_X, SHOP_ROW_TOP + i * (SHOP_ROW_H + SHOP_ROW_GAP));
        lv_obj_set_size(row, SHOP_ROW_W, SHOP_ROW_H);
        lv_obj_set_style_border_width(row, 1, 0);
        lv_obj_set_style_border_color(row, lv_color_hex(C_LANE_EDGE), 0);
        s_shop_rows[i] = row;

        lv_obj_t *icon = lv_image_create(row);
        lv_image_set_src(icon, WPN_ICON[i]);
        lv_obj_align(icon, LV_ALIGN_LEFT_MID, 10, 0);

        lv_obj_t *name = make_label(row, &app_font_16, C_HUD_TEXT);
        set_text(name, info->name);
        lv_obj_align(name, LV_ALIGN_LEFT_MID, 58, 0);

        char text[TEXT_BYTES];
        snprintf(text, sizeof(text), "伤 %u", info->damage);
        lv_obj_t *damage = make_label(row, &app_font_16, C_HINT);
        set_text(damage, text);
        lv_obj_align(damage, LV_ALIGN_LEFT_MID, 118, 0);

        s_shop_status[i] = make_label(row, &app_font_16, C_PRICE);
        lv_obj_align(s_shop_status[i], LV_ALIGN_RIGHT_MID, -8, 0);
    }

    lv_obj_t *back = panel_style(lv_obj_create(s_shop_scr), C_CELL, 4);
    lv_obj_set_pos(back, SHOP_ROW_X,
                   SHOP_ROW_TOP + SG_WPN_COUNT * (SHOP_ROW_H + SHOP_ROW_GAP));
    lv_obj_set_size(back, SHOP_ROW_W, SHOP_ROW_H);
    lv_obj_set_style_border_width(back, 1, 0);
    lv_obj_set_style_border_color(back, lv_color_hex(C_LANE_EDGE), 0);
    s_shop_rows[SG_WPN_COUNT] = back;
    lv_obj_t *back_label = make_label(back, &app_font_20, C_HUD_TEXT);
    set_text(back_label, "返回暂停");
    lv_obj_center(back_label);

    lv_obj_t *hint = make_label(s_shop_scr, &app_font_16, C_HINT);
    set_text(hint, "上/下 选择,确定 买/装");
    lv_obj_set_pos(hint, 16, 219);

    shop_clear_msg();
    s_shop_cursor = cursor;
    if (s_shop_cursor < 0) s_shop_cursor = 0;
    if (s_shop_cursor >= SHOP_ITEMS) s_shop_cursor = SHOP_ITEMS - 1;
    shop_refresh();
    lv_screen_load(s_shop_scr);
}

// "金币不足"只在选中行停留一小会儿;没有提示时商店页不需要每拍碰 LVGL。
static void shop_sync(uint16_t dt_ms)
{
    if (!s_shop_scr || s_shop_msg_ms == 0) return;
    if (s_shop_msg_ms > dt_ms) {
        s_shop_msg_ms = (uint16_t)(s_shop_msg_ms - dt_ms);
        return;
    }
    shop_clear_msg();
    shop_refresh();
}

static void over_destroy(void)
{
    if (!s_over_scr) return;
    lv_obj_delete(s_over_scr);
    s_over_scr = NULL;
}

static void over_set_cursor(int idx)
{
    if (idx < 0) idx = 0;
    if (idx >= OVER_ITEMS) idx = OVER_ITEMS - 1;
    s_over_cursor = idx;
    for (int i = 0; i < OVER_ITEMS; i++) {
        const bool on = (i == s_over_cursor);
        lv_obj_set_style_bg_color(s_over_items[i], lv_color_hex(on ? C_CELL_ON : C_CELL), 0);
        lv_obj_set_style_border_color(s_over_items[i], lv_color_hex(on ? C_SELECT : C_LANE_EDGE), 0);
        lv_obj_set_style_border_width(s_over_items[i], on ? 2 : 1, 0);
    }
}

static void over_build(void)
{
    s_text_used = 0;
    s_over_scr = lv_obj_create(NULL);
    panel_style(s_over_scr, C_BG, 0);
    lv_obj_set_size(s_over_scr, SG_FIELD_W, SG_FIELD_H);

    // 顶部红条:左边写死因,右边挂"新纪录"。红条本身就是失败反馈,不再放音效。
    lv_obj_t *band = panel_style(lv_obj_create(s_over_scr), C_HP_FULL, 6);
    lv_obj_set_pos(band, 16, 10);
    lv_obj_set_size(band, 288, 38);
    s_over_title = make_label(band, &app_font_20, C_HUD_TEXT);
    set_text(s_over_title, s_game.over_cause == SG_OVER_HOME ? "老家被破" : "血槽见底");
    lv_obj_align(s_over_title, LV_ALIGN_LEFT_MID, 14, 0);

    s_over_badge = make_label(band, &app_font_16, C_BG);
    set_text(s_over_badge, "新纪录");
    lv_obj_set_style_bg_color(s_over_badge, lv_color_hex(C_SELECT), 0);
    lv_obj_set_style_bg_opa(s_over_badge, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(s_over_badge, 8, 0);
    lv_obj_set_style_pad_hor(s_over_badge, 8, 0);
    lv_obj_set_style_pad_ver(s_over_badge, 2, 0);
    lv_obj_align(s_over_badge, LV_ALIGN_RIGHT_MID, -10, 0);
    show_obj(s_over_badge, s_over_new_record);

    // 三行账:本局成绩、历史最高、金币余额(金币是"赚到过"的,钱是"还剩"的)。
    lv_obj_t *box = panel_style(lv_obj_create(s_over_scr), C_PANEL, 6);
    lv_obj_set_pos(box, 16, 54);
    lv_obj_set_size(box, 288, 76);
    lv_obj_set_style_border_width(box, 1, 0);
    lv_obj_set_style_border_color(box, lv_color_hex(C_LANE_EDGE), 0);

    static const char *const row_caps[3] = { "本局", "最高", "金币" };
    for (int i = 0; i < 3; i++) {
        lv_obj_t *cap = make_label(box, &app_font_16, C_HINT);
        set_text(cap, row_caps[i]);
        lv_obj_set_pos(cap, 14, 7 + i * 24);
        s_over_values[i] = make_label(box, &app_font_16, i == 2 ? C_MONEY : C_HUD_TEXT);
        lv_obj_align_to(s_over_values[i], cap, LV_ALIGN_OUT_RIGHT_MID, 10, 0);
    }

    char text[TEXT_BYTES];
    snprintf(text, sizeof(text), "第%u关 击杀%u 金%u", s_game.level,
             (unsigned)s_game.kills, (unsigned)s_game.money_earned);
    set_text(s_over_values[0], text);
    if (s_best.valid) {
        snprintf(text, sizeof(text), "第%u关 击杀%u 金%u", s_best.level,
                 (unsigned)s_best.kills, (unsigned)s_best.earned);
        set_text(s_over_values[1], text);
    } else {
        set_text(s_over_values[1], "还没有战绩");
    }
    snprintf(text, sizeof(text), "$%u 已存,下局继续用", s_game.money);
    set_text(s_over_values[2], text);

    for (int i = 0; i < OVER_ITEMS; i++) {
        lv_obj_t *item = panel_style(lv_obj_create(s_over_scr), C_CELL, 6);
        lv_obj_set_size(item, 272, 32);
        lv_obj_set_pos(item, 24, 138 + i * 36);
        lv_obj_set_style_border_width(item, 1, 0);
        lv_obj_set_style_border_color(item, lv_color_hex(C_LANE_EDGE), 0);
        s_over_items[i] = item;
        s_over_item_labels[i] = make_label(item, &app_font_20, C_HUD_TEXT);
        lv_obj_center(s_over_item_labels[i]);
    }
    set_text(s_over_item_labels[0], "再来一局");
    set_text(s_over_item_labels[1], "回主页");

    lv_obj_t *hint = make_label(s_over_scr, &app_font_16, C_HINT);
    set_text(hint, "上/下 选择,确定 开始");
    lv_obj_set_pos(hint, 24, 214);

    // 进页面先红闪几下,再落到常态底色。
    s_over_flash_ms = OVER_FLASH_MS;
    s_over_tint = 0xFF;
    over_set_cursor(0);
    lv_screen_load(s_over_scr);
}

// 红闪只在明暗切换那一拍碰 LVGL,其余拍只减计时。
static void over_sync(void)
{
    if (!s_over_scr) return;
    uint8_t tint = 0;
    if (s_over_flash_ms > 0) tint = (uint8_t)(((s_over_flash_ms - 1) / OVER_FLASH_STEP) % 2u);
    if (tint == s_over_tint) return;
    s_over_tint = tint;
    lv_obj_set_style_bg_color(s_over_scr, lv_color_hex(tint ? C_HP_FULL : C_BG), 0);
}

static void home_enter(void)
{
    store_flush();      // 暂停里回主页时,这一局的关卡与金币得先落到盘上
    play_destroy();
    over_destroy();
    pause_destroy();
    shop_destroy();
    if (s_home_scr) {
        lv_obj_delete(s_home_scr);
        s_home_scr = NULL;
    }
    store_read();
    home_build();
    s_page = PAGE_HOME;
}

// 进战斗页整页重建:上一局的对象与文本影子都不该带进新的一局。
static void play_enter(bool fresh)
{
    sg_init(&s_game, (uint32_t)esp_timer_get_time(), &s_saved);
    if (fresh) sg_new_game(&s_game);

    if (s_home_scr) {
        lv_obj_delete(s_home_scr);
        s_home_scr = NULL;
    }
    play_destroy();
    over_destroy();
    pause_destroy();
    shop_destroy();
    play_build();
    s_page = PAGE_PLAY;
}

// ---- 每拍同步 ----
static void sync_hud(void)
{
    char text[TEXT_BYTES];
    snprintf(text, sizeof(text), "$%u", s_game.money);
    set_text(s_money, text);
    // 火力卡生效时把剩余秒数接在同一行后面:HUD 只有这一行,再多开一个对象就挤到血条。
    if (s_game.fire_ms > 0) {
        snprintf(text, sizeof(text), "第%u关 %u/%u 攻%u", s_game.level,
                 s_game.wave_spawned, s_game.wave_total,
                 (unsigned)((s_game.fire_ms + 999u) / 1000u));
    } else {
        snprintf(text, sizeof(text), "第%u关 %u/%u", s_game.level,
                 s_game.wave_spawned, s_game.wave_total);
    }
    set_text(s_status, text);

    uint8_t bits = 0;
    for (int i = 0; i < SG_HP_MAX; i++) {
        if (i < s_game.hp) bits |= (uint8_t)(1u << i);
    }
    if (bits != s_pip_bits) {
        s_pip_bits = bits;
        for (int i = 0; i < SG_HP_MAX; i++) {
            const bool full = (bits & (1u << i)) != 0;
            lv_obj_set_style_bg_color(s_pips[i], lv_color_hex(full ? C_HP_FULL : C_HP_EMPTY), 0);
        }
    }
}

static void sync_player(void)
{
    const int16_t y = sg_player_y(&s_game);
    const lv_image_dsc_t *src = WPN_HELD[s_game.equipped];
    // 无敌期每 200ms 里藏 100ms:调红的身体没法同时拿着五把枪里当前那把,
    // 所以掉血反馈用闪烁,再配引擎推的疼号。
    const uint8_t blink = (s_game.invuln_ms > 0 && (s_game.invuln_ms % 200) > 100) ? 1 : 0;

    if (src != s_player_src) {
        s_player_src = src;
        lv_image_set_src(s_player, src);
    }
    if (blink != s_player_blink) {
        s_player_blink = blink;
        show_obj(s_player, blink == 0);
    }
    if (y != s_player_y) {
        s_player_y = y;
        // 图片左沿往负方向挪 SG_SPR_HELD_BODY_X,身体才正好落在 SG_PLAYER_X 那一列。
        lv_obj_set_pos(s_player, SG_PLAYER_X - SG_SPR_HELD_BODY_X,
                       y - SG_PLAYER_H / 2);
    }
}

// 僵尸只有两种帧:走路和中弹。体型已经画进图里,所以这里只查"该用哪张"。
static const lv_image_dsc_t *zombie_sprite(sg_zombie_type_t type, bool flash)
{
    if (type == SG_Z_GIANT) return flash ? &spr_giant_hit : &spr_giant;
    return flash ? &spr_zombie_hit : &spr_zombie;
}

static void sync_zombies(void)
{
    for (int i = 0; i < SG_POOL_ZOMBIES; i++) {
        const sg_zombie_t *z = &s_game.zombies[i];
        lv_obj_t *img = s_zombie[i][0];
        lv_obj_t *bar = s_zombie[i][1];
        slot_state_t *st = &s_zst[i];

        if (!z->alive) {
            if (st->shown) {
                st->shown = false;
                show_obj(img, false);
                show_obj(bar, false);
            }
            continue;
        }
        const sg_zombie_info_t *info = sg_zombie_info(z->type);

        // 槽位从死到活 = 换了一只僵尸:体型、血条基准、贴图全部重设一次。
        if (!st->shown || st->type != (uint8_t)(z->type + 1)) {
            st->shown = true;
            st->type = (uint8_t)(z->type + 1);
            st->w = info->w;
            st->hp_max = z->hp;
            st->flash = 0xFF;   // 强制刷一次贴图
            show_obj(img, true);
            show_obj(bar, true);
            lv_obj_set_size(bar, info->w, 3);
        }

        const int16_t x = SG_POS_TO_PX(z->x);
        const int16_t cy = sg_lane_y(z->lane);
        if (st->x != x) {
            st->x = x;
            lv_obj_set_x(img, x);
            lv_obj_set_x(bar, x);
        }
        if (st->y != cy) {
            st->y = cy;
            lv_obj_set_y(img, cy - info->h / 2);
            lv_obj_set_y(bar, cy - info->h / 2 - 5);
        }

        const uint8_t flash = z->flash_ms > 0 ? 1 : 0;
        if (st->flash != flash) {
            st->flash = flash;
            lv_image_set_src(img, zombie_sprite(z->type, flash != 0));
        }

        const int16_t max = st->hp_max > 0 ? st->hp_max : 1;
        const int16_t fill = (int16_t)((int32_t)st->w * (z->hp > 0 ? z->hp : 0) / max);
        if (st->fill != fill) {
            st->fill = fill;
            lv_obj_set_width(bar, fill > 0 ? fill : 1);
        }
    }
}

static void sync_bullets(void)
{
    for (int i = 0; i < SG_POOL_BULLETS; i++) {
        const sg_bullet_t *b = &s_game.bullets[i];
        slot_state_t *st = &s_bst[i];
        if (!b->alive) {
            if (st->shown) {
                st->shown = false;
                show_obj(s_bullet[i], false);
            }
            continue;
        }
        if (!st->shown) {
            st->shown = true;
            show_obj(s_bullet[i], true);
        }
        const int16_t x = SG_POS_TO_PX(b->x);
        // 3px 高的贴图:顶边压在车道中心,弹头那一行就正好接上枪管。
        const int16_t y = sg_lane_y(b->lane);
        if (st->x != x) {
            st->x = x;
            lv_obj_set_x(s_bullet[i], x);
        }
        if (st->y != y) {
            st->y = y;
            lv_obj_set_y(s_bullet[i], y);
        }
    }
}

// 滚筒只有一帧:它靠"比僵尸快 + 打不坏"来区分,不靠动画。
static void sync_hazards(void)
{
    for (int i = 0; i < SG_POOL_HAZARDS; i++) {
        const sg_hazard_t *hz = &s_game.hazards[i];
        slot_state_t *st = &s_hst[i];
        if (!hz->alive) {
            if (st->shown) {
                st->shown = false;
                show_obj(s_barrel[i], false);
            }
            continue;
        }
        if (!st->shown) {
            st->shown = true;
            show_obj(s_barrel[i], true);
        }
        const int16_t x = SG_POS_TO_PX(hz->x);
        const int16_t cy = sg_lane_y(hz->lane);
        if (st->x != x) {
            st->x = x;
            lv_obj_set_x(s_barrel[i], x);
        }
        if (st->y != cy) {
            st->y = cy;
            lv_obj_set_y(s_barrel[i], cy - sg_hazard_info(hz->type)->h / 2);
        }
    }
}

// 卡片两种贴图按 type 选,而 type 是掉落那一刻由引擎掷出来的,UI 不再掷一次。
static void sync_cards(void)
{
    for (int i = 0; i < SG_POOL_CARDS; i++) {
        const sg_card_t *c = &s_game.cards[i];
        slot_state_t *st = &s_cst[i];
        if (!c->alive) {
            if (st->shown) {
                st->shown = false;
                show_obj(s_card[i], false);
            }
            continue;
        }
        // 槽位从死到活 = 换了一张卡:贴图按新的 type 重设一次。
        if (!st->shown || st->type != (uint8_t)(c->type + 1)) {
            st->shown = true;
            st->type = (uint8_t)(c->type + 1);
            lv_image_set_src(s_card[i],
                             c->type == SG_CARD_HEAL ? &spr_card_heal : &spr_card_fire);
            show_obj(s_card[i], true);
        }
        const int16_t x = SG_POS_TO_PX(c->x);
        const int16_t cy = sg_lane_y(c->lane);
        if (st->x != x) {
            st->x = x;
            lv_obj_set_x(s_card[i], x);
        }
        if (st->y != cy) {
            st->y = cy;
            lv_obj_set_y(s_card[i], cy - sg_card_info(c->type)->h / 2);
        }
    }
}

// 特效贴图:火闪、火星、尘团、疼号各一张。买卖与吃卡仍然是文字,返回 NULL。
static const lv_image_dsc_t *fx_sprite(sg_fx_kind_t kind)
{
    switch (kind) {
    case SG_FX_MUZZLE: return &spr_muzzle;
    case SG_FX_HIT:    return &spr_spark;
    case SG_FX_DEATH:  return &spr_death;
    case SG_FX_LEAK:
    case SG_FX_HURT:   return &spr_ouch;
    default:           return NULL;
    }
}

static void sync_fx(void)
{
    for (int i = 0; i < SG_POOL_FX; i++) {
        const sg_fx_t *f = &s_game.fx[i];
        lv_obj_t *img = s_fx[i][0];
        lv_obj_t *o = s_fx[i][1];
        slot_state_t *st = &s_xst[i];

        if (!f->alive || f->kind == SG_FX_LEVELUP) {
            if (st->shown) {
                st->shown = false;
                show_obj(img, false);
                show_obj(o, false);
            }
            s_fx_ttl[i] = 0;
            continue;
        }
        // ttl 只会往下走,一旦变大(或槽位从空变满)就说明这个槽被重新压入了。
        const bool fresh = s_fx_ttl[i] == 0 || f->ttl_ms > s_fx_ttl[i] ||
                           s_fx_kind[i] != (uint8_t)f->kind;
        s_fx_ttl[i] = f->ttl_ms;
        s_fx_kind[i] = (uint8_t)f->kind;

        const lv_image_dsc_t *art = fx_sprite(f->kind);
        // 三种飘字:僵尸落地的 "+2/+5"、火力卡的 "攻x2"、回血卡的 "+1血"。
        // "滚""筒""力"三个字都不在字库子集里,所以飘字只借用"攻""血"这两个有的字,
        // 剩下的意思交给贴图本身去说。
        const bool text = (f->kind == SG_FX_DEATH || f->kind == SG_FX_CARD_FIRE ||
                           f->kind == SG_FX_CARD_HEAL);
        uint32_t color = C_SELECT;
        const char *label = "";
        int16_t w = 0, h = 0;
        if (text) {
            h = 16;
            if (f->kind == SG_FX_CARD_FIRE) {
                w = 36;                                   // "攻x2" 三个字符的最宽一档
                color = C_SELECT;
                label = "攻x2";
            } else if (f->kind == SG_FX_CARD_HEAL) {
                w = 36;
                color = C_PRICE;
                label = "+1血";
            } else {
                w = 24;
                color = C_DEATH;
                label = f->money >= 5 ? "+5" : "+2";
            }
        }

        if (fresh) {
            lv_image_set_src(img, art ? art : &spr_spark);
            show_obj(img, art != NULL);
            show_obj(o, text);
            if (text) {
                lv_obj_set_size(o, w, h);
                lv_obj_set_style_bg_color(o, lv_color_hex(color), 0);
                // 飘字下面是尘团,底纹一盖就糊成一块板,所以文字的底透明。
                lv_obj_set_style_bg_opa(o, LV_OPA_TRANSP, 0);
                lv_obj_set_style_text_color(o, lv_color_hex(color), 0);
                set_text(o, label);
            }
            st->x = -999;
            st->y = -999;
        }
        st->shown = true;

        // 飘字往上走:已消耗的寿命换算成位移,贴图跟着一起升,不加额外对象。
        const int32_t rose = (text && f->life_ms > f->ttl_ms)
                                 ? (int32_t)(f->life_ms - f->ttl_ms) / 40
                                 : 0;
        const int16_t x = f->x;
        const int16_t y = (int16_t)(f->y - rose);
        if (st->x != x) {
            st->x = x;
            // 火光是"火球中心列对齐枪口",其余特效是"整张画布居中于锚点"。
            lv_obj_set_x(img, x - ((f->kind == SG_FX_MUZZLE) ? SG_SPR_MUZZLE_FLASH_X
                                                             : SG_SPR_FX_HALF));
            if (text) lv_obj_set_x(o, x - w / 2);
        }
        if (st->y != y) {
            st->y = y;
            lv_obj_set_y(img, y - SG_SPR_FX_HALF);
            // 飘字坐在尘团上方。
            if (text) lv_obj_set_y(o, y - h - 6);
        }
    }
}

static void sync_banner(void)
{
    const bool on = s_game.levelup_ms > 0;
    if (on == s_banner_on) return;
    s_banner_on = on;
    if (!on) {
        show_obj(s_banner, false);
        return;
    }
    char text[TEXT_BYTES];
    snprintf(text, sizeof(text), "第 %u 关", s_game.level);
    set_text(s_banner, text);
    show_obj(s_banner, true);
}

static void render(void)
{
    sync_hud();
    sync_player();
    sync_zombies();
    sync_bullets();
    sync_hazards();
    sync_cards();
    sync_fx();
    sync_banner();
}

// ---- 按键 ----
static void home_key(const key_msg_t *msg)
{
    if (msg->ev != BSP_BTN_CLICK) return;
    if (msg->btn == BSP_BTN_UP) home_set_cursor(s_home_cursor + 1);
    else if (msg->btn == BSP_BTN_DOWN) home_set_cursor(s_home_cursor - 1);
    else if (msg->btn == BSP_BTN_OK) {
        // 有存档时上格是"继续",下格是"新游戏";没存档就只有"新游戏"。
        play_enter(s_home_count < 2 || s_home_cursor == 1);
    }
}

static void over_key(const key_msg_t *msg)
{
    if (msg->ev != BSP_BTN_CLICK) return;
    if (msg->btn == BSP_BTN_UP) { over_set_cursor(s_over_cursor + 1); return; }
    if (msg->btn == BSP_BTN_DOWN) { over_set_cursor(s_over_cursor - 1); return; }
    if (msg->btn != BSP_BTN_OK) return;
    if (s_over_cursor == 0) {
        // 再来一局走内存里的当前状态,不重读断点:关卡、金币、已买的枪原地保留,
        // 只清战场和本局成绩。断点写盘失败也不该把玩家打回上一份存档。
        sg_retry_run(&s_game);
        over_destroy();
        play_build();
        s_page = PAGE_PLAY;
    } else {
        home_enter();
    }
}

static void play_key(const key_msg_t *msg)
{
    if (msg->btn != BSP_BTN_OK) {
        if (msg->ev != BSP_BTN_CLICK) return;
        if (msg->btn == BSP_BTN_UP) (void)sg_press_down(&s_game);
        else if (msg->btn == BSP_BTN_DOWN) (void)sg_press_up(&s_game);
        return;
    }
    // 确定键直接暂停:三键机里"长按"要盯 500ms,打到手忙时按下去只会被当抖动。
    // 长按也认成同一件事,免得按住稍久反而什么都不会发生。
    if (msg->ev != BSP_BTN_CLICK && msg->ev != BSP_BTN_LONG) return;
    // 暂停改整页:引擎冻结,战场页卸掉,回来时照引擎状态原地重画。
    (void)sg_toggle_pause(&s_game);
    play_destroy();
    pause_build(0);
    s_page = PAGE_PAUSE;
}

static void pause_key(const key_msg_t *msg)
{
    if (msg->ev != BSP_BTN_CLICK) return;   // 暂停页只认短按:进页那次按压的 LONG 不该被当"继续"
    if (msg->btn == BSP_BTN_UP) { pause_set_cursor(s_pause_cursor + 1); return; }
    if (msg->btn == BSP_BTN_DOWN) { pause_set_cursor(s_pause_cursor - 1); return; }
    if (msg->btn != BSP_BTN_OK) return;
    if (s_pause_cursor == 0) {
        (void)sg_toggle_pause(&s_game);
        pause_destroy();
        play_build();
        s_page = PAGE_PLAY;
    } else if (s_pause_cursor == 1) {
        // 商店只在这里进:引擎保持暂停,购物期间僵尸和子弹都不动。
        pause_destroy();
        shop_build((int)s_game.equipped);
        s_page = PAGE_SHOP;
    } else {
        home_enter();
    }
}

static void shop_key(const key_msg_t *msg)
{
    if (msg->ev != BSP_BTN_CLICK) return;
    if (msg->btn == BSP_BTN_UP) { shop_set_cursor(s_shop_cursor + 1); return; }
    if (msg->btn == BSP_BTN_DOWN) { shop_set_cursor(s_shop_cursor - 1); return; }
    if (msg->btn != BSP_BTN_OK) return;

    if (s_shop_cursor == SG_WPN_COUNT) {
        // 回到暂停页,光标停在"商店"上,想再买一把不用重新找位置。
        shop_destroy();
        pause_build(1);
        s_page = PAGE_PAUSE;
        return;
    }

    const sg_shop_result_t result = sg_shop_apply(&s_game, (sg_weapon_t)s_shop_cursor);
    if (result == SG_SHOP_DENIED) {
        s_shop_msg_row = (int8_t)s_shop_cursor;
        s_shop_msg_ms = SHOP_MSG_MS;
        shop_refresh();
    } else if (result != SG_SHOP_NONE) {
        shop_clear_msg();
        shop_refresh();   // 钱和"已装备"当场刷新,不用退出商店才看得到
    }
}

// ---- 任务 ----
static void shooter_task(void *arg)
{
    (void)arg;
    int64_t last_us = esp_timer_get_time();
    for (;;) {
        key_msg_t msg;
        bool have_key = xQueueReceive(s_keys, &msg, pdMS_TO_TICKS(APP_TICK_MS)) == pdTRUE;
        const int64_t now_us = esp_timer_get_time();
        const uint16_t dt_ms = (uint16_t)((now_us - last_us) / 1000);
        last_us = now_us;

        if (bsp_lvgl_lock(500)) {
            while (have_key) {
                if (s_page == PAGE_HOME) home_key(&msg);
                else if (s_page == PAGE_PAUSE) pause_key(&msg);
                else if (s_page == PAGE_SHOP) shop_key(&msg);
                else if (s_page == PAGE_OVER) over_key(&msg);
                else play_key(&msg);
                have_key = xQueueReceive(s_keys, &msg, 0) == pdTRUE;
            }
            if (s_page == PAGE_PLAY) {
                sg_step(&s_game, dt_ms);
                if (s_game.phase == SG_PHASE_OVER) {
                    if (!s_over_handled) {
                        s_over_handled = true;
                        // 徽章读的是这次合并的结果,所以必须在进失败页之前并好。
                        s_over_new_record = sg_best_merge(&s_best, s_game.level,
                                                          s_game.kills, s_game.money_earned);
                        s_game.save_dirty = true;   // 这一局捡到的钱也要进断点
                        play_destroy();             // 战场整页卸掉,失败页不必跟 HUD 挤在一起
                        over_build();
                        s_page = PAGE_OVER;
                    }
                } else {
                    s_over_handled = false;   // 再来一局后重新等待下一次结束
                }
                // 上面刚切到失败页时战场对象已经删完了,这一帧再照 HUD 指针画就是踩释放后的内存。
                if (s_page == PAGE_PLAY) render();
            } else if (s_page == PAGE_OVER) {
                // 红闪计时:dt 一定小于 65535 但相减会下溢,所以按老规矩夹零。
                if (s_over_flash_ms > dt_ms) s_over_flash_ms = (uint16_t)(s_over_flash_ms - dt_ms);
                else s_over_flash_ms = 0;
                over_sync();
            } else if (s_page == PAGE_SHOP) {
                shop_sync(dt_ms);
            }
            bsp_lvgl_unlock();
        }

        // 写盘在锁外:nvs_commit 是毫秒级的,不能压着 LVGL 锁做。
        store_flush();
    }
}

void app_shooter_key(bsp_btn_t btn, bsp_btn_ev_t ev)
{
    if (!s_keys) return;
    const key_msg_t msg = { .btn = btn, .ev = ev };
    (void)xQueueSend(s_keys, &msg, 0);
}

esp_err_t app_shooter_start(void)
{
    uint16_t w = 0, h = 0;
    bsp_display_size(&w, &h);
    if (w != SG_FIELD_W || h != SG_FIELD_H) {
        // 版式和引擎都按 320x240 排,朝向不对时画出来就是半屏的偏移。
        ESP_LOGE(TAG, "需要横屏 320x240,当前逻辑分辨率 %ux%u", w, h);
        return ESP_ERR_INVALID_STATE;
    }

    s_keys = xQueueCreate(APP_KEY_QUEUE_LEN, sizeof(key_msg_t));
    if (!s_keys) return ESP_ERR_NO_MEM;

    // 断点写在 NVS。初始化失败只影响"下次开机还能不能继续",不影响这一局能不能打;
    // 这里不自动擦分区——那会连配网信息一起抹掉。
    const esp_err_t nvs_err = nvs_flash_init();
    if (nvs_err != ESP_OK) {
        ESP_LOGE(TAG, "NVS 初始化失败: %s,进度不落盘", esp_err_to_name(nvs_err));
    }
    store_read();
    if (!bsp_lvgl_lock(1000)) {
        vQueueDelete(s_keys);
        s_keys = NULL;
        return ESP_ERR_INVALID_STATE;
    }
    home_build();
    lv_mem_monitor_t mon;
    lv_mem_monitor(&mon);
    // 池子够不够只有在这块板上才看得出来:满了以后 lv_obj_create 直接返回 NULL。
    ESP_LOGI(TAG, "LVGL 池:已用 %u / 峰值 %u / 共 %u 字节",
             (unsigned)(mon.total_size - mon.free_size), (unsigned)mon.max_used,
             (unsigned)mon.total_size);
    bsp_lvgl_unlock();

    if (xTaskCreate(shooter_task, "shooter", APP_TASK_STACK, NULL, 6, &s_task) != pdPASS) {
        s_task = NULL;
        vQueueDelete(s_keys);
        s_keys = NULL;
        return ESP_ERR_NO_MEM;
    }
    ESP_LOGI(TAG, "就绪:上/下换车道,按确定暂停;暂停页进商店买枪换枪");
    return ESP_OK;
}
