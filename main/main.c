// main/main.c —— 射手游戏应用的启动路径:板级初始化 + 横屏朝向 + 按键接入。
// 玩法数值与判定在 main/shooter_game.c,页面与运行任务在 main/app_shooter.c。
//
// 按键语义:
//   上/下 短按   主页=选条目;战斗中=换车道;已在最下车道再往下=进商店;商店里=浏览武器;暂停页/失败页=选菜单
//   确定  短按   主页=开局;商店里=买枪或换枪;暂停页=继续或回主页;失败页=再来一局或回主页
//   确定  长按   战斗中=进暂停页
//
// 参考示例的演示菜单不参与本应用编译:游戏有自己的主页与版式,而演示页的坐标是按
// 240x320 竖屏手写的,横屏启动后会对不上。文件都留在树里,主机测试与硬件验证页照常单独构建。
#include "bsp_i2c.h"
#include "bsp_display.h"
#include "bsp_button.h"
#include "bsp_pins.h"      // 错误日志里要打印 BSP_LCD_* 引脚号
#include "app_shooter.h"
#include "key_guard.h"
#include "esp_log.h"
#include "esp_sleep.h"
#include "esp_timer.h"

static const char *TAG = "main";

static volatile bool s_input_ready;

// Waking from deep sleep by key reboots the chip while that key is still held: the
// button component starts a few hundred milliseconds later, registers a press that
// is already down, and grades it a long press once it has been down for its
// threshold (500 ms here), so an unintended pause fires almost immediately. Drop
// key actions until that press comes up; the deadline is only a safety net so a
// stuck key cannot leave the pad dead. The state machine lives in key_guard.h so it
// can be unit-tested without the rest of the app.
#define KEY_GUARD_MAX_US (10LL * 1000 * 1000)
static key_guard_t s_key_guard;

// button callbacks run on the shared esp_timer task; hand off to the app queue and
// return immediately — the game task is the only place that touches LVGL or NVS.
static void on_key(bsp_btn_t btn, bsp_btn_ev_t ev, void *user) {
    (void)user;
    // Consume the guard before the readiness check: a release can arrive after the
    // post-init voltage sample but before the app accepts keys, and dropping it here
    // would leave the guard armed to swallow the next real press.
    const bool was_armed = s_key_guard.armed;
    if (key_guard_consume(&s_key_guard, ev == BSP_BTN_RELEASE, esp_timer_get_time())) {
        // The release and the deadline both arrive on this task; log the disarm
        // transition once it happens.
        if (was_armed && !s_key_guard.armed) {
            ESP_LOGI(TAG, "唤醒键已松手,按键恢复响应");
        }
        return;
    }
    if (!s_input_ready) return;
    app_shooter_key(btn, ev);
}

void app_main(void) {
    ESP_LOGI(TAG, "FoloToy AI Passport 射手游戏启动");
    const uint32_t wake_causes = esp_sleep_get_wakeup_causes();
    if (wake_causes & ~(1u << ESP_SLEEP_WAKEUP_UNDEFINED)) {
        ESP_LOGI(TAG, "休眠唤醒原因位图: 0x%02x", (unsigned)wake_causes);
    }
    // 按键唤醒时,那颗键在整个启动期间还按着。先挡住它的动作(见 on_key)。
    if (wake_causes & (1u << ESP_SLEEP_WAKEUP_GPIO)) {
        key_guard_arm(&s_key_guard, esp_timer_get_time(), KEY_GUARD_MAX_US);
        ESP_LOGI(TAG, "按键唤醒:先屏蔽按键动作,直到那颗键松手");
    }

    bsp_i2c_init();
    bsp_i2c_scan();

    // 朝向必须在首次注册显示之前定:游戏按 320x240 排,而面板物理上是 240x320,
    // 换轴交给 ST7789 的 MADCTL,不占 CPU 也不需要第二块缓冲。
    if (!bsp_display_set_orientation(BSP_ORIENT_LANDSCAPE)) {
        ESP_LOGE(TAG, "横屏朝向设置失败,游戏无法按 320x240 排版");
        return;
    }

    // 屏幕是本应用的唯一输出,失败就没有画面可言 —— 打清楚日志后退出。
    if (bsp_display_init() != ESP_OK || !bsp_lvgl_init()) {
        ESP_LOGE(TAG, "显示/LVGL 初始化失败,游戏无法继续。"
                      "检查 SPI 接线(MOSI=%d SCLK=%d CS=%d DC=%d BL=%d)",
                 BSP_LCD_MOSI, BSP_LCD_SCLK, BSP_LCD_CS, BSP_LCD_DC, BSP_LCD_BL);
        return;
    }
    bsp_display_backlight(100);

    if (app_shooter_start() != ESP_OK) {
        ESP_LOGE(TAG, "游戏启动失败,参考上面的显示/NVS 错误日志");
        return;
    }
    s_input_ready = true;

    const esp_err_t button_err = bsp_button_init(on_key, NULL);
    if (button_err != ESP_OK) {
        ESP_LOGE(TAG, "按键初始化失败: %s", esp_err_to_name(button_err));
        return;
    }
    if (s_key_guard.armed) {
        // 若唤醒键在按键驱动启动前就已松手,组件不会产生 release 事件,守卫会一直
        // 拦到兜底。初始化完成后按真实电压同步一次:已松手立即撤防。
        const bool released = bsp_button_read_mv() >= BSP_BTN_MV_RELEASED_MIN;
        key_guard_sync_released(&s_key_guard, released);
        if (!s_key_guard.armed) {
            ESP_LOGI(TAG, "唤醒键在按键驱动启动前已松手,提前撤防");
        }
    }

    ESP_LOGI(TAG, "就绪:上/下换车道,最下车道再往下进商店,确定买枪或换枪,长按确定暂停");
}
