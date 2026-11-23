// main/app_shooter.h —— 射手游戏的应用层:页面、LVGL 对象池、按键队列与断点落盘。
// 玩法数值与判定全部在 main/shooter_game.c,本文件只负责"把它画出来"。
#pragma once

#include "bsp_button.h"
#include "esp_err.h"

// 建主页并起游戏任务。调用前必须已经 bsp_lvgl_init(),且朝向是横屏
// (bsp_display_set_orientation() 要在首次注册显示之前调用)。
esp_err_t app_shooter_start(void);

// 按键回调:只入队,不做任何慢活(本函数跑在 esp_timer 任务上)。
void app_shooter_key(bsp_btn_t btn, bsp_btn_ev_t ev);
