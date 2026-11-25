// main/shooter_game.h
// 射手游戏引擎:纯 C 逻辑,不含 ESP-IDF/LVGL/浮点,由 tests/test_shooter_game.c
// 在主机上覆盖。坐标系与横屏 UI 1:1 对应(320x240),单位像素。
//
// 玩法:三条车道,小人固定在左侧家门口,只能上/下换车道;手里的枪朝右自动开火,
// 子弹只沿自己那条车道飞,所以"打哪条道"完全靠换道,而不是靠瞄准。僵尸从右边界往家走:
// 撞到小人扣 1 格血然后消失;走进老家则不管剩几格血一次扣光,这一局当场结束。
// 滚筒走的是另一条规则:它比僵尸快,子弹从它身上穿过去(打不坏),蹭到小人扣 2 格血然后
// 自己滚出左边界。它不进老家也不算漏怪,所以滚筒绝不会把一局当场打死 —— 会当场打死一局
// 的只有僵尸进老家这一条。躲法只有换车道,这正是它存在的理由。
// 打死僵尸会随机掉卡片,卡片沿原来那条车道慢慢往左漂,飘到小人身上自动吃到:
//   火力卡 = 20 秒内当前这把枪单发伤害翻倍(出膛那一刻定价,已经飞出去的弹不受影响);
//   回血卡 = 立刻 +1 格血,顶到 SG_HP_MAX 就不再加。
// 回血卡掉得比火力卡少(打死一只掷一次:火力 10% 起、每档 +1,封顶 16%;回血 4% 起、
// 每档 +1,封顶 8%),而且连续打死 10 只必定补一张;被撞一下(僵尸或滚筒都算)连杀归零。
// 血已满时不论随机还是保底,掉出来的都换成火力卡,免得玩家吃到一张什么都不会发生的卡。
// 一关就是一波:第 n 关要清 2+n 只(封顶 SG_WAVE_MAX),清完才升关,升关横幅期间不再刷怪。
// 关卡没有尽头,每 10 关是一个难度档:刷怪间隔 ×0.92、走得更快。血量另走一条更细的阶梯:
// 每 3 关普通僵尸 +1 格血(3 血起步,封顶 9),巨人同阶梯 +2(6 血起步,封顶 18),
// 所以开局两三枪一个、越往后越吃枪。报酬跟着血量一起涨:普通 2~5 元、巨人翻倍 4~10 元,
// 免得后期一只九血僵尸还只值两元。钱当场就能花:
// 最下车道再往下按一格,光标进入底部商店条,上/下浏览、OK 买枪或换枪,买完再往上回车阵;
// 商店打开时战斗不暂停,枪继续开火,所以"边打边买"是有意为之而不是漏洞。
// 长按 OK 暂停整局(计时器一并冻住)。
// 存档有两份,都在游戏结束时自动落盘:
//   断点快照 = 关卡 + 金钱 + 已购武器 + 当前装备 + 本局成绩(击杀、累计金币),
//            主页据此决定显示"继续游戏"还是"新游戏";死亡后"再来一局"按它保留关卡与金币。
//   历史最高 = 关卡、击杀、累计金币三项各自的最大值,只在主页展示。
// 累计金币只加不减,花掉不会让成绩变小,所以它和钱包是两个数。
#pragma once

#include <stdbool.h>
#include <stdint.h>

// ---- 场地几何(横屏 320x240,与 BSP 的 landscape 朝向一致) ----
#define SG_FIELD_W         320
#define SG_FIELD_H         240
#define SG_HUD_H            24   // 顶部:左上金钱、中间关卡、右上血量
#define SG_SHOP_H           60   // 底部:五个武器格(图标 + 名字 + 价格三行)
#define SG_SHOP_TOP     (SG_FIELD_H - SG_SHOP_H)
#define SG_LANE_TOP     (SG_HUD_H + 4)
#define SG_LANE_COUNT        3
#define SG_LANE_H         ((SG_SHOP_TOP - 4 - SG_LANE_TOP) / SG_LANE_COUNT)

// 家在左边界,小人站在家右边一格;僵尸只要蹭到这两条线就算"碰到"。
#define SG_HOUSE_X           4
#define SG_HOUSE_W          28
#define SG_PLAYER_X         40
#define SG_PLAYER_W         20
#define SG_PLAYER_H         28

