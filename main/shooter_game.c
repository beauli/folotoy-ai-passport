// main/shooter_game.c
// 射手游戏引擎实现。全部整数运算,不依赖 ESP-IDF/LVGL,由主机测试直接链接本文件。
#include "shooter_game.h"

#include <string.h>

// v2 起断点里多了本局成绩(击杀 + 累计金币)。v1 的 7 字节仍然认,见 sg_snapshot_decode。
#define SNAPSHOT_VERSION     2u
#define SNAPSHOT_VERSION_LEGACY 1u   // 只读兼容:7 字节、没有成绩的那一版
#define BEST_VERSION         1u

static const sg_weapon_info_t WEAPONS[SG_WPN_COUNT] = {
    // 名称        售价  伤害 开火间隔 弹速
    { "手枪",    0,   1,   900, 260 },
    { "步枪",   50,   2,   700, 300 },
    { "AK-47", 100,   4,   520, 340 },
    { "机枪",  200,   5,   360, 380 },
    { "加特林", 300,  10,   200, 420 },
};

static const sg_zombie_info_t ZOMBIES[SG_Z_TYPE_COUNT] = {
    // 名称      起步血 每阶+ 血顶 起步元 钱顶 基础速 宽 高   登场关
    { "僵尸",    3,   1,  9,  2,  5,  22, 18, 30, 1 },
    { "巨人僵尸", 6,   2, 18,  4, 10,  14, 26, 36, 5 },
};

static const sg_hazard_info_t HAZARDS[SG_HZ_TYPE_COUNT] = {
    // 撞一下扣几格 基础速 宽 高
    {      2,        46, 20, 20 },
};

static const sg_card_info_t CARDS[SG_CARD_TYPE_COUNT] = {
    // 漂移速 宽 高
    {   20,  14, 18 },     // 火力卡
    {   20,  14, 18 },     // 回血卡
};

const sg_weapon_info_t *sg_weapon_info(sg_weapon_t weapon)
{
    if ((unsigned)weapon >= SG_WPN_COUNT) return NULL;
    return &WEAPONS[weapon];
}

const sg_zombie_info_t *sg_zombie_info(sg_zombie_type_t type)
{
    if ((unsigned)type >= SG_Z_TYPE_COUNT) return NULL;
    return &ZOMBIES[type];
}

const sg_hazard_info_t *sg_hazard_info(sg_hazard_type_t type)
{
    if ((unsigned)type >= SG_HZ_TYPE_COUNT) return NULL;
    return &HAZARDS[type];
}

const sg_card_info_t *sg_card_info(sg_card_type_t type)
{
    if ((unsigned)type >= SG_CARD_TYPE_COUNT) return NULL;
    return &CARDS[type];
}

uint8_t sg_tier_of(uint8_t level)
{
    if (level < 1) level = 1;
    return (uint8_t)((level - 1) / SG_TIER_LEVELS);
}

uint8_t sg_hp_step_of(uint8_t level)
{
    if (level < 1) level = 1;
    return (uint8_t)((level - 1) / SG_HP_STEP_LEVELS);
}

int16_t sg_zombie_hp(sg_zombie_type_t type, uint8_t level)
{
    const sg_zombie_info_t *info = sg_zombie_info(type);
    if (!info) return 0;
    const uint32_t hp = info->base_hp + (uint32_t)info->hp_step * sg_hp_step_of(level);
    return (int16_t)(hp > info->hp_cap ? info->hp_cap : hp);
}

uint8_t sg_zombie_reward(sg_zombie_type_t type, uint8_t level)
{
    const sg_zombie_info_t *info = sg_zombie_info(type);
    if (!info) return 0;
    // 多两格血多付一元:普通 2→5、巨人 4→10,和血量同一根阶梯,不会出现越打越亏。
    const uint32_t extra = (uint32_t)sg_zombie_hp(type, level) - info->base_hp;
    const uint32_t reward = info->base_reward + extra / 2u;
    return (uint8_t)(reward > info->reward_cap ? info->reward_cap : reward);
}

int16_t sg_zombie_speed(sg_zombie_type_t type, uint8_t level)
{
    const sg_zombie_info_t *info = sg_zombie_info(type);
    if (!info) return 0;
    const uint8_t tier = sg_tier_of(level);
    // 每档 +3 px/s,但普通僵尸封顶 60:再快就是一格一步跨到家门口,不是难是没法读。
    int32_t speed = info->base_speed + (type == SG_Z_GIANT ? 2 : 3) * tier;
    const int32_t cap = (type == SG_Z_GIANT) ? 40 : 60;
    if (speed > cap) speed = cap;
    return (int16_t)speed;
}

uint16_t sg_spawn_interval_ms(uint8_t level)
{
    uint32_t interval = 1600;
    const uint8_t tier = sg_tier_of(level);
    // 每档 ×0.92:第 5 档约 1085ms,第 10 档约 690ms,所以下面 700 的地板在很后期才生效。
    for (uint8_t i = 0; i < tier; i++) interval = interval * 92u / 100u;
    if (interval < 700) interval = 700;
    return (uint16_t)interval;
}

uint16_t sg_wave_total(uint8_t level)
{
    uint32_t total = 2u + level;
    if (total > SG_WAVE_MAX) total = SG_WAVE_MAX;
    return (uint16_t)total;
}

