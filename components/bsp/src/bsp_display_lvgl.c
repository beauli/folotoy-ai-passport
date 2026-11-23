// components/bsp/src/bsp_display_lvgl.c
// LVGL 接入单独成文件:不用 LVGL 的开发者删掉本文件 + idf_component.yml 里的两条依赖即可。
#include "bsp_display.h"
#include "bsp_display_rounding.h"
#include "bsp_pins.h"
#include "esp_lvgl_port.h"
#include "esp_log.h"
#include <string.h>

static const char *TAG = "bsp_lvgl";

#define BSP_LVGL_DRAW_BUFFER_LINES 40

static lv_display_t *s_disp;
static bool s_port_initialized;
static bool s_port_init_failed;
// 朝向只在显示注册之前有意义:注册之后再翻,面板换轴与 LVGL 分辨率重排要同时发生,
// 注册流程没有为这种切换做过验证。
static bsp_display_orient_t s_orient = BSP_ORIENT_PORTRAIT;

static void rounded_flush_event(lv_event_t *event)
{
    lv_display_t *disp = lv_event_get_target(event);
    const lv_area_t *area = lv_event_get_param(event);
    lv_draw_buf_t *draw_buf = lv_display_get_buf_active(disp);
    if (!area || !draw_buf || !draw_buf->data ||
        lv_display_get_color_format(disp) != LV_COLOR_FORMAT_RGB565) {
        return;
    }

    const int32_t width = lv_area_get_width(area);
    if (draw_buf->header.stride < (uint32_t)width * sizeof(uint16_t)) return;

    // 遮罩按【逻辑】分辨率算:横屏时 LVGL 的渲染空间就是 320x240,缓冲里的行也落在
    // 这个空间里,写死 BSP_LCD_W/H 会把圆角算到画面中间去。圆角矩形转置后仍是同半径的
    // 圆角矩形,所以物理玻璃的四角照样被正确遮掉。
    const int32_t screen_w = lv_display_get_horizontal_resolution(disp);
    const int32_t screen_h = lv_display_get_vertical_resolution(disp);

    for (int32_t y = area->y1; y <= area->y2; ++y) {
        uint16_t *row = (uint16_t *)(draw_buf->data +
                                     (y - area->y1) * draw_buf->header.stride);
        int32_t visible_x1;
        int32_t visible_x2;
        if (!bsp_display_rounded_row_span(y, screen_w, screen_h,
                                          BSP_LVGL_SCREEN_RADIUS, &visible_x1,
                                          &visible_x2)) {
            memset(row, 0, (size_t)width * sizeof(uint16_t));
            continue;
        }
        // Only clear pixels outside the visible span. The port swaps RGB565
        // bytes after this event; black is 0 in either byte order.
        const int32_t clear_left_end = visible_x1 > area->x2 ? area->x2 : visible_x1 - 1;
        const int32_t clear_right_start = visible_x2 < area->x1 ? area->x1 : visible_x2 + 1;
        for (int32_t x = area->x1; x <= clear_left_end; ++x) {
            row[x - area->x1] = 0;
        }
        for (int32_t x = clear_right_start; x <= area->x2; ++x) {
            row[x - area->x1] = 0;
        }
    }

}

bool bsp_display_set_orientation(bsp_display_orient_t orient) {
    if (s_disp) {
        ESP_LOGE(TAG, "显示已注册,朝向不可再改(需 %s)",
                 orient == BSP_ORIENT_LANDSCAPE ? "横屏" : "竖屏");
        return false;
    }
    s_orient = orient;
    return true;
}

bsp_display_orient_t bsp_display_orientation(void) { return s_orient; }

void bsp_display_size(uint16_t *width, uint16_t *height) {
    uint16_t w = s_orient == BSP_ORIENT_LANDSCAPE ? (uint16_t)BSP_LCD_H : (uint16_t)BSP_LCD_W;
    uint16_t h = s_orient == BSP_ORIENT_LANDSCAPE ? (uint16_t)BSP_LCD_W : (uint16_t)BSP_LCD_H;
    if (s_disp && bsp_lvgl_lock(500)) {
        // 以 LVGL 实际生效的逻辑分辨率为准:朝向未生效时 bsp_lvgl_init() 已经失败返回,
        // 这里读到的值与 BSP_LCD_* 不一致也只可能是朝向切换成功后的 320x240。
        w = (uint16_t)lv_display_get_horizontal_resolution(s_disp);
        h = (uint16_t)lv_display_get_vertical_resolution(s_disp);
        bsp_lvgl_unlock();
    }
    if (width) *width = w;
    if (height) *height = h;
}