// ---- 资源池(固定大小,无动态分配) ----
#define SG_POOL_ZOMBIES      6   // 同屏最多几只(含等待出场的名额)
#define SG_SPAWN_CAP         5   // 正常刷怪的同屏上限:再挤就看不出是哪只漏进来的
#define SG_POOL_BULLETS     12
#define SG_POOL_FX           8
#define SG_POOL_HAZARDS      2   // 滚筒同屏上限就是池子本身:两只同时滚过来,三条道只剩一条能站
#define SG_POOL_CARDS        3   // 池子满时这一张干脆不掉,而不是把没吃到的那张挤掉

// ---- 节奏门限 ----
#define SG_DT_MIN_MS         5   // 低于此值当抖动丢掉:小 dt 会让整数位移算成 0
#define SG_DT_MAX_MS        60   // 补帧上限:再大子弹会一步跨过僵尸
#define SG_LEVELUP_MS     1800   // "第 n 关"横幅时长,期间不刷怪也不判定过关
#define SG_HURT_MS        1000   // 挨一下之后的无敌:否则两只同时到家会一秒扣两格
#define SG_BULLET_LIFE_MS 2000   // 子弹兜底寿命:飞出边界之外也不留残弹
#define SG_HAZARD_START_MS 3200  // 开局到第一只滚筒:先让人熟悉僵尸,再往里加躲避项
#define SG_FIRE_MS       20000   // 火力卡持续时间:玩家说的是 20 秒,不分关卡难度
#define SG_STREAK_CARD        10 // 连杀攒到这个数,必定补一张回血卡并清零

// 一波封顶 16 只。2+n 在低关卡就是"越来越长的一波",但第 20 关往后 22 只同屏排队
// 已经不是难而是磨,所以难度后期靠血条、刷怪间隔和速度继续涨,而不是靠波次长度。
#define SG_WAVE_MAX          16

#define SG_HP_MAX             5  // 玩家血量格数,扣光结束:滚筒一下就是 2 格,别把上限当余量看
#define SG_MONEY_MAX       9999  // 四位显示的上限,也保证编码不溢出
#define SG_TIER_LEVELS       10  // 一个难度档几关:每 10 关刷怪更快、走得更急
#define SG_HP_STEP_LEVELS     3  // 血量阶梯:每 3 关 +1 格,前期两三枪一个,之后慢慢变硬
#define SG_LEVEL_CEIL       255  // uint8_t 关卡的硬顶,防回绕成第 1 关

// ---- 存档字节长度(定长,NVS 键名归应用层) ----
#define SG_SNAP_BYTES        12  // 断点快照:版本+关卡+金钱+武器+成绩+校验,留 1 字节余量
#define SG_BEST_BYTES         8  // 历史最高:版本+三项成绩+校验
#define SG_KILLS_MAX       9999u // 击杀显示四位,和金钱一样封顶,免得编码溢出
#define SG_EARNED_MAX      9999u // 本局累计金币同样按四位显示

// 坐标用 1/16 像素定点:慢速僵尸(14 px/s)按整数步进会一帧都不动,定点数才不抖。
#define SG_POS_SHIFT          4
#define SG_POS_TO_PX(v)     ((int16_t)((v) >> SG_POS_SHIFT))
#define SG_PX_TO_POS(px)    ((int32_t)(px) << SG_POS_SHIFT)

typedef enum {
    SG_PHASE_PLAY = 0,   // 正常游玩(含升关横幅期间)
    SG_PHASE_OVER,       // 这一局结束,等应用层结算与存档
} sg_phase_t;

// 结束原因,结算页要用两套文案,所以由引擎判定而不是 UI 猜。
typedef enum {
    SG_OVER_NONE = 0,
    SG_OVER_HP,          // 撞小人扣血扣光
    SG_OVER_HOME,        // 僵尸进了老家:一次扣光,当场结束
} sg_over_cause_t;

typedef enum {
    SG_FOCUS_FIELD = 0,  // 上/下 = 换车道
    SG_FOCUS_SHOP,       // 上/下 = 浏览商店条,OK = 买或换
} sg_focus_t;

typedef enum {
    SG_WPN_PISTOL = 0,   // 手枪:开局就有,1 点伤害
    SG_WPN_RIFLE,        // 步枪:50 元,2 点伤害
    SG_WPN_AK47,         // AK-47:100 元,4 点伤害
    SG_WPN_MG,           // 机枪:200 元,5 点伤害
    SG_WPN_GATLING,      // 加特林:300 元,10 点伤害
    SG_WPN_COUNT
} sg_weapon_t;

typedef struct {
    const char *name;      // 商店条与 HUD 显示的中文武器名
    uint16_t price;        // 售价,0 表示开局就有
    uint8_t damage;        // 单发伤害
    uint16_t interval_ms;  // 自动开火间隔
    uint16_t bullet_speed; // 子弹飞行速度 px/s
} sg_weapon_info_t;