uint8_t sg_giant_chance_pct(uint8_t level)
{
    if (level < ZOMBIES[SG_Z_GIANT].first_level) return 0;
    uint32_t pct = 10u + (uint32_t)(level - ZOMBIES[SG_Z_GIANT].first_level) * 2u;
    if (pct > 40u) pct = 40u;
    return (uint8_t)pct;
}

int16_t sg_hazard_speed(sg_hazard_type_t type, uint8_t level)
{
    const sg_hazard_info_t *info = sg_hazard_info(type);
    if (!info) return 0;
    // 滚筒永远比僵尸快,否则"要躲的东西"会变成背景。每档 +4 px/s,但封顶 70:
    // 再快就是一帧跨半条道,玩家在 30fps 下来不及看清它在哪条道上。
    int32_t speed = info->base_speed + 4 * (int32_t)sg_tier_of(level);
    if (speed > 70) speed = 70;
    return (int16_t)speed;
}

uint16_t sg_hazard_interval_ms(uint8_t level)
{
    uint32_t interval = 5200;
    const uint8_t tier = sg_tier_of(level);
    // 和刷怪同一根 ×0.92 的曲线,但地板抬到 2400:滚筒是"额外要看的一路",
    // 密到一个接一个贴脸滚过来就不是躲而是必中了。
    for (uint8_t i = 0; i < tier; i++) interval = interval * 92u / 100u;
    if (interval < 2400) interval = 2400;
    return (uint16_t)interval;
}

uint8_t sg_fire_card_pct(uint8_t level)
{
    uint32_t pct = 10u + (uint32_t)sg_tier_of(level);
    if (pct > 16u) pct = 16u;
    return (uint8_t)pct;
}

uint8_t sg_heal_card_pct(uint8_t level)
{
    // 用户规则:回血卡比火力卡更稀。两条曲线在任何一个档位都不会交叉,
    // 所以"血更缺、回血却更难捡"这句设计意图不会随着关卡涨没掉。
    uint32_t pct = 4u + (uint32_t)sg_tier_of(level);
    if (pct > 8u) pct = 8u;
    return (uint8_t)pct;
}

int16_t sg_lane_y(uint8_t lane)
{
    if (lane >= SG_LANE_COUNT) lane = SG_LANE_COUNT - 1;
    return (int16_t)(SG_LANE_TOP + lane * SG_LANE_H + SG_LANE_H / 2);
}

int16_t sg_shop_cell_x(sg_weapon_t weapon)
{
    if ((unsigned)weapon >= SG_WPN_COUNT) weapon = SG_WPN_PISTOL;
    const int16_t cell = SG_FIELD_W / SG_WPN_COUNT;   // 320/5 = 64,五格正好铺满
    return (int16_t)(weapon * cell + cell / 2);
}

int16_t sg_player_y(const sg_game_t *game)
{
    return sg_lane_y((uint8_t)game->lane);
}

int sg_alive_count(const sg_game_t *game)
{
    int n = 0;
    for (int i = 0; i < SG_POOL_ZOMBIES; i++) {
        if (game->zombies[i].alive) n++;
    }
    return n;
}

bool sg_is_paused(const sg_game_t *game)
{
    return game->paused;
}

uint8_t sg_shop_cell_state(const sg_game_t *game, sg_weapon_t weapon)
{
    const sg_weapon_info_t *info = sg_weapon_info(weapon);
    if (!info) return 0;
    if (game->owned_mask & (1u << (unsigned)weapon)) return 2;
    return (game->money >= info->price) ? 1u : 0u;
}

// xorshift32:没有浮点也没有 rand(),种子相同则同一局可复现,主机测试靠它钉住刷怪。
static uint32_t rng_next(sg_game_t *game)
{
    uint32_t x = game->rng;
    if (x == 0) x = 0x9E3779B9u;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    game->rng = x;
    return x;
}

static void fx_push(sg_game_t *game, sg_fx_kind_t kind, int16_t x, int16_t y,
                    uint16_t ttl_ms, uint8_t money)
{
    // 池子满时挤掉最旧的一个:特效只是表现,宁可少画一个也不能因为池子满而丢判定。
    sg_fx_t *slot = NULL;
    for (int i = 0; i < SG_POOL_FX; i++) {
        if (!game->fx[i].alive) { slot = &game->fx[i]; break; }
    }
    if (!slot) {
        slot = &game->fx[0];
        for (int i = 1; i < SG_POOL_FX; i++) {
            if (game->fx[i].ttl_ms < slot->ttl_ms) slot = &game->fx[i];
        }
    }
    slot->x = x;
    slot->y = y;
    slot->ttl_ms = ttl_ms;
    slot->life_ms = ttl_ms;
    slot->money = money;
    slot->kind = kind;
    slot->alive = true;
}

static sg_zombie_t *zombie_slot(sg_game_t *game)
{
    for (int i = 0; i < SG_POOL_ZOMBIES; i++) {
        if (!game->zombies[i].alive) return &game->zombies[i];
    }
    return NULL;
}

static sg_bullet_t *bullet_slot(sg_game_t *game)
{
    for (int i = 0; i < SG_POOL_BULLETS; i++) {
        if (!game->bullets[i].alive) return &game->bullets[i];
    }
    return NULL;
}

