idf_component_register(
    SRCS "main.c"
         "app_shooter.c"
         "shooter_game.c"
    INCLUDE_DIRS "." "../assets/images"
    REQUIRES bsp esp_hw_support esp_timer nvs_flash
)

# 中文字体子集与战场贴图(生成方法与字符清单见 assets/README.md)。放在这里而不是
# SRCS,是为了让"应用代码"和"由工具生成的资源"在 diff 里一眼能分开。
target_sources(${COMPONENT_LIB} PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}/../assets/fonts/app_font_16.c"
    "${CMAKE_CURRENT_LIST_DIR}/../assets/fonts/app_font_20.c"
    "${CMAKE_CURRENT_LIST_DIR}/../assets/images/shooter_sprites.c"
)