typedef enum {
    SG_Z_NORMAL = 0,   // 普通僵尸:3 血起步,每 3 关 +1 格,封顶 9
    SG_Z_GIANT,        // 巨人僵尸:血是普通的双倍、走得慢,第 5 关起登场
    SG_Z_TYPE_COUNT
} sg_zombie_type_t;

typedef struct {
    const char *name;
    uint8_t base_hp;       // 起步血量,也就是第一阶(第 1~3 关)那一档
    uint8_t hp_step;       // 每 SG_HP_STEP_LEVELS 关加几格血
    uint8_t hp_cap;        // 血量涨到这就停
    uint8_t base_reward;   // 起步报酬
    uint8_t reward_cap;    // 报酬涨到这就停
    int16_t base_speed;    // px/s,之后每档 +3
    uint8_t w, h;          // 碰撞盒
    uint8_t first_level;   // 从第几关起会出现
} sg_zombie_info_t;

typedef enum {
    SG_HZ_BARREL = 0,   // 滚筒:打不坏、比僵尸快,蹭到小人扣 2 格血
    SG_HZ_TYPE_COUNT
} sg_hazard_type_t;

typedef struct {
    uint8_t damage;          // 撞上小人扣几格血:这是"至少伤两滴"的那一个 2
    int16_t base_speed;      // px/s,之后每档 +4
    uint8_t w, h;            // 碰撞盒
} sg_hazard_info_t;

// 滚筒和卡片两张表都故意不带 name:滚、筒、力这三个字的字形不在
// assets/fonts/shooter_font_symbols.txt 那套子集里,哪天 UI 把 name 直接画出来,
// 屏上就是一排空白方块,而编译和主机测试都不会报。认它们靠贴图 + 飘字里的"攻""血"。
typedef enum {
    SG_CARD_FIRE = 0,   // 火力卡:SG_FIRE_MS 内单发伤害翻倍
    SG_CARD_HEAL,       // 回血卡:+1 格血,顶到 SG_HP_MAX 不再加
    SG_CARD_TYPE_COUNT
} sg_card_type_t;

typedef struct {
    int16_t speed;      // px/s,卡片往左漂的速度(比僵尸慢,够人换道去接)
    uint8_t w, h;       // 碰撞盒
} sg_card_info_t;

// 引擎产生的表现事件,由 UI 消费。UI 不自己判定,免得两边算出两套命中。
typedef enum {
    SG_FX_MUZZLE = 0,  // 枪口火闪
    SG_FX_HIT,         // 子弹命中僵尸
    SG_FX_DEATH,       // 僵尸被打死(带车道与 x,UI 好飘 +2/+5)
    SG_FX_LEAK,        // 僵尸走进老家:这一局当场结束
    SG_FX_HURT,        // 撞到小人:僵尸扣 1 格、滚筒扣 2 格,并消掉来犯的那一个
    SG_FX_LEVELUP,     // 一波清完,升关
    SG_FX_BUY,         // 买枪成功(同时换装)
    SG_FX_EQUIP,       // 换装已拥有的枪
    SG_FX_DENY,        // 钱不够,商店条拒绝
    SG_FX_CARD_FIRE,   // 吃到火力卡:接下来 SG_FIRE_MS 内单发伤害翻倍
    SG_FX_CARD_HEAL,   // 吃到回血卡:+1 格血(满血时什么都不会加)
    SG_FX_KIND_COUNT
} sg_fx_kind_t;

typedef struct {
    int16_t x, y;          // px,表现位置(车道中心)
    uint16_t ttl_ms;
    uint16_t life_ms;
    uint8_t money;         // DEATH 事件飘字用:这一只值几元
    sg_fx_kind_t kind;
    bool alive;
} sg_fx_t;

typedef struct {
    int32_t x;                 // 1/16 px,子弹左沿
    uint8_t lane;              // 出膛时所在车道:中途换道不该把已经飞出去的子弹拐走
    int16_t speed;             // px/s,出膛时按当时那把枪定,换枪不影响已飞的弹
    uint16_t life_ms;          // 兜底寿命,防边界外残弹
    uint8_t damage;
    bool alive;
} sg_bullet_t;

typedef struct {
    int32_t x;                 // 1/16 px,僵尸左沿
    uint8_t lane;
    int16_t hp;                // 出场那一刻的满血,由下面的阶梯算出来
    int16_t speed;             // px/s,已含难度档加成
    uint16_t flash_ms;         // 命中高亮
    bool alive;
    sg_zombie_type_t type;
} sg_zombie_t;