static sg_hazard_t *hazard_slot(sg_game_t *game)
{
    for (int i = 0; i < SG_POOL_HAZARDS; i++) {
        if (!game->hazards[i].alive) return &game->hazards[i];
    }
    return NULL;
}

static sg_card_t *card_slot(sg_game_t *game)
{
    for (int i = 0; i < SG_POOL_CARDS; i++) {
        if (!game->cards[i].alive) return &game->cards[i];
    }
    return NULL;
}

static void start_wave(sg_game_t *game)
{
    game->wave_total = sg_wave_total(game->level);
    game->wave_spawned = 0;
    game->wave_killed = 0;
    game->spawn_ms = 600;   // 开局给半秒反应,别一上来就贴脸
}

static void reset_run(sg_game_t *game)
{
    memset(game->zombies, 0, sizeof(game->zombies));
    memset(game->hazards, 0, sizeof(game->hazards));
    memset(game->cards, 0, sizeof(game->cards));
    memset(game->bullets, 0, sizeof(game->bullets));
    memset(game->fx, 0, sizeof(game->fx));
    game->phase = SG_PHASE_PLAY;
    game->focus = SG_FOCUS_FIELD;
    game->paused = false;
    game->save_dirty = false;
    game->hp = SG_HP_MAX;
    game->lane = 1;
    game->kills = 0;
    game->money_earned = 0;
    game->over_cause = SG_OVER_NONE;
    game->reload_ms = WEAPONS[game->equipped].interval_ms;
    game->levelup_ms = 0;
    game->invuln_ms = 0;
    game->fire_ms = 0;
    game->streak = 0;
    game->hazard_ms = SG_HAZARD_START_MS;   // 滚筒按"局"计时,不跟着波次重来
    start_wave(game);
}

void sg_init(sg_game_t *game, uint32_t seed, const sg_snapshot_t *snapshot)
{
    memset(game, 0, sizeof(*game));
    game->rng = seed;
    game->level = 1;
    game->money = 0;
    game->owned_mask = 1u << SG_WPN_PISTOL;
    game->equipped = SG_WPN_PISTOL;
    game->shop_cursor = SG_WPN_PISTOL;

    if (snapshot && snapshot->valid) {
        // 只接受自洽的快照:没拥有的枪不能是装备中的那把,否则 HUD 会显示一把买不到的枪。
        // level 是 uint8_t,上界 255 由类型本身保证,只需排除 0。
        if (snapshot->level >= 1) {
            game->level = snapshot->level;
        }
        game->money = (snapshot->money > SG_MONEY_MAX) ? SG_MONEY_MAX : snapshot->money;
        game->owned_mask = (uint8_t)(snapshot->owned_mask & ((1u << SG_WPN_COUNT) - 1u));
        if (!(game->owned_mask & (1u << SG_WPN_PISTOL))) {
            game->owned_mask |= 1u << SG_WPN_PISTOL;   // 手枪永远拥有,是开局那把
        }
        if ((unsigned)snapshot->equipped < SG_WPN_COUNT &&
            (game->owned_mask & (1u << snapshot->equipped))) {
            game->equipped = (sg_weapon_t)snapshot->equipped;
        } else {
            game->equipped = SG_WPN_PISTOL;
        }
        game->shop_cursor = game->equipped;
    }
    reset_run(game);
    if (snapshot && snapshot->valid) {
        // 成绩要在 reset_run 之后续上:reset_run 会把击杀与累计金币清零开新局,
        // 而"继续游戏"是接着那一局打,已经攒下的成绩不该被它抹掉。
        game->kills = (snapshot->kills > SG_KILLS_MAX)
                    ? SG_KILLS_MAX : snapshot->kills;
        game->money_earned = (snapshot->earned > SG_EARNED_MAX)
                           ? SG_EARNED_MAX : snapshot->earned;
    }
}

void sg_new_game(sg_game_t *game)
{
    game->level = 1;
    game->money = 0;
    game->owned_mask = 1u << SG_WPN_PISTOL;
    game->equipped = SG_WPN_PISTOL;
    game->shop_cursor = SG_WPN_PISTOL;
    reset_run(game);
}

void sg_retry_run(sg_game_t *game)
{
    // "再来一局"走这里,不走 sg_new_game:关卡、金币、已购武器一把不留地全部保留,
    // reset_run 只清场上状态、血、本局成绩。这就是"下一局可以继续用金币"的实现。
    game->shop_cursor = game->equipped;
    reset_run(game);
}

bool sg_press_up(sg_game_t *game)
{
    if (game->phase != SG_PHASE_PLAY) return false;
    if (game->focus == SG_FOCUS_SHOP) {
        if (game->shop_cursor == SG_WPN_PISTOL) {
            game->focus = SG_FOCUS_FIELD;   // 光标已在第一格,再往上就是回车阵
            return true;
        }
        game->shop_cursor = (sg_weapon_t)(game->shop_cursor - 1);
        return true;
    }
    if (game->lane > 0) { game->lane--; return true; }
    return false;
}

