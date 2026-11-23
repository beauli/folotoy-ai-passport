// No LVGL task may see the display until the rounding callback is registered.
#include <assert.h>
#include <stddef.h>
#include <stdio.h>
#include "../components/bsp/src/bsp_display_lvgl.c"

static lv_display_t display;
static int panel_present = 1, lock_depth, port_live, display_live, callback_live;
static int fail_lock, fail_port, fail_display, fail_event, init_calls, unlocked_flushes;
static int fail_rotation, rotation_calls;
static int panel_token, io_token;
esp_lcd_panel_handle_t bsp_display_panel(void) { return panel_present ? &panel_token : NULL; }
esp_lcd_panel_io_handle_t bsp_display_io(void) { return &io_token; }
esp_err_t lvgl_port_init(const lvgl_port_cfg_t *cfg) {
    (void)cfg; ++init_calls; assert(!port_live);
    if (fail_port) return ESP_ERR_NO_MEM;
    port_live = 1; return ESP_OK;
}
esp_err_t lvgl_port_deinit(void) {
    // The real API is asynchronous: returning does not release the context.
    assert(false && "Display rollback must not deinit/reinitialize the live port");
    return ESP_OK;
}
bool lvgl_port_lock(uint32_t timeout) {
    (void)timeout; assert(port_live);
    if (fail_lock) return false;
    ++lock_depth; return true;
}
void lvgl_port_unlock(void) {
    assert(lock_depth > 0);
    --lock_depth;
    if (!lock_depth && display_live) {
        assert(callback_live); // Simulate rendering as soon as the lock is free.
        ++unlocked_flushes;
    }
}
lv_display_t *lvgl_port_add_disp(const lvgl_port_display_cfg_t *cfg) {
    assert(lock_depth > 0 && cfg->panel_handle == &panel_token && !display_live);
    assert(lvgl_port_lock(0)); // Real port takes and releases a recursive lock.
    if (!fail_display) {
        display_live = 1;
        display.hres = cfg->hres;
        display.vres = cfg->vres;
        display.rotation = 0;
    }
    lvgl_port_unlock();
    return fail_display ? NULL : &display;
}
void lv_display_set_rotation(lv_display_t *disp, int rotation) {
    assert(disp == &display && lock_depth && display_live);
    ++rotation_calls;
    if (fail_rotation) return; // 面板/分辨率没跟上:注册流程必须当失败处理
    display.rotation = rotation;
    if (rotation == LV_DISPLAY_ROTATION_90) {
        display.hres = BSP_LCD_H;
        display.vres = BSP_LCD_W;
    } else {
        display.hres = BSP_LCD_W;
        display.vres = BSP_LCD_H;
    }
}
esp_err_t lvgl_port_remove_disp(lv_display_t *disp) {
    assert(disp == &display && lock_depth && display_live);
    display_live = callback_live = 0; return ESP_OK;
}
void lv_display_add_event_cb(lv_display_t *disp, void (*cb)(lv_event_t *), int code, void *user) {
    (void)user;
    assert(lock_depth && disp == &display && code == LV_EVENT_FLUSH_START && cb == rounded_flush_event);
    if (!fail_event) callback_live = 1;
}
uint32_t lv_display_get_event_count(lv_display_t *disp) {
    assert(disp == &display && lock_depth);
    return 1 + callback_live; // The display already owns an internal callback.
}
static void expect_failure(void) {
    assert(bsp_lvgl_init() == NULL);
    assert(!s_disp && !lock_depth && !display_live);
    assert(!bsp_lvgl_lock(0));
}
// 显示回滚后 port 仍保留,可以直接再注册一次;unlocked_flushes 归零便于分阶段断言。
static void expect_reinit(void) {
    s_disp = NULL;
    display.buffer = (lv_draw_buf_t){0};
    display_live = callback_live = 0;
    unlocked_flushes = 0;
}
int main(void) {
    panel_present = 0; expect_failure(); panel_present = 1;
    fail_port = 1; expect_failure(); fail_port = 0;
    const int failed_init_calls = init_calls;
    expect_failure(); // A partially initialized port cannot safely be re-created.
    assert(init_calls == failed_init_calls);
    s_port_init_failed = false; // Simulate reboot for remaining scenarios.
    fail_lock = 1; expect_failure(); fail_lock = 0;
    const int retained_init_calls = init_calls;
    fail_display = 1; expect_failure(); fail_display = 0;
    fail_event = 1; expect_failure(); fail_event = 0;
    assert(bsp_lvgl_init() == &display);
    assert(init_calls == retained_init_calls); // Display retries reuse the port.
    assert(callback_live && !lock_depth && unlocked_flushes == 1);
    const int before = init_calls;
    assert(bsp_lvgl_init() == &display && init_calls == before);
    assert(bsp_lvgl_lock(5)); bsp_lvgl_unlock();
    uint16_t pixels[BSP_LCD_W] = {0};
    for (int x = 0; x < BSP_LCD_W; ++x) pixels[x] = 0xffff;
    display.buffer = (lv_draw_buf_t){ .data = (uint8_t *)pixels, .header.stride = sizeof(pixels) };
    lv_area_t area = { .x1 = 0, .y1 = 0, .x2 = BSP_LCD_W - 1, .y2 = 0 };
    lv_event_t ev = { .target = &display, .area = &area };
    rounded_flush_event(&ev);
    assert(pixels[0] == 0 && pixels[BSP_LCD_W - 1] == 0 && pixels[BSP_LCD_W / 2] == 0xffff);
    expect_reinit();

    // 横屏:朝向只能在注册之前定,注册时按 MADCTL 换轴拿到 320x240 逻辑空间。
    assert(bsp_display_orientation() == BSP_ORIENT_PORTRAIT);
    assert(bsp_display_set_orientation(BSP_ORIENT_LANDSCAPE));
    assert(bsp_display_orientation() == BSP_ORIENT_LANDSCAPE);
    uint16_t sized_w = 0, sized_h = 0;
    bsp_display_size(&sized_w, &sized_h); // 未注册时按目标朝向给出
    assert(sized_w == BSP_LCD_H && sized_h == BSP_LCD_W);
    fail_rotation = 1; expect_failure(); fail_rotation = 0;
    assert(rotation_calls == 1);
    assert(bsp_lvgl_init() == &display);
    assert(display.hres == BSP_LCD_H && display.vres == BSP_LCD_W);
    bsp_display_size(&sized_w, &sized_h);
    assert(sized_w == BSP_LCD_H && sized_h == BSP_LCD_W);
    assert(!bsp_display_set_orientation(BSP_ORIENT_PORTRAIT)); // 注册之后拒绝改
    // 遮罩按【逻辑】320x240 算:横屏整行刷屏时两端仍被遮黑,中间保留。
    uint16_t wide[BSP_LCD_H] = {0};
    for (int x = 0; x < BSP_LCD_H; ++x) wide[x] = 0xffff;
    display.buffer = (lv_draw_buf_t){ .data = (uint8_t *)wide, .header.stride = sizeof(wide) };
    lv_area_t wide_area = { .x1 = 0, .y1 = 0, .x2 = BSP_LCD_H - 1, .y2 = 0 };
    lv_event_t wide_ev = { .target = &display, .area = &wide_area };
    rounded_flush_event(&wide_ev);
    assert(wide[0] == 0 && wide[BSP_LCD_H - 1] == 0 && wide[BSP_LCD_H / 2] == 0xffff);
    expect_reinit();
    assert(bsp_display_set_orientation(BSP_ORIENT_PORTRAIT));
    assert(bsp_lvgl_init() == &display);
    assert(display.hres == BSP_LCD_W && display.vres == BSP_LCD_H);
    assert(rotation_calls == 2); // 横屏失败+成功各一次,竖屏阶段不再换轴
    bsp_display_size(&sized_w, &sized_h);
    assert(sized_w == BSP_LCD_W && sized_h == BSP_LCD_H);
    puts("BSP LVGL initialization tests: PASS");
}