typedef struct {
    int32_t x;                 // 1/16 px,滚筒左沿
    uint8_t lane;
    int16_t speed;             // px/s,已含难度档加成
    bool alive;
    sg_hazard_type_t type;
} sg_hazard_t;

typedef struct {
    int32_t x;                 // 1/16 px,卡片左沿
    uint8_t lane;
    bool alive;
    sg_card_type_t type;
} sg_card_t;

// 断点快照:应用层负责读写 NVS,引擎只管编解码与校验,所以纯逻辑可主机测。
// kills/earned 跟着一起存,是为了"结束后自动保存分数",重开这一局时成绩也不丢。
typedef struct {
    bool valid;            // 有没有一份可用的存档(主页据此显示"继续游戏")
    uint8_t level;
    uint16_t money;
    uint8_t owned_mask;    // bit i = 第 i 把枪已拥有
    uint8_t equipped;      // sg_weapon_t
    uint16_t kills;        // 本局击杀
    uint16_t earned;       // 本局累计获得的金币
} sg_snapshot_t;

// 历史最高成绩:三项各取最大,不做加权,所以"新纪录"就是其中任意一项被刷新。
typedef struct {
    bool valid;
    uint8_t level;
    uint16_t kills;
    uint16_t earned;
} sg_best_t;

typedef struct {
    sg_phase_t phase;
    sg_focus_t focus;
    bool paused;
    bool save_dirty;           // 该写盘了:升关、买枪、结束都置位,由应用层消费后清零
    uint8_t level;
    uint16_t money;
    uint8_t hp;
    uint8_t owned_mask;
    sg_weapon_t equipped;      // 手上这把
    sg_weapon_t shop_cursor;   // 商店条里亮着的那一格
    uint16_t kills;            // 本局总击杀,结算页显示用
    uint16_t money_earned;     // 本局累计"赚到"的金币:花掉不减少,和钱包是两个数
    sg_over_cause_t over_cause;// 为什么结束:血扣光 / 老家被破(结算页文案分两套)

    int16_t lane;              // 小人所在车道
    uint16_t reload_ms;        // 下一次开火冷却
    uint16_t spawn_ms;         // 下一只僵尸倒计时
    uint16_t hazard_ms;        // 下一只滚筒倒计时
    uint16_t levelup_ms;       // 升关横幅剩余时间
    uint16_t invuln_ms;        // 挨打后的无敌
    uint16_t fire_ms;          // 火力卡剩余时间:>0 时开火按双倍伤害定价
    uint8_t streak;            // 连续打死几只:挨一下就归零,攒到 SG_STREAK_CARD 必掉回血卡
    uint16_t wave_total;       // 这一波要放几只
    uint16_t wave_spawned;     // 已经放出来几只
    uint16_t wave_killed;      // 本波打死几只(HUD 计数)。过关条件是"放完且场上空",
                               // 所以漏进家的那只照样消耗出场名额,不会再刷一只补上。
                               // 滚筒和卡片都不算"场上"的对象:它们既不占出场名额,
                               // 也不会因为还飘在屏上就把过关卡住。

    uint32_t rng;
    sg_zombie_t zombies[SG_POOL_ZOMBIES];
    sg_hazard_t hazards[SG_POOL_HAZARDS];
    sg_card_t cards[SG_POOL_CARDS];
    sg_bullet_t bullets[SG_POOL_BULLETS];
    sg_fx_t fx[SG_POOL_FX];
} sg_game_t;

// ---- 参数表:UI 与主机测试共用同一份数值,不在两边各抄一遍 ----
const sg_weapon_info_t *sg_weapon_info(sg_weapon_t weapon);
const sg_zombie_info_t *sg_zombie_info(sg_zombie_type_t type);
const sg_hazard_info_t *sg_hazard_info(sg_hazard_type_t type);
const sg_card_info_t *sg_card_info(sg_card_type_t type);

// ---- 难度与波次 ----
uint8_t sg_tier_of(uint8_t level);              // 0 起,每 10 关 +1:刷怪间隔与速度用它
uint8_t sg_hp_step_of(uint8_t level);           // 0 起,每 SG_HP_STEP_LEVELS 关 +1:血量阶梯用它
int16_t sg_zombie_hp(sg_zombie_type_t type, uint8_t level);     // 3~9 / 6~18
uint8_t sg_zombie_reward(sg_zombie_type_t type, uint8_t level); // 2~5 / 4~10 元
int16_t sg_zombie_speed(sg_zombie_type_t type, uint8_t level);
uint16_t sg_spawn_interval_ms(uint8_t level);
uint16_t sg_wave_total(uint8_t level);
uint8_t sg_giant_chance_pct(uint8_t level);     // 第 5 关起每次刷怪掷一次