bool sg_press_down(sg_game_t *game)
{
    if (game->phase != SG_PHASE_PLAY) return false;
    if (game->focus == SG_FOCUS_SHOP) {
        if ((unsigned)game->shop_cursor + 1u < SG_WPN_COUNT) {
            game->shop_cursor = (sg_weapon_t)(game->shop_cursor + 1);
            return true;
        }
        return false;   // 最后一格:再往下不出界,退出商店统一走"往上回到第一格"
    }
    if (game->lane < SG_LANE_COUNT - 1) { game->lane++; return true; }
    // 已经在最下车道还往下按:光标落到商店条,并且停在手上这把枪,省一次找格子的操作。
    game->focus = SG_FOCUS_SHOP;
    game->shop_cursor = game->equipped;
    return true;
}

bool sg_press_ok(sg_game_t *game)
{
    if (game->phase != SG_PHASE_PLAY || game->focus != SG_FOCUS_SHOP) return false;

    const sg_weapon_t weapon = game->shop_cursor;
    const sg_weapon_info_t *info = sg_weapon_info(weapon);
    if (!info) return false;

    const int16_t x = sg_shop_cell_x(weapon);
    const int16_t y = (int16_t)(SG_SHOP_TOP + SG_SHOP_H / 2);

    if (game->owned_mask & (1u << (unsigned)weapon)) {
        if (game->equipped == weapon) return false;   // 手上就是这把,不重复给反馈
        game->equipped = weapon;
        game->reload_ms = info->interval_ms;          // 换枪立刻按新枪的节奏重新上膛
        fx_push(game, SG_FX_EQUIP, x, y, 260, 0);
        return true;
    }
    if (game->money < info->price) {
        fx_push(game, SG_FX_DENY, x, y, 320, 0);
        return true;
    }
    game->money = (uint16_t)(game->money - info->price);
    game->owned_mask |= (uint8_t)(1u << (unsigned)weapon);
    game->equipped = weapon;
    game->reload_ms = info->interval_ms;
    game->save_dirty = true;   // 花钱买到的东西必须落盘,否则重启就白买
    fx_push(game, SG_FX_BUY, x, y, 320, 0);
    return true;
}

bool sg_toggle_pause(sg_game_t *game)
{
    if (game->phase != SG_PHASE_PLAY) return false;
    game->paused = !game->paused;
    return true;
}

static void fire(sg_game_t *game)
{
    const sg_weapon_info_t *info = sg_weapon_info(game->equipped);
    if (!info) return;
    sg_bullet_t *b = bullet_slot(game);
    if (!b) return;   // 加特林 200ms 一发、弹池 12 格,飞满 1.2 秒才会挤不进,正常打不到
    b->x = SG_PX_TO_POS(SG_PLAYER_X + SG_PLAYER_W);
    b->lane = (uint8_t)game->lane;
    b->speed = (int16_t)info->bullet_speed;
    // 火力卡是"双倍",不是"某一枪威力更大",所以按整把枪翻倍算:加特林 10→20 仍在 uint8_t 里。
    // 定价只发生在出膛这一刻,已经飞出去的弹保持它出膛时的伤害,卡片到点也不会把半路的子弹改强。
    b->damage = (uint8_t)(game->fire_ms > 0 ? info->damage * 2u : info->damage);
    b->life_ms = SG_BULLET_LIFE_MS;
    b->alive = true;
    game->reload_ms = info->interval_ms;
    fx_push(game, SG_FX_MUZZLE, SG_PLAYER_X + SG_PLAYER_W, sg_lane_y((uint8_t)game->lane),
            90, 0);
}

static void spawn_zombie(sg_game_t *game)
{
    sg_zombie_t *z = zombie_slot(game);
    if (!z) return;

    const uint8_t chance = sg_giant_chance_pct(game->level);
    sg_zombie_type_t type = SG_Z_NORMAL;
    if (chance > 0 && (uint8_t)(rng_next(game) % 100u) < chance) type = SG_Z_GIANT;

    z->x = SG_PX_TO_POS(SG_FIELD_W);
    z->lane = (uint8_t)(rng_next(game) % SG_LANE_COUNT);
    z->hp = sg_zombie_hp(type, game->level);
    z->speed = sg_zombie_speed(type, game->level);
    z->flash_ms = 0;
    z->type = type;
    z->alive = true;
    game->wave_spawned++;
}

static void spawn_hazard(sg_game_t *game)
{
    sg_hazard_t *h = hazard_slot(game);
    if (!h) return;   // 池子满(两只已在屏上)就跳过这一拍,下一轮再掷,不硬挤

    h->x = SG_PX_TO_POS(SG_FIELD_W);
    h->lane = (uint8_t)(rng_next(game) % SG_LANE_COUNT);
    h->speed = sg_hazard_speed(SG_HZ_BARREL, game->level);
    h->type = SG_HZ_BARREL;
    h->alive = true;
}

// 卡片掉在被打死的那只僵尸身上:同一车道、同一个 x,玩家要么在这条道上接住,要么换过去。
static void spawn_card(sg_game_t *game, sg_card_type_t type, int16_t x, uint8_t lane)
{
    sg_card_t *c = card_slot(game);
    if (!c) return;   // 池子满就干脆不掉,而不是把玩家还没接到的那一张挤走

    c->x = SG_PX_TO_POS(x);
    c->lane = lane;
    c->type = type;
    c->alive = true;
}

