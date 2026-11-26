<p align="right">
  <strong>简体中文</strong> · <a href="README.md">English</a>
</p>

# 资源目录（Assets）

本目录集中存放可复用的资源（字库、图片、音乐、电池参数等），按资源类型分子目录管理。每个资源放在其类型对应的子目录，并记录放置路径、命名方式、集成方式与来源/许可。二进制资源（字体、图片、音频）不属于纯 markdown 文档，请勿与文档混放。涉及版权/授权的资源需注明来源与许可。

## 字库（fonts）

可复用的字库文件与生成的字库源码放在 `fonts/`。

- 命名要能反映字族、字重、字级与格式。
- 记录来源、许可、字符范围、转换命令与目标放置路径。
- 添加字库前评估 Flash 与内部 RAM 影响；ESP32-C3 无 PSRAM。
- 不提交许可不允许分发的字库。

### 射手游戏 UI 子集字库（`app_font_16` / `app_font_20`）

射手游戏使用简体中文界面文字。`sdkconfig.defaults` 中启用的 Montserrat
字库不含任何汉字字形；LVGL 内置的 `source_han_sans_sc_16_cjk` 字库仅覆盖
1456 个码位，缺少本界面所需的许多字符。因此按下面的记录专门生成了子集字库。

| 项目 | 内容 |
| --- | --- |
| 字族与字重 | Noto Sans SC，Regular（即 Adobe Source Han Sans SC 的 Google Noto CJK 版本） |
| 字库版本 | 2.004 —— `name` 表记录为 `2.004;GOOG;NotoSansSC-Regular;ADOBE` |
| 来源 | [`notofonts/noto-cjk`](https://github.com/notofonts/noto-cjk) 中的 `Sans/SubsetOTF/SC/NotoSansSC-Regular.otf` |
| 源文件大小与校验和 | 8,331,336 字节；SHA-256 `faa6c9df652116dde789d351359f3d7e5d2285a2b2a1f04a2d7244df706d5ea9` |
| 许可 | SIL Open Font License 1.1（<https://scripts.sil.org/OFL>），依据字库自身 `name` 表中的许可说明与许可网址记录确认；本项目可以再分发 |
| 生成文件 | [`fonts/app_font_16.c`](fonts/app_font_16.c) —— 142,084 字节；[`fonts/app_font_20.c`](fonts/app_font_20.c) —— 195,833 字节 |
| 导出符号 | `app_font_16`、`app_font_20`（均为 `const lv_font_t`） |
| 字符清单 | [`fonts/shooter_font_symbols.txt`](fonts/shooter_font_symbols.txt) —— 传给 `--symbols` 的 113 个不重复非 ASCII 字符：当前界面在用的文案、U+00B7 间隔号，以及已经改掉的旧文案留下的字符。清单只增不减，重新生成子集时不会删掉某个版本还在渲染的字形。 |
| 覆盖范围 | 通过 `--range` 覆盖可打印 ASCII `0x20`-`0x7E`，再加上述清单：每个字号共 208 个码位、208 个字形 |
| 工具 | lv_font_conv 1.5.3，使用 `npx --yes lv_font_conv@1.5.3` 运行 |
| 字级与位深 | 16 px 与 20 px，`--bpp 4`、`--no-compress`、`--format lvgl`、`--lv-include lvgl.h` |
| 目标放置路径 | 编译进 `main` 组件；把两个 `.c` 文件加入其源码列表，并在页面代码中分别 `LV_FONT_DECLARE()`。菜单文字用 16 px，标题用 20 px。 |

主机侧实测的 Flash 开销：16 px 的 `glyph_bitmap` 数据为 17,335 字节，20 px 为
26,346 字节；分别编译单个文件后约产生 21 KB 与 30 KB 只读数据。两份数据都是
`const`，存放在 Flash 而非 RAM 中——由于目标 ESP32-C3 没有 PSRAM，这一点必须
纳入考量。

转换命令（在仓库根目录执行）：

```bash
# 数 MB 的源字库刻意不提交进仓库。先下载到仓库外的临时目录；
# 若 GitHub raw 端点过慢，可改用下面的 jsDelivr gcore 镜像（实测可快速取到完整文件）。
FONT=/tmp/passport-font/NotoSansSC-Regular.otf
curl -sSL -o "$FONT" \
  "https://gcore.jsdelivr.net/gh/notofonts/noto-cjk@main/Sans/SubsetOTF/SC/NotoSansSC-Regular.otf"

SYMBOLS=$(cat assets/fonts/shooter_font_symbols.txt)

npx --yes lv_font_conv@1.5.3 \
  --font "$FONT" --size 16 --bpp 4 --format lvgl --no-compress \
  --lv-include lvgl.h --lv-font-name app_font_16 \
  --range 0x20-0x7e --symbols "$SYMBOLS" \
  -o assets/fonts/app_font_16.c

npx --yes lv_font_conv@1.5.3 \
  --font "$FONT" --size 20 --bpp 4 --format lvgl --no-compress \
  --lv-include lvgl.h --lv-font-name app_font_20 \
  --range 0x20-0x7e --symbols "$SYMBOLS" \
  -o assets/fonts/app_font_20.c
```

两次运行都必须退出码为 0 且 stderr 为空——lv_font_conv 会为每一个找不到的字形
发出警告，因此只要 stderr 有输出就说明存在被静默丢弃的字符。重新执行上述命令
生成的文件与已提交的文件逐字节一致，仅各文件头部 `Opts` 注释里记录的输出路径
不同。

要验证覆盖率而不是只相信命令退出码，请按 LVGL 运行时的方式解析生成文件：展开
`lv_font_fmt_txt_cmap_t cmaps[]` 中的每一项（当 `.unicode_list = NULL` 时覆盖
连续的 `range_start .. range_start + range_length - 1`，否则覆盖 `range_start`
加上命名数组 `unicode_list_N[]` 中的每个偏移），随后断言 `0x20`-`0x7E` 与清单
中的每个字符都存在。上文的 208 个码位就是这样得出的；同样的检查也证实 LVGL
内置 CJK 字库缺少清单中的 49 个字符。

界面新增中文文案后，把新的不重复字符追加到
`fonts/shooter_font_symbols.txt`，然后重新执行两条命令；不要手工修改生成的 `.c`
文件。

## 图片（images）

可复用的源图与生成的显示资产放在 `images/`。

| 文件 | 尺寸与格式 | 用途与来源 |
| --- | --- | --- |
| [`images/home.jpg`](images/home.jpg) | 3840 × 2160，JPEG | 嵌入中英文项目 README 的产品主图，突出 AI Passport 产品形象与开放、人人可创作的理念。 |
| [`images/readme-hardware-specs.png`](images/readme-hardware-specs.png) | 2172 × 724，PNG RGBA | 保留为可选技术参考图，不再用于首页主视觉。于 2026-09-17 使用内置图像生成工具为本仓库生成；已根据文档中的硬件能力契约核对图中的六项标签与参数。 |
| [`images/logo-wordmark.png`](images/logo-wordmark.png) | 1648 × 336，PNG RGBA | 从仓库原始 `images/logo.png` 中精确裁切并去除背景的黑色字标；用于中英文项目 README 的浅色主题。 |
| [`images/logo-wordmark-dark.png`](images/logo-wordmark-dark.png) | 1648 × 336，PNG RGBA | 提取字标的白色版本；README 使用 `<picture>` 在 GitHub 深色主题下显示。 |
| [`images/shooter_sprites.c`](images/shooter_sprites.c) | C 源文件 519,364 字节，5,557 行 | 射手游戏战场的生成贴图：23 张预乘 alpha 的 ARGB8888 图片，像素数据共 81,272 字节。见下文[射手战场位图贴图](#射手战场位图贴图)。 |
| [`images/shooter_sprites.h`](images/shooter_sprites.h) | 头文件 2,975 字节，63 行 | 上述贴图的 `extern` 声明列表，以及界面定位贴图时要用的四个对齐宏。 |
| [`images/shooter_sprites_preview.png`](images/shooter_sprites_preview.png) | 704 × 1892，PNG | 4 倍大图：每张贴图旁边标出它在引擎里的绘制框。仅供人工核对，不参与编译。 |
| [`images/shooter_battlefield_preview.png`](images/shooter_battlefield_preview.png) | 640 × 480，PNG | 2 倍仿真战图：按界面用的同一套几何，把贴图摆进真正的 320 × 240 战场。仅供人工核对，不参与编译。 |

- 使用描述性命名，并记录尺寸、像素格式、转换步骤与目标路径。
- 优先采用适合 240 × 320 RGB565 显示的格式，并纳入 Flash 与内部 RAM 考量。
- 许可允许时保留可编辑源文件，并记录来源与许可。
- 图片中不得包含设备二维码秘密、凭证或个人数据。

### 射手战场位图贴图

射手游戏的战场把房子、特种兵射手、两种僵尸、子弹、命中特效和五个武器图标都改成位图
贴图，不再用矩形块堆叠，这样一只 18 × 30 的僵尸在玩家看得见的距离上仍像一个人。
所有内容只由一个脚本产出：

| 项目 | 说明 |
| --- | --- |
| 生成脚本 | [`../tools/gen_shooter_sprites.py`](../tools/gen_shooter_sprites.py) —— 只用 Python 标准库，不需要图像编辑器或任何第三方像素素材 |
| 命令 | 在仓库根目录执行 `python3 tools/gen_shooter_sprites.py`；一次运行同时重写两份生成源码和两张预览图 |
| 产物 | 23 个 `const lv_image_dsc_t` 符号，全部以 `spr_*` 命名：普通僵尸与巨人僵尸各有行走帧和中弹帧，五把枪各一张“射手 + 枪”合成图（`spr_player_pistol` … `spr_player_gatling`），再加房子、子弹、四张特效画布、滚筒、两张掉落卡片和商店页要用的五个武器图标 |
| 像素格式 | 预乘 alpha 的 ARGB8888（`LV_IMAGE_FLAGS_PREMULTIPLIED`），`stride = 宽 * 4`，`LV_COLOR_FORMAT_ARGB8888`，并用 `LV_ATTRIBUTE_MEM_ALIGN` 对齐 |
| Flash 开销 | 像素数据 81,272 字节，全部 `const`，另加描述符本身；不会复制进 RAM，这在无 PSRAM 的 ESP32-C3 上很关键 |
| 几何 | 画布尺寸在脚本里按 `main/shooter_game.h` 的同一条公式推导（车道框、房子框、角色框），美术与碰撞框不会悄悄走偏 |
| 目标放置路径 | 通过 `main/CMakeLists.txt` 里的 `target_sources()` 编进 `main` 组件，并把 `assets/images` 加入其头文件搜索路径；页面代码 `#include "shooter_sprites.h"` |
| 许可 | 为本仓库原创的美术，不含任何第三方素材 |

**画风。** 每个角色先用四肢与椭圆画进自己的小画布，再按材质套三级色阶（高光、
中间调、暗部），最后按成品轮廓描一圈一像素的描边。房子沿用之前平面美术的识别色——
同一座土黄房子——所以这一版读起来仍是“细节更多”，而不是“换了一批角色”。真正改的是
平面美术里画得太抽象的两个角色：

* 小人换成特种兵。20×28 的格子里军衔只能靠形状认，不能靠纹理：头盔圆顶、帽檐探出
  额头、檐上装夜视仪座、檐下一条亮色防弹镜，战术背心腹部挂一只弹匣袋，背心以外的
  地方才铺数码迷彩。沙色背心是全身最亮的一块，这是有意为之——照真装备画出来的特种兵
  在深色战场上就是一团黑，这活儿以前由那件浅灰外套来干。
* 僵尸借的是恐怖片这一类型的通用语汇，不是某一部作品的角色：脊背弓起，头颅落在髋部
  前方而不是正上方；两条手臂都探出躯干剪影，手不再贴在身上看不见；胸口把自己的衬衫
  咬穿，露出肋骨、一块烂肉和干涸的血；裤脚撕烂露出小腿；眼窝里只剩一点眼白。这些是
  类型特征而不是某个角色——没有描摹或复制任何现存游戏、影视的图形，美术仍是本仓库
  原创。

图层顺序才是僵尸读得清的原因：前伸的那条手臂画在胸口*之前*，胸口盖掉它的内侧，只有
小臂和手露在剪影外；拖在后面的一条则是盖在苍白躯干*之上*的一道窄破袖。两条同样材质
的裸臂会糊成一块，本轮第一稿正是这样。皮肤随后只加稀疏的烂肉噪点——在这个尺寸上，
密噪点看着是雪花，不是腐烂。每把枪只在自己的列网格里画一次，商店图标
与持枪合成图用的是同一张，两者不可能对不上；剪影上留下的正是认得出型号的细节——
套筒与后斜握把、整条木托加下折的拉机柄、导气管下方的香蕉弹匣、粗机匣上的散热环、
黄铜驱动轴前的三根分置枪管。枪身长度从手枪的 13 列到机枪的 23 列，五个商店图标
就是靠这个差距一眼分开；`GUN_LENGTH` 同时决定剪影有多长、合成图里枪托往后够到肩上
哪个位置。枪的颜色也照着真枪来：`S` 是枪身金属——烤蓝或磷化钢，色阶
`94a2b5/555f6f/262c36`；`W` 是核桃木；`N` 是现代枪械握把、护圈和弹匣那种近黑的
工程聚合物。第一版精灵那种接近白色的“钢”已经去掉：沙色背心配浅枪，在战斗距离上会
糊成一团，而真枪只有一行朝着天。射手的手套也为此换成棕色皮革——灰色手套正好落在
旧钢色阶里，握住机匣时手就消失了。之后两道收尾工序替这些部件换掉了单纯的色阶：`shine()` 在钢件、聚合物件或
黄铜件的顶面铺一行镜面高光、其下一行次亮、底面之上再压一行暗调，而这些色调是照着该
材质自己的色阶定的，不是照着白色——高光若与色阶顶格一样亮，机匣就只剩一块死白。
`grain()` 在每个木质件上交替画一条亮纹和一条暗槽，因为单一色调的木纹落在色阶的某一端
就会消失。两道工序都只改写仍带着自己材质标识的像素，既不会渗进透明背景，也不会覆盖
`mark()` 已经点出的细节。描边必须先快照一份剪影再写：一边扫描一边拿画布当前内容
做判断，会把整张画布填满描边，每张贴图都变成一块黑斑。

**持枪合成图。** `held()` 先画身体，再把枪盖上去，最后把 `SHOOTER_HANDS` 那一块——
手连同它的描边——重新贴回枪上面。枪必须画在身体之后，才能藏住枪管横过胸口的那道缝，
可那样手也会跟着被盖掉。两个数字决定合成图能不能读：`GUN_LENGTH` 限制枪托往后伸多远，
让它落在射手的肩上，而不是在他背后悬空挂成一块木板；各部件坐标限制在枪轴线上下四行之
内，整支枪于是落在射手的下巴与靴子之间。`HELD_MUZZLE_X` 再把成品剪影钉在引擎的子弹
出膛列上，枪口与子弹因此接在同一条线上。

**中弹帧是独立图片。** 命中提亮用预先调好色的描述符，而不是运行时改色：LVGL 的
改色图片路径每次绘制都得额外申请一块临时绘制缓冲，而这一页的 LVGL 池本来就很小
（`CONFIG_LV_MEM_SIZE_KILOBYTES = 24`）。于是换帧只是逐槽位写过滤里的一次指针比较。
调色往红不往白：尸体本就接近白色，混白会把近黑描边一起提亮、糊进它本该分开的身体，
第一版中弹帧就成了一块死粉红。亮度在 `FLASH_KEEP_BELOW` 之下的像素原样保留，眼窝、
伤口和描边因此仍是黑的，只有受光的部位转红。
射手没有调色帧：同一张上色的身体不可能同时拿着五把枪里当前装备的那一把，所以挨打
的反馈改用常见的无敌闪烁——无敌窗口 200 ms 里每 100 ms 藏一次——再配上引擎本来
就会推的疼号。

**对齐宏。** 像素画布本身不带位置，所以头文件把界面要用的偏移量导出来：
`SG_SPR_HELD_BODY_X`（持枪合成图里身体起始的那一列，图片左沿要往负方向挪，身体才
落在 `SG_PLAYER_X` 上）、`SG_SPR_MUZZLE_FLASH_X`（火光画布内的火球中心列，对准引擎
的子弹出膛列）、`SG_SPR_FX_HALF`（24 × 24 特效画布的一半，用于以锚点居中的特效）、
`SG_SPR_SHOP_ICON_H`（武器格在名字上方留出的图标行高）。

**验证。** 重新生成后要把两张 PNG 都打开看一遍：大图核对每张图与它的绘制框，战场
仿真图核对相对比例，以及枪口与子弹是不是接在同一条线上。脚本会显式失败，而不是输出
被裁掉的美术——某把枪再也塞不进持枪合成图时就直接报错停下。两张预览都不参与编译，
也都不代替上机验证：屏幕是 240 × 320 RGB565 经旋转得到逻辑 320 × 240，颜色和动效
仍要烧录后在设备上看。

## 音乐与音效（music）

可复用的音乐与音效源码放在 `music/`。

- 记录来源、许可、采样率、位深、声道、转换命令与目标路径。
- 与当前 BSP 音频路径匹配时优先采用 16 kHz、16 位单声道 PCM。
- 嵌入音频前评估 Flash 与内部 RAM 成本；长录音应流式或分块。
- 无再分发许可不提交媒体文件。

## 电池参数（battery）

[`battery/wanli-500mah-profile2-xil40x-20261020.txt`](battery/wanli-500mah-profile2-xil40x-20261020.txt)
保存万锂新能源 500 mAh 电芯的 CW2017 参数（profile2、XIL40X、2026-10-20）。
该文件是项目提供的 `喜梨_智能工卡_万锂新能源500mAh_profile2_XIL40X_20261020.txt`
的原样副本，按维护者要求保留用于本次固件更新；原文件没有附带单独的许可说明。

格式为 80 行两位十六进制数字，每行一个字节，按寄存器顺序排列。
BSP 在 `components/bsp/src/bsp_battery.c` 中嵌入这 80 字节，主机检查会验证
源文件及数组内容完全一致。文本文件 SHA-256：
`7ea96eba4634f4495a37c25ffacd54c1deaa0693b162c892d671a2ba68460919`。
解码后 80 字节 SHA-256：
`fa7365671093ef449c5bdcfb4adb279e3d275f888109f50b6b2f21e9b96220d5`。
这是电量计参数，不是充电配置，也不能通用于所有 500 mAh 电芯；详见
[硬件指南](../docs/hardware-design/AI_HARDWARE_DEVELOPMENT_GUIDE.zh_CN.md#9-cw2017-电池计)。