// ---- 滚筒与卡片:开几关起有、多久来一只、掉几张 ----
int16_t sg_hazard_speed(sg_hazard_type_t type, uint8_t level);
uint16_t sg_hazard_interval_ms(uint8_t level);  // 滚筒间隔,同样每档 ×0.92
uint8_t sg_fire_card_pct(uint8_t level);        // 打死一只后掷一次:火力卡概率
uint8_t sg_heal_card_pct(uint8_t level);        // 同一次掷骰:回血卡概率,必须比火力卡低

// ---- 生命周期 ----
// snapshot 为 NULL 或 valid=false 时从第 1 关、0 元、只有手枪开局。
void sg_init(sg_game_t *game, uint32_t seed, const sg_snapshot_t *snapshot);
// 主页"新游戏":无视存档,回到第 1 关、金币清零、只留手枪开局。
void sg_new_game(sg_game_t *game);
// 结算页"再来一局":关卡、金币、已购武器全部保留,只重打这一关
// (血回到满、本局击杀与累计金币清零)。这就是"下一局可以继续用金币"的入口。
void sg_retry_run(sg_game_t *game);

// 按键事件。上/下按 focus 分派到车道或商店光标。
// 返回 false 表示这个事件在当前状态下没有产生任何状态变化(UI 可以不给反馈)。
bool sg_press_up(sg_game_t *game);
bool sg_press_down(sg_game_t *game);
// 只在商店条里有意义:买得起就买并当场换装,已拥有就换装,钱不够给一次 DENY。
// 车阵里 OK 什么都不做——三键下"误触买枪"比少一个快捷操作贵得多。
bool sg_press_ok(sg_game_t *game);
// 长按 OK:暂停/继续。GAME OVER 之后停不了(那已经不算一局)。
bool sg_toggle_pause(sg_game_t *game);

void sg_step(sg_game_t *game, uint16_t dt_ms);

// ---- 查询与坐标(引擎与 UI 从同一处取值,避免两套判定) ----
int16_t sg_lane_y(uint8_t lane);           // 该车道中心 y(px)
int16_t sg_shop_cell_x(sg_weapon_t weapon); // 商店条该格中心 x(px),UI 高亮与引擎反馈同一坐标
int16_t sg_player_y(const sg_game_t *game);
bool sg_zombie_hits_player(const sg_zombie_t *zombie, const sg_game_t *game);
bool sg_hazard_hits_player(const sg_hazard_t *hazard, const sg_game_t *game);
bool sg_card_hits_player(const sg_card_t *card, const sg_game_t *game);
int sg_alive_count(const sg_game_t *game);
bool sg_is_paused(const sg_game_t *game);
// 这一格商店能不能买:已拥有返回 2,买得起返回 1,钱不够返回 0。
uint8_t sg_shop_cell_state(const sg_game_t *game, sg_weapon_t weapon);

// ---- 断点编解码(键名与写入时机归应用层,这里只管字节) ----
void sg_snapshot_from_game(const sg_game_t *game, sg_snapshot_t *out);
// 把快照编码成定长字节,返回长度;失败返回 0。
uint8_t sg_snapshot_encode(const sg_snapshot_t *snap, uint8_t out[SG_SNAP_BYTES]);
// 解码并校验版本与取值范围;不合法时 *snap 置 valid=false 并返回 false。
// 旧版(v1,7 字节)断点也接受:成绩两项按 0 起,关卡/金币/武器原样搬过来,
// 这样升级固件不会把玩家已有的进度判成"没有存档"。
bool sg_snapshot_decode(const uint8_t *in, uint8_t len, sg_snapshot_t *snap);

// ---- 历史最高成绩 ----
// 三项各自取最大;只要有任何一项被刷新就返回 true(结算页据此标"新纪录")。
// best->valid 为 false 时,任何一次结算都算新纪录,并把三项直接写成本局成绩。
bool sg_best_merge(sg_best_t *best, uint8_t level, uint16_t kills, uint16_t earned);
uint8_t sg_best_encode(const sg_best_t *best, uint8_t out[SG_BEST_BYTES]);
bool sg_best_decode(const uint8_t *in, uint8_t len, sg_best_t *best);