// 满血时回血卡等于一张什么都不会发生的空卡,所以换成火力卡:吃到的每一张都得有事发生。
static sg_card_type_t heal_or_fire(sg_game_t *game, sg_card_type_t type)
{
    if (type == SG_CARD_HEAL && game->hp >= SG_HP_MAX) return SG_CARD_FIRE;
    return type;
}

static void roll_card_drop(sg_game_t *game, int16_t x, uint8_t lane)
{
    const uint8_t heal = sg_heal_card_pct(game->level);
    const uint8_t fire = sg_fire_card_pct(game->level);
    const uint8_t roll = (uint8_t)(rng_next(game) % 100u);
    if (roll < heal) {
        spawn_card(game, heal_or_fire(game, SG_CARD_HEAL), x, lane);
    } else if (roll < (uint8_t)(heal + fire)) {
        spawn_card(game, SG_CARD_FIRE, x, lane);
    }
}

static void apply_card(sg_game_t *game, sg_card_type_t type, int16_t x, uint8_t lane)
{
    if (type == SG_CARD_FIRE) {
        // 重复吃到只把 20 秒重新计满,不叠成四倍:双倍是这一张卡的上限。
        game->fire_ms = SG_FIRE_MS;
        fx_push(game, SG_FX_CARD_FIRE, x, sg_lane_y(lane), 420, 0);
        return;
    }
    if (game->hp < SG_HP_MAX) game->hp++;   // 不许过量治疗,血格不会涨过上限
    fx_push(game, SG_FX_CARD_HEAL, x, sg_lane_y(lane), 420, 0);
}

static void hurt_player(sg_game_t *game, sg_fx_kind_t kind, int16_t x, uint8_t damage)
{
    // 连杀链在"被蹭到"那一刻就断,无敌期也算断:否则玩家能靠 1 秒无敌把两只滚筒
    // 和一只僵尸全白嫖掉,那条 10 只保底就变成"看谁卡得准"而不是"看谁躲得稳"。
    game->streak = 0;
    if (game->invuln_ms > 0) return;   // 无敌期间再撞不叠加,但来犯的那个照样消失
    game->hp = (game->hp > damage) ? (uint8_t)(game->hp - damage) : 0;
    game->invuln_ms = SG_HURT_MS;
    fx_push(game, kind, x, sg_lane_y((uint8_t)game->lane), 320, 0);
    if (game->hp == 0) {
        game->over_cause = SG_OVER_HP;   // 撞人扣光的,和"老家被破"分开两套结算文案
        game->phase = SG_PHASE_OVER;
        game->save_dirty = true;
    }
}

static void kill_zombie(sg_game_t *game, sg_zombie_t *z)
{
    const uint8_t reward = sg_zombie_reward(z->type, game->level);
    z->alive = false;
    game->wave_killed++;
    if (game->kills < SG_KILLS_MAX) game->kills++;   // 四位显示封顶,和金钱一样不再涨
    if ((uint32_t)game->money + reward > SG_MONEY_MAX) {
        game->money = SG_MONEY_MAX;
    } else {
        game->money = (uint16_t)(game->money + reward);
    }
    // 成绩里的"累计金币"只加不减:花掉的钱不算输掉的成绩,所以和钱包分开计。
    if ((uint32_t)game->money_earned + reward > SG_EARNED_MAX) {
        game->money_earned = SG_EARNED_MAX;
    } else {
        game->money_earned = (uint16_t)(game->money_earned + reward);
    }
    fx_push(game, SG_FX_DEATH, SG_POS_TO_PX(z->x), sg_lane_y(z->lane), 300, reward);

    // 掉落判定放在发钱之后:保底那一档先看连杀,攒满 10 只就一定给回血卡(满血时换成火力卡),
    // 没满 10 只才按概率掷,所以"低概率 + 保底"两条路不会同时掉两张卡。
    if (game->streak < 255) game->streak++;
    const int16_t drop_x = SG_POS_TO_PX(z->x);
    if (game->streak >= SG_STREAK_CARD) {
        game->streak = 0;
        spawn_card(game, heal_or_fire(game, SG_CARD_HEAL), drop_x, z->lane);
        return;
    }
    roll_card_drop(game, drop_x, z->lane);
}

// 三种"贴到小人身上就算"的对象共用同一段横向重叠判定:车道不同一律不算,
// 免得僵尸、滚筒、卡片各抄一份而其中一份忘记算上自己的宽度。
static bool box_hits_player(int32_t x, uint8_t lane, uint8_t w, const sg_game_t *game)
{
    if (lane != (uint8_t)game->lane) return false;
    const int32_t right = x + SG_PX_TO_POS(w);
    return right >= SG_PX_TO_POS(SG_PLAYER_X) &&
           x <= SG_PX_TO_POS(SG_PLAYER_X + SG_PLAYER_W);
}

bool sg_zombie_hits_player(const sg_zombie_t *zombie, const sg_game_t *game)
{
    if (!zombie->alive) return false;
    const sg_zombie_info_t *info = sg_zombie_info(zombie->type);
    if (!info) return false;
    return box_hits_player(zombie->x, zombie->lane, info->w, game);
}