lv_display_t *bsp_lvgl_init(void) {
    if (s_disp) return s_disp;
    if (!bsp_display_panel()) {
        ESP_LOGE(TAG, "请先成功调用 bsp_display_init()");
        return NULL;
    }

    if (!s_port_initialized) {
        // Port 2.9.0 has no public completion handshake for asynchronous deinit.
        // Never overwrite a possibly live context after a partial port failure.
        if (s_port_init_failed) {
            ESP_LOGE(TAG, "LVGL port 初始化未完成，需重启后重试");
            return NULL;
        }
        const lvgl_port_cfg_t pc = ESP_LVGL_PORT_INIT_CONFIG();
        if (lvgl_port_init(&pc) != ESP_OK) {
            s_port_init_failed = true;
            ESP_LOGE(TAG, "lvgl_port_init 失败，需重启后重试");
            return NULL;
        }
        s_port_initialized = true;
    }

    const lvgl_port_display_cfg_t dc = {
        .panel_handle = bsp_display_panel(),
        .io_handle    = bsp_display_io(),
        // ⚠ C3 无 PSRAM,DMA 只能用内部 RAM。40 行单缓冲约 19.2KB，
        // 可减少窗口命令和队列提交次数；仍保留单缓冲，避免双缓冲挤压音频/Wi-Fi。
        .buffer_size   = (uint32_t)BSP_LCD_W * BSP_LVGL_DRAW_BUFFER_LINES,
        .double_buffer = false,
        .hres = BSP_LCD_W, .vres = BSP_LCD_H,
        // 旋转/镜像必须在这里配:esp_lvgl_port 注册显示时会重新下发 MADCTL,
        // 覆盖 bsp_display.c 里 esp_lcd_panel_mirror() 的设置。
        .rotation = { .swap_xy = false, .mirror_x = false, .mirror_y = false },
        // swap_bytes:LVGL 输出小端 RGB565,ST7789 走 SPI 要大端 → 需交换高低字节。
        .flags = { .buff_dma = true, .swap_bytes = true },
    };
    // The port mutex is recursive. Keep registration and the mask callback in
    // one critical section, before the new display can produce its first flush.
    if (!lvgl_port_lock(0)) {
        ESP_LOGE(TAG, "LVGL 初始化加锁失败");
        return NULL;
    }
    lv_display_t *disp = lvgl_port_add_disp(&dc);
    bool mask_registered = false;
    if (disp) {
        // LVGL 9.5 returns void here; check the list while still holding the lock.
        const uint32_t count = lv_display_get_event_count(disp);
        lv_display_add_event_cb(disp, rounded_flush_event, LV_EVENT_FLUSH_START, NULL);
        mask_registered = lv_display_get_event_count(disp) == count + 1;
    }
    if (!mask_registered) {
        ESP_LOGE(TAG, "LVGL display 或圆角回调注册失败");
        if (disp) lvgl_port_remove_disp(disp);
        lvgl_port_unlock();
        // Retain the initialized port for retry. Deinit is asynchronous and can
        // race the next init (or even run before the task sets running=true).
        return NULL;
    }

    if (s_orient == BSP_ORIENT_LANDSCAPE) {
        // 逻辑空间转成 320x240。esp_lvgl_port 在同一次调用里重新下发面板 MADCTL 的换轴位
        // 与镜像位,并把每次刷屏的窗口换算到面板地址空间——不需要第二块全屏缓冲,也不占 CPU,
        // 这是这块无 PSRAM 的板子唯一便宜的横屏路子。
        lv_display_set_rotation(disp, LV_DISPLAY_ROTATION_90);
    }
    // 两种朝向都按 LVGL 实际登记的逻辑分辨率复核:分辨率读不回期望值意味着布局会照着
    // 另一套坐标画,不如在这里失败并保留可重试的 port。
    const uint16_t logical_w = (uint16_t)lv_display_get_horizontal_resolution(disp);
    const uint16_t logical_h = (uint16_t)lv_display_get_vertical_resolution(disp);
    const uint16_t want_w = (uint16_t)(s_orient == BSP_ORIENT_LANDSCAPE ? BSP_LCD_H : BSP_LCD_W);
    const uint16_t want_h = (uint16_t)(s_orient == BSP_ORIENT_LANDSCAPE ? BSP_LCD_W : BSP_LCD_H);
    const bool orient_ok = (logical_w == want_w && logical_h == want_h);
    if (!orient_ok) {
        ESP_LOGE(TAG, "显示朝向未生效(逻辑 %ux%u，期望 %ux%u)，不带着错的布局继续",
                 logical_w, logical_h, want_w, want_h);
        lvgl_port_remove_disp(disp);
        lvgl_port_unlock();
        // Retain the initialized port for retry, same as the callback rollback above.
        return NULL;
    }

    // Mask the final RGB565 flush instead of using root-screen clip_corner.
    // Full-screen rounded clipping creates an ARGB layer that does not fit the
    // 24 KB LVGL pool reliably on this no-PSRAM target.
    s_disp = disp;
    lvgl_port_unlock();

    ESP_LOGI(TAG, "LVGL 就绪 %ux%u，朝向=%s，全局圆角=%d，外部填充=黑色",
             logical_w, logical_h,
             s_orient == BSP_ORIENT_LANDSCAPE ? "横屏" : "竖屏",
             BSP_LVGL_SCREEN_RADIUS);
    return s_disp;
}

bool bsp_lvgl_lock(int timeout_ms) {
    if (!s_disp) return false;
    return lvgl_port_lock(timeout_ms);
}
void bsp_lvgl_unlock(void) {
    if (s_disp) lvgl_port_unlock();
}