bool sg_hazard_hits_player(const sg_hazard_t *hazard, const sg_game_t *game)
{
    if (!hazard->alive) return false;
    const sg_hazard_info_t *info = sg_hazard_info(hazard->type);
    if (!info) return false;
    return box_hits_player(hazard->x, hazard->lane, info->w, game);
}

bool sg_card_hits_player(const sg_card_t *card, const sg_game_t *game)
{
    if (!card->alive) return false;
    const sg_card_info_t *info = sg_card_info(card->type);
    if (!info) return false;
    return box_hits_player(card->x, card->lane, info->w, game);
}

static void step_zombies(sg_game_t *game, uint16_t dt_ms)
{
    const int32_t house_right = SG_PX_TO_POS(SG_HOUSE_X + SG_HOUSE_W);

    for (int i = 0; i < SG_POOL_ZOMBIES; i++) {
        sg_zombie_t *z = &game->zombies[i];
        if (!z->alive) continue;

        z->x -= ((int32_t)z->speed << SG_POS_SHIFT) * dt_ms / 1000;
        if (z->flash_ms > dt_ms) {
            z->flash_ms -= dt_ms;
        } else {
            z->flash_ms = 0;   // 别用 (uint16_t)(小-大),那会绕回 6 万多、僵尸一直白闪
        }

        const int32_t right = z->x + SG_PX_TO_POS(ZOMBIES[z->type].w);
        if (sg_zombie_hits_player(z, game)) {
            // 撞到小人:扣 1 格、僵尸消失。它已经"用掉"了自己,不会留在原地反复啃。
            z->alive = false;
            hurt_player(game, SG_FX_HURT, SG_POS_TO_PX(z->x), 1);
            continue;
        }
        if (right <= house_right) {
            // 进老家:不管剩几格血一次扣光,这一局当场结束。这里 break 而不是 continue,
            // 免得同一帧里第二只再把结束原因覆盖成别的死法。
            z->alive = false;
            game->hp = 0;
            game->invuln_ms = 0;
            game->over_cause = SG_OVER_HOME;
            game->phase = SG_PHASE_OVER;
            game->save_dirty = true;   // 结束即断点:金币和成绩当场落盘
            fx_push(game, SG_FX_LEAK, SG_POS_TO_PX(z->x),
                    sg_lane_y(z->lane), 320, 0);
            break;
        }
        if (z->x < -SG_PX_TO_POS(64)) z->alive = false;   // 兜底:理论上到不了这里
    }
}

static void step_hazards(sg_game_t *game, uint16_t dt_ms)
{
    for (int i = 0; i < SG_POOL_HAZARDS; i++) {
        sg_hazard_t *h = &game->hazards[i];
        if (!h->alive) continue;

        const sg_hazard_info_t *info = sg_hazard_info(h->type);
        if (!info) { h->alive = false; continue; }

        h->x -= ((int32_t)h->speed << SG_POS_SHIFT) * dt_ms / 1000;
        if (sg_hazard_hits_player(h, game)) {
            h->alive = false;   // 撞完就滚走,不会停在小人身上反复结算
            hurt_player(game, SG_FX_HURT, SG_POS_TO_PX(h->x), info->damage);
            continue;
        }
        // 蹭到左边界就出画。这里既不扣血也不结束一局:滚筒不是"漏进老家的僵尸",
        // 一次漏怪当场结束那条规则只属于僵尸,不然躲闪项会变成第二个 instant fail。
        if (h->x <= -SG_PX_TO_POS(info->w)) h->alive = false;
    }
}

static void step_cards(sg_game_t *game, uint16_t dt_ms)
{
    for (int i = 0; i < SG_POOL_CARDS; i++) {
        sg_card_t *c = &game->cards[i];
        if (!c->alive) continue;

        const sg_card_info_t *info = sg_card_info(c->type);
        if (!info) { c->alive = false; continue; }
        c->x -= ((int32_t)info->speed << SG_POS_SHIFT) * dt_ms / 1000;
        if (sg_card_hits_player(c, game)) {
            const int16_t x = SG_POS_TO_PX(c->x);
            const uint8_t lane = c->lane;
            const sg_card_type_t type = c->type;
            c->alive = false;
            apply_card(game, type, x, lane);
            continue;
        }
        if (c->x <= -SG_PX_TO_POS(info->w)) c->alive = false;   // 没接住,飘出左边界作废
    }
}

static void step_bullets(sg_game_t *game, uint16_t dt_ms)
{
    for (int i = 0; i < SG_POOL_BULLETS; i++) {
        sg_bullet_t *b = &game->bullets[i];
        if (!b->alive) continue;

        b->x += ((int32_t)b->speed << SG_POS_SHIFT) * dt_ms / 1000;
        if (b->life_ms > dt_ms) {
            b->life_ms -= dt_ms;
        } else {
            b->alive = false;
            continue;
        }
        if (b->x >= SG_PX_TO_POS(SG_FIELD_W)) { b->alive = false; continue; }

        for (int j = 0; j < SG_POOL_ZOMBIES; j++) {
            sg_zombie_t *z = &game->zombies[j];
            // 子弹只打得出膛那条车道:中途换道不会把已经飞出去的子弹拐到新车道。
            // 这里刻意不看滚筒和卡片 —— 前者是"打不坏、只能躲",后者是"要接、不该误伤",
            // 两边一旦被加进命中循环,用户定的这两条规则就同时失效。
            if (!z->alive || z->lane != b->lane) continue;
            const int32_t right = z->x + SG_PX_TO_POS(ZOMBIES[z->type].w);
            if (b->x > right) continue;
            if (b->x < z->x) continue;

            z->hp -= b->damage;
            z->flash_ms = 80;
            fx_push(game, SG_FX_HIT, SG_POS_TO_PX(b->x), sg_lane_y(z->lane), 120, 0);
            b->alive = false;              // 不穿透:一粒子弹只结算一只僵尸
            if (z->hp <= 0) kill_zombie(game, z);
            break;
        }
    }
}

static void step_fx(sg_game_t *game, uint16_t dt_ms)
{
    for (int i = 0; i < SG_POOL_FX; i++) {
        sg_fx_t *f = &game->fx[i];
        if (!f->alive) continue;
        if (f->ttl_ms > dt_ms) {
            f->ttl_ms -= dt_ms;
        } else {
            f->alive = false;
        }
    }
}

void sg_step(sg_game_t *game, uint16_t dt_ms)
{
    if (dt_ms < SG_DT_MIN_MS) return;
    if (dt_ms > SG_DT_MAX_MS) dt_ms = SG_DT_MAX_MS;
    if (game->paused || game->phase != SG_PHASE_PLAY) {
        step_fx(game, dt_ms);   // 暂停冻住整局,但已经画出去的特效要让它落完
        return;
    }

    if (game->invuln_ms > dt_ms) {
        game->invuln_ms -= dt_ms;
    } else {
        game->invuln_ms = 0;
    }

    // 火力卡按"现实里的 20 秒"走,升关横幅那 1.8 秒也照扣:HUD 上那个秒数停下来会更假。
    if (game->fire_ms > dt_ms) {
        game->fire_ms -= dt_ms;
    } else {
        game->fire_ms = 0;
    }

    if (game->levelup_ms > 0) {
        // 升关横幅期间:不刷怪也不判定过关,给玩家两秒喘口气去看商店。
        // 计时必须夹到 0:1800 不是 33 的整数倍,最后一格 (uint16_t)(18-33) 会绕成
        // 6 万多,这个分支就再也出不去,下一关永远不刷怪。
        if (game->levelup_ms > dt_ms) {
            game->levelup_ms -= dt_ms;
        } else {
            game->levelup_ms = 0;
        }
        step_zombies(game, dt_ms);
        step_hazards(game, dt_ms);
        step_cards(game, dt_ms);
        step_bullets(game, dt_ms);
        step_fx(game, dt_ms);
        return;
    }

    if (game->reload_ms > dt_ms) {
        game->reload_ms -= dt_ms;
    } else {
        game->reload_ms = 0;
        fire(game);
    }

    step_zombies(game, dt_ms);
    step_hazards(game, dt_ms);
    step_cards(game, dt_ms);
    step_bullets(game, dt_ms);

    const bool wave_done = (game->wave_spawned >= game->wave_total) &&
                           (sg_alive_count(game) == 0);
    if (wave_done && game->phase == SG_PHASE_PLAY) {
        if (game->level < SG_LEVEL_CEIL) game->level++;
        game->levelup_ms = SG_LEVELUP_MS;
        game->save_dirty = true;   // 跨过一关就是一个断点
        fx_push(game, SG_FX_LEVELUP, SG_FIELD_W / 2, SG_HUD_H + 8, SG_LEVELUP_MS, 0);
        start_wave(game);
    } else if (!wave_done && game->spawn_ms > 0) {
        if (sg_alive_count(game) < SG_SPAWN_CAP &&
            game->wave_spawned < game->wave_total) {
            if (game->spawn_ms > dt_ms) {
                game->spawn_ms -= dt_ms;
            } else {
                game->spawn_ms = sg_spawn_interval_ms(game->level);
                spawn_zombie(game);
            }
        }
    }

    // 滚筒走的是另一条时钟:它不占波次出场名额,所以一波打到哪都有它插进来,
    // 而波次打完、横幅挂出来的那 1.8 秒不会新刷(上面已经 return 掉了)。
    if (game->hazard_ms > dt_ms) {
        game->hazard_ms -= dt_ms;
    } else {
        game->hazard_ms = sg_hazard_interval_ms(game->level);
        spawn_hazard(game);
    }

    step_fx(game, dt_ms);
}

void sg_snapshot_from_game(const sg_game_t *game, sg_snapshot_t *out)
{
    out->valid = true;
    out->level = game->level;
    out->money = game->money;
    out->owned_mask = game->owned_mask;
    out->equipped = (uint8_t)game->equipped;
    out->kills = game->kills;
    out->earned = game->money_earned;
}

uint8_t sg_snapshot_encode(const sg_snapshot_t *snap, uint8_t out[SG_SNAP_BYTES])
{
    if (!snap || !snap->valid) return 0;
    memset(out, 0, SG_SNAP_BYTES);
    out[0] = SNAPSHOT_VERSION;
    out[1] = snap->level;
    out[2] = (uint8_t)(snap->money >> 8);
    out[3] = (uint8_t)(snap->money & 0xFFu);
    out[4] = snap->owned_mask;
    out[5] = snap->equipped;
    out[6] = (uint8_t)(snap->kills >> 8);
    out[7] = (uint8_t)(snap->kills & 0xFFu);
    out[8] = (uint8_t)(snap->earned >> 8);
    out[9] = (uint8_t)(snap->earned & 0xFFu);
    uint8_t sum = 0;
    for (int i = 0; i < 10; i++) sum = (uint8_t)(sum + out[i]);
    out[10] = sum;
    return 11;
}

bool sg_snapshot_decode(const uint8_t *in, uint8_t len, sg_snapshot_t *snap)
{
    if (snap) {
        snap->valid = false;
        snap->level = 1;
        snap->money = 0;
        snap->owned_mask = 1u << SG_WPN_PISTOL;
        snap->equipped = SG_WPN_PISTOL;
        snap->kills = 0;
        snap->earned = 0;
    }
    if (!in || !snap) return false;
    // v2 才带成绩;升级前的 v1 断点只有 7 字节,照样认,只是成绩从 0 重新算,
    // 免得新固件一上就把玩家已有的关卡和金币判成"没有存档"。
    const bool v2 = (len >= 11 && in[0] == SNAPSHOT_VERSION);
    const bool v1 = (!v2 && len >= 7 && in[0] == SNAPSHOT_VERSION_LEGACY);
    if (!v2 && !v1) return false;
    const int body = v2 ? 10 : 6;

    uint8_t sum = 0;
    for (int i = 0; i < body; i++) sum = (uint8_t)(sum + in[i]);
    if (in[body] != sum) return false;

    if (in[1] < 1) return false;   // 关卡号从 1 起;uint8_t 本身容不下 SG_LEVEL_CEIL 以上
    const uint8_t owned = (uint8_t)(in[4] & ((1u << SG_WPN_COUNT) - 1u));
    if (in[5] >= SG_WPN_COUNT) return false;
    if (!(owned & (1u << in[5]))) return false;   // 装备中的枪必须在已购集合里

    snap->valid = true;
    snap->level = in[1];
    snap->money = (uint16_t)(((uint16_t)in[2] << 8) | in[3]);
    if (snap->money > SG_MONEY_MAX) snap->money = SG_MONEY_MAX;
    snap->owned_mask = owned | (uint8_t)(1u << SG_WPN_PISTOL);
    snap->equipped = in[5];
    if (v2) {
        snap->kills = (uint16_t)(((uint16_t)in[6] << 8) | in[7]);
        snap->earned = (uint16_t)(((uint16_t)in[8] << 8) | in[9]);
        if (snap->kills > SG_KILLS_MAX) snap->kills = SG_KILLS_MAX;
        if (snap->earned > SG_EARNED_MAX) snap->earned = SG_EARNED_MAX;
    }
    return true;
}

bool sg_best_merge(sg_best_t *best, uint8_t level, uint16_t kills, uint16_t earned)
{
    if (!best) return false;
    if (kills > SG_KILLS_MAX) kills = SG_KILLS_MAX;
    if (earned > SG_EARNED_MAX) earned = SG_EARNED_MAX;

    if (!best->valid) {   // 第一次结算:没有可比的记录,三项都算刚立起来
        best->valid = true;
        best->level = level;
        best->kills = kills;
        best->earned = earned;
        return true;
    }
    bool record = false;
    if (level > best->level) { best->level = level; record = true; }
    if (kills > best->kills) { best->kills = kills; record = true; }
    if (earned > best->earned) { best->earned = earned; record = true; }
    return record;
}

uint8_t sg_best_encode(const sg_best_t *best, uint8_t out[SG_BEST_BYTES])
{
    if (!best || !best->valid) return 0;
    memset(out, 0, SG_BEST_BYTES);
    out[0] = BEST_VERSION;
    out[1] = best->level;
    out[2] = (uint8_t)(best->kills >> 8);
    out[3] = (uint8_t)(best->kills & 0xFFu);
    out[4] = (uint8_t)(best->earned >> 8);
    out[5] = (uint8_t)(best->earned & 0xFFu);
    uint8_t sum = 0;
    for (int i = 0; i < 6; i++) sum = (uint8_t)(sum + out[i]);
    out[6] = sum;
    return 7;
}

bool sg_best_decode(const uint8_t *in, uint8_t len, sg_best_t *best)
{
    if (best) {
        best->valid = false;
        best->level = 0;
        best->kills = 0;
        best->earned = 0;
    }
    if (!in || len < 7 || !best) return false;
    if (in[0] != BEST_VERSION) return false;

    uint8_t sum = 0;
    for (int i = 0; i < 6; i++) sum = (uint8_t)(sum + in[i]);
    if (in[6] != sum) return false;

    best->valid = true;
    best->level = in[1];
    best->kills = (uint16_t)(((uint16_t)in[2] << 8) | in[3]);
    best->earned = (uint16_t)(((uint16_t)in[4] << 8) | in[5]);
    if (best->kills > SG_KILLS_MAX) best->kills = SG_KILLS_MAX;
    if (best->earned > SG_EARNED_MAX) best->earned = SG_EARNED_MAX;
    return true;
}
