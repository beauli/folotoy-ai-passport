// tests/test_shooter_game.c
// 射手游戏引擎的主机测试:把玩法数值钉在这里,改一个数字就要改一条断言。
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "shooter_game.h"

static void frames(sg_game_t *g, int n, uint16_t dt_ms)
{
    for (int i = 0; i < n; i++) sg_step(g, dt_ms);
}

// 手动摆一只僵尸:刷怪是随机的,判定类断言必须用可控场景。
static sg_zombie_t *place(sg_game_t *g, sg_zombie_type_t type, uint8_t lane,
                          int16_t x_px, int16_t hp)
{
    for (int i = 0; i < SG_POOL_ZOMBIES; i++) {
        sg_zombie_t *z = &g->zombies[i];
        if (z->alive) continue;
        z->x = SG_PX_TO_POS(x_px);
        z->lane = lane;
        z->hp = hp;
        z->speed = 0;              // 站住:只验命中与扣血,不验行进
        z->flash_ms = 0;
        z->type = type;
        z->alive = true;
        return z;
    }
    return NULL;
}

static sg_bullet_t *place_bullet(sg_game_t *g, uint8_t lane, int16_t x_px,
                                 uint8_t damage, int16_t speed)
{
    for (int i = 0; i < SG_POOL_BULLETS; i++) {
        sg_bullet_t *b = &g->bullets[i];
        if (b->alive) continue;
        b->x = SG_PX_TO_POS(x_px);
        b->lane = lane;
        b->speed = speed;
        b->damage = damage;
        b->life_ms = SG_BULLET_LIFE_MS;
        b->alive = true;
        return b;
    }
    return NULL;
}

static void block_spawns(sg_game_t *g)
{
    // 让引擎不再刷怪:出场名额已经用满。
    g->wave_spawned = g->wave_total;
}

static void block_barrels(sg_game_t *g)
{
    // 同理,把滚筒那条独立时钟顶满:uint16_t 存不下 65535 加 dt 的中间值但容得下 60000,
    // 一帧最多扣 60,所以判定类测试里不会有任何一只自己滚进来。
    g->hazard_ms = 60000;
}

static sg_hazard_t *place_barrel(sg_game_t *g, uint8_t lane, int16_t x_px, int16_t speed)
{
    for (int i = 0; i < SG_POOL_HAZARDS; i++) {
        sg_hazard_t *h = &g->hazards[i];
        if (h->alive) continue;
        h->x = SG_PX_TO_POS(x_px);
        h->lane = lane;
        h->speed = speed;
        h->type = SG_HZ_BARREL;
        h->alive = true;
        return h;
    }
    return NULL;
}

static sg_card_t *place_card(sg_game_t *g, sg_card_type_t type, uint8_t lane,
                             int16_t x_px)
{
    for (int i = 0; i < SG_POOL_CARDS; i++) {
        sg_card_t *c = &g->cards[i];
        if (c->alive) continue;
        c->x = SG_PX_TO_POS(x_px);
        c->lane = lane;
        c->type = type;
        c->alive = true;
        return c;
    }
    return NULL;
}

// 打死一只:摆个 1 血的目标再压一发在它碰撞盒里,一帧就结算。连杀类测试要重复很多次。
static bool kill_one(sg_game_t *g, uint8_t lane)
{
    sg_zombie_t *z = place(g, SG_Z_NORMAL, lane, 200, 1);
    if (!z) return false;
    z->speed = 0;
    if (!place_bullet(g, lane, 205, 1, 260)) return false;
    frames(g, 1, 10);
    return !z->alive;
}

static void test_geometry(void)
{
    assert(SG_FIELD_W == 320 && SG_FIELD_H == 240);
    assert(SG_LANE_TOP >= SG_HUD_H);
    assert(SG_SHOP_TOP == SG_FIELD_H - SG_SHOP_H);

    // 三条车道都要落在 HUD 与商店条之间,僵尸最高 36 px 也不能压到商店格上。
    for (uint8_t lane = 0; lane < SG_LANE_COUNT; lane++) {
        const int16_t y = sg_lane_y(lane);
        assert(y > SG_HUD_H + 18);
        assert(y < SG_SHOP_TOP - 18);
    }
    assert(sg_lane_y(0) < sg_lane_y(1));
    assert(sg_lane_y(1) < sg_lane_y(2));
    assert(sg_lane_y(99) == sg_lane_y(SG_LANE_COUNT - 1));   // 越界夹住而不是算到屏外

    // 商店五格铺满 320,每格中心都在屏内。
    for (int w = 0; w < SG_WPN_COUNT; w++) {
        const int16_t x = sg_shop_cell_x((sg_weapon_t)w);
        assert(x >= 0 && x < SG_FIELD_W);
    }
    assert(sg_shop_cell_x(SG_WPN_GATLING) > sg_shop_cell_x(SG_WPN_MG));
}

static void test_weapon_table_is_the_user_spec(void)
{
    // 用户给的伤害与售价,一位都不许漂。
    struct { sg_weapon_t wpn; const char *name; uint16_t price; uint8_t damage; } expect[] = {
        { SG_WPN_PISTOL, "手枪",   0,  1 },
        { SG_WPN_RIFLE,  "步枪",  50,  2 },
        { SG_WPN_AK47,   "AK-47", 100,  4 },
        { SG_WPN_MG,     "机枪",  200,  5 },
        { SG_WPN_GATLING,"加特林", 300, 10 },
    };
    for (size_t i = 0; i < sizeof(expect) / sizeof(expect[0]); i++) {
        const sg_weapon_info_t *info = sg_weapon_info(expect[i].wpn);
        assert(info);
        assert(strcmp(info->name, expect[i].name) == 0);
        assert(info->price == expect[i].price);
        assert(info->damage == expect[i].damage);
        assert(info->interval_ms > 0);
        assert(info->bullet_speed > 0);
    }
    // 越强越勤快:开火间隔必须单调收紧,否则"贵"没有意义。
    for (int w = 1; w < SG_WPN_COUNT; w++) {
        assert(sg_weapon_info((sg_weapon_t)w)->interval_ms <
               sg_weapon_info((sg_weapon_t)(w - 1))->interval_ms);
        assert(sg_weapon_info((sg_weapon_t)w)->bullet_speed >
               sg_weapon_info((sg_weapon_t)(w - 1))->bullet_speed);
    }
    assert(sg_weapon_info(SG_WPN_COUNT) == NULL);
}

static void test_zombie_table_is_the_user_spec(void)
{
    const sg_zombie_info_t *normal = sg_zombie_info(SG_Z_NORMAL);
    const sg_zombie_info_t *giant = sg_zombie_info(SG_Z_GIANT);
    assert(normal && giant);
    assert(normal->base_hp == 3);           // 开局手枪三枪一个
    assert(normal->hp_step == 1);           // 每 3 关 +1 格
    assert(normal->hp_cap == 9);            // 涨到 9 就停
    assert(normal->base_reward == 2);       // 起步一只 +2 元
    assert(normal->reward_cap == 5);
    assert(giant->base_hp == 6);            // 巨人血是普通的双倍
    assert(giant->hp_step == 2);
    assert(giant->hp_cap == 18);
    assert(giant->base_reward == 4);        // 报酬也是双倍
    assert(giant->reward_cap == 10);
    assert(giant->first_level == 5);        // 第 5 关起登场
    assert(giant->base_speed < normal->base_speed);   // 更厚但更慢
}

static void test_difficulty_ladder(void)
{
    // 每 10 关一档:第 1~10 关是第 0 档。
    assert(sg_tier_of(1) == 0);
    assert(sg_tier_of(10) == 0);
    assert(sg_tier_of(11) == 1);
    assert(sg_tier_of(20) == 1);
    assert(sg_tier_of(21) == 2);
    assert(sg_tier_of(0) == 0);   // 关卡不会真的是 0,夹住只是防越界

    // 用户规则:前期两三枪一个,之后每 3 关 +1 格血逐渐变硬,涨到顶就停。
    assert(sg_hp_step_of(1) == 0 && sg_hp_step_of(3) == 0);
    assert(sg_hp_step_of(4) == 1);
    assert(sg_zombie_hp(SG_Z_NORMAL, 1) == 3);    // 开局手枪 3 枪
    assert(sg_zombie_hp(SG_Z_NORMAL, 4) == 4);
    assert(sg_zombie_hp(SG_Z_NORMAL, 10) == 6);
    assert(sg_zombie_hp(SG_Z_NORMAL, 19) == 9);   // 到这就封顶,不会无限厚
    assert(sg_zombie_hp(SG_Z_NORMAL, 255) == 9);
    assert(sg_zombie_hp(SG_Z_GIANT, 1) == 6);     // 巨人始终双倍
    assert(sg_zombie_hp(SG_Z_GIANT, 19) == 18);
    assert(sg_zombie_hp(SG_Z_GIANT, 255) == 18);

    // 血更厚也更多钱:普通 2→5,巨人 4→10,不会出现"越打越亏"。
    assert(sg_zombie_reward(SG_Z_NORMAL, 1) == 2);
    assert(sg_zombie_reward(SG_Z_NORMAL, 7) == 3);
    assert(sg_zombie_reward(SG_Z_NORMAL, 19) == 5);
    assert(sg_zombie_reward(SG_Z_NORMAL, 255) == 5);
    assert(sg_zombie_reward(SG_Z_GIANT, 1) == 4);
    assert(sg_zombie_reward(SG_Z_GIANT, 19) == 10);
    // 巨人第 5 关刚登场时是 8 血 5 元,和上一版的数值衔接得上。
    assert(sg_zombie_hp(SG_Z_GIANT, 5) == 8);
    assert(sg_zombie_reward(SG_Z_GIANT, 5) == 5);

    // 刷得更快:每档 ×0.92,并且有地板值。
    assert(sg_spawn_interval_ms(1) == 1600);
    assert(sg_spawn_interval_ms(11) == 1472);
    assert(sg_spawn_interval_ms(21) < sg_spawn_interval_ms(11));
    assert(sg_spawn_interval_ms(255) >= 700);

    // 速度也涨,但封顶:后期僵尸不能一步跨到家门口。
    assert(sg_zombie_speed(SG_Z_NORMAL, 1) == 22);
    assert(sg_zombie_speed(SG_Z_NORMAL, 11) == 25);
    assert(sg_zombie_speed(SG_Z_NORMAL, 255) <= 60);
    assert(sg_zombie_speed(SG_Z_GIANT, 255) <= 40);

    // 波次 2+n,第 14 关起封顶。
    assert(sg_wave_total(1) == 3);
    assert(sg_wave_total(10) == 12);
    assert(sg_wave_total(14) == 16);
    assert(sg_wave_total(99) == SG_WAVE_MAX);

    // 巨人第 5 关起登场,概率有上限,不会整屏都是巨人。
    assert(sg_giant_chance_pct(4) == 0);
    assert(sg_giant_chance_pct(5) == 10);
    assert(sg_giant_chance_pct(255) == 40);
}

static void test_hp_ramp_only_goes_up(void)
{
    // 阶梯只能往上走,不能在第 4 关突然掉回最好打的那一档。
    for (uint8_t level = 2; level <= 60; level++) {
        assert(sg_zombie_hp(SG_Z_NORMAL, level) >= sg_zombie_hp(SG_Z_NORMAL, level - 1));
        assert(sg_zombie_hp(SG_Z_NORMAL, level) <= sg_zombie_info(SG_Z_NORMAL)->hp_cap);
        assert(sg_zombie_reward(SG_Z_NORMAL, level) >= sg_zombie_reward(SG_Z_NORMAL, level - 1));
        // 巨人至少是普通的双倍(血也是双倍,多出来的那 1 元是奇数档取整的结果)。
        assert(sg_zombie_reward(SG_Z_GIANT, level) >= 2u * sg_zombie_reward(SG_Z_NORMAL, level));
        assert(sg_zombie_reward(SG_Z_GIANT, level) <= sg_zombie_info(SG_Z_GIANT)->reward_cap);
        // 巨人的血正好是普通的双倍,所以"换枪的收益"在哪一关都一样。
        assert(sg_zombie_hp(SG_Z_GIANT, level) == 2 * sg_zombie_hp(SG_Z_NORMAL, level));
    }
    // 开局那三关就是"两三枪一个"。
    for (uint8_t level = 1; level <= 3; level++) {
        assert(sg_zombie_hp(SG_Z_NORMAL, level) == 3);
        assert(sg_zombie_reward(SG_Z_NORMAL, level) == 2);
    }
}

static void test_init_and_new_game(void)
{
    sg_game_t g;
    sg_init(&g, 1234, NULL);
    assert(g.phase == SG_PHASE_PLAY);
    assert(g.level == 1);
    assert(g.money == 0);
    assert(g.hp == SG_HP_MAX && SG_HP_MAX == 5);
    assert(g.owned_mask == (1u << SG_WPN_PISTOL));   // 只有手枪
    assert(g.equipped == SG_WPN_PISTOL);
    assert(g.focus == SG_FOCUS_FIELD);
    assert(g.paused == false);
    assert(g.wave_total == 3);
    assert(sg_alive_count(&g) == 0);

    // 带存档开局:关卡/钱/武器一起回来。
    sg_snapshot_t snap = { .valid = true, .level = 12, .money = 180,
                           .owned_mask = (1u << SG_WPN_PISTOL) | (1u << SG_WPN_AK47),
                           .equipped = SG_WPN_AK47 };
    sg_init(&g, 7, &snap);
    assert(g.level == 12 && g.money == 180);
    assert(g.equipped == SG_WPN_AK47);
    assert(g.shop_cursor == SG_WPN_AK47);
    assert(g.hp == SG_HP_MAX);
    assert(sg_wave_total(g.level) == 14);

    // 存档里手枪被抹掉也要补回来:没有开局武器会打成死局。
    snap.owned_mask = (1u << SG_WPN_RIFLE);
    snap.equipped = SG_WPN_RIFLE;
    sg_init(&g, 7, &snap);
    assert(g.owned_mask & (1u << SG_WPN_PISTOL));

    // "新游戏"清掉关卡与钱,只留手枪。
    sg_new_game(&g);
    assert(g.level == 1 && g.money == 0);
    assert(g.owned_mask == (1u << SG_WPN_PISTOL));
    assert(g.equipped == SG_WPN_PISTOL);
}

static void test_lane_and_shop_navigation(void)
{
    sg_game_t g;
    sg_init(&g, 42, NULL);
    assert(g.lane == 1);

    assert(sg_press_up(&g));
    assert(g.lane == 0);
    assert(!sg_press_up(&g));            // 最上道再往上不出界
    assert(g.lane == 0);

    assert(sg_press_down(&g));
    assert(g.lane == 1);
    assert(sg_press_down(&g));
    assert(g.lane == 2);
    // 最下车道再往下:光标进商店条,并且停在手上这把枪上。
    assert(sg_press_down(&g));
    assert(g.focus == SG_FOCUS_SHOP);
    assert(g.shop_cursor == SG_WPN_PISTOL);

    assert(sg_press_down(&g));
    assert(g.shop_cursor == SG_WPN_RIFLE);
    sg_press_down(&g); sg_press_down(&g); sg_press_down(&g);
    assert(g.shop_cursor == SG_WPN_GATLING);
    assert(!sg_press_down(&g));          // 最后一格不再往下绕
    assert(sg_press_up(&g));
    assert(g.shop_cursor == SG_WPN_MG);

    // 回到第一格后再往上才是回车阵。
    assert(sg_press_up(&g));            // 机枪 -> AK
    assert(g.shop_cursor == SG_WPN_AK47);
    assert(sg_press_up(&g));            // AK -> 步枪
    assert(sg_press_up(&g));            // 步枪 -> 手枪
    assert(g.focus == SG_FOCUS_SHOP && g.shop_cursor == SG_WPN_PISTOL);
    assert(sg_press_up(&g));
    assert(g.focus == SG_FOCUS_FIELD);
    assert(g.lane == 2);                 // 出来时人还在最下车道,不会瞬移回中间

    // 车阵里 OK 什么都不做:三键下误触买枪比少一个快捷操作贵得多。
    assert(!sg_press_ok(&g));
}

static void test_purchase_equip_and_deny(void)
{
    sg_game_t g;
    sg_init(&g, 5, NULL);
    g.focus = SG_FOCUS_SHOP;
    g.shop_cursor = SG_WPN_RIFLE;

    // 钱不够:只给一次 DENY 反馈,钱与拥有集合都不动。
    assert(sg_shop_cell_state(&g, SG_WPN_RIFLE) == 0);
    assert(sg_press_ok(&g));
    assert(g.money == 0);
    assert(!(g.owned_mask & (1u << SG_WPN_RIFLE)));
    assert(g.equipped == SG_WPN_PISTOL);
    assert(!g.save_dirty);

    // 刚好买得起:扣钱、入库、当场换装、置待存档。
    g.money = 50;
    assert(sg_shop_cell_state(&g, SG_WPN_RIFLE) == 1);
    assert(sg_press_ok(&g));
    assert(g.money == 0);
    assert(g.owned_mask & (1u << SG_WPN_RIFLE));
    assert(g.equipped == SG_WPN_RIFLE);
    assert(g.save_dirty);
    assert(sg_shop_cell_state(&g, SG_WPN_RIFLE) == 2);   // 已拥有

    // 再按一次不重复扣钱,也不再反馈。
    g.save_dirty = false;
    assert(!sg_press_ok(&g));
    assert(g.money == 0);
    assert(!g.save_dirty);

    // 换装已拥有的枪不动钱:先攒够加特林的钱。
    g.money = 400;
    g.shop_cursor = SG_WPN_GATLING;
    assert(sg_press_ok(&g));
    assert(g.money == 100);
    assert(g.equipped == SG_WPN_GATLING);
    g.shop_cursor = SG_WPN_RIFLE;
    assert(sg_press_ok(&g));
    assert(g.money == 100);
    assert(g.equipped == SG_WPN_RIFLE);

    // 换枪立刻按新枪的间隔重新上膛,不然加特林换手枪会白送一梭子。
    g.reload_ms = 0;
    g.shop_cursor = SG_WPN_GATLING;
    assert(sg_press_ok(&g));
    assert(g.reload_ms == sg_weapon_info(SG_WPN_GATLING)->interval_ms);
}

static void test_money_caps_and_rewards(void)
{
    sg_game_t g;
    sg_init(&g, 9, NULL);
    block_spawns(&g);

    // 子弹摆在僵尸碰撞盒里,下一帧就结算命中:这里验的是报酬,不是飞行。
    sg_zombie_t *z = place(&g, SG_Z_NORMAL, 1, 200, 1);
    place_bullet(&g, 1, 210, 1, 260);
    frames(&g, 1, 10);
    assert(!z->alive);
    assert(g.money == 2);               // 普通僵尸 +2

    g.money = SG_MONEY_MAX - 1;
    z = place(&g, SG_Z_GIANT, 1, 200, 1);
    place_bullet(&g, 1, 210, 1, 260);
    frames(&g, 1, 10);
    assert(!z->alive);
    assert(g.money == SG_MONEY_MAX);    // 顶到 9999 不回绕
}

static void test_shots_to_kill_match_the_user_numbers(void)
{
    // 用户规则:开局手枪 3 枪一个普通僵尸,攒钱够了换枪;第 19 关起普通僵尸 9 血,
    // 手枪 9 枪、机枪 2 枪,这时候不换枪就是漏。巨人行同时钉住机枪是 5 伤而不是 10。
    struct { sg_weapon_t wpn; sg_zombie_type_t type; uint8_t level; uint8_t shots; } cases[] = {
        { SG_WPN_PISTOL,  SG_Z_NORMAL,  1, 3 },
        { SG_WPN_RIFLE,   SG_Z_NORMAL,  1, 2 },
        { SG_WPN_AK47,    SG_Z_NORMAL,  1, 1 },
        { SG_WPN_MG,      SG_Z_NORMAL,  1, 1 },
        { SG_WPN_GATLING, SG_Z_NORMAL,  1, 1 },
        { SG_WPN_PISTOL,  SG_Z_GIANT,   1, 6 },
        { SG_WPN_MG,      SG_Z_GIANT,   1, 2 },
        { SG_WPN_GATLING, SG_Z_GIANT,   1, 1 },
        { SG_WPN_PISTOL,  SG_Z_NORMAL, 19, 9 },
        { SG_WPN_RIFLE,   SG_Z_NORMAL, 19, 5 },
        { SG_WPN_AK47,    SG_Z_NORMAL, 19, 3 },
        { SG_WPN_MG,      SG_Z_NORMAL, 19, 2 },
        { SG_WPN_GATLING, SG_Z_NORMAL, 19, 1 },
        { SG_WPN_AK47,    SG_Z_GIANT,  19, 5 },
        { SG_WPN_MG,      SG_Z_GIANT,  19, 4 },
        { SG_WPN_GATLING, SG_Z_GIANT,  19, 2 },
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        sg_game_t g;
        sg_init(&g, 1000, NULL);
        block_spawns(&g);
        g.level = cases[i].level;
        g.equipped = cases[i].wpn;
        g.reload_ms = 1;
        g.lane = 1;

        sg_zombie_t *z = place(&g, cases[i].type, 1, 250,
                               sg_zombie_hp(cases[i].type, cases[i].level));
        assert(z);
        int16_t last_hp = z->hp;
        int shots = 0;
        for (int step = 0; step < 3000 && z->alive; step++) {
            sg_step(&g, 10);
            // 不看 alive:致命那一发同样要计入,否则每把枪都少算一发。
            if (z->hp < last_hp) {
                shots++;                 // 一帧最多一发命中:同速子弹的间隔不小于 200ms
                last_hp = z->hp;
            }
        }
        assert(!z->alive);
        assert(shots == cases[i].shots);
        // 打死一只只付一次钱,而且付的是这一关那一档的价。
        assert(g.money == sg_zombie_reward(cases[i].type, cases[i].level));
    }
}

static void test_bullet_only_hits_its_own_lane(void)
{
    sg_game_t g;
    sg_init(&g, 11, NULL);
    block_spawns(&g);

    sg_zombie_t *other = place(&g, SG_Z_NORMAL, 0, 150, 5);
    sg_zombie_t *mine = place(&g, SG_Z_NORMAL, 1, 200, 5);
    g.lane = 0;                        // 人已经换到 0 号道,但那颗弹还在 1 号道上飞
    place_bullet(&g, 1, 60, 1, 260);
    g.reload_ms = 60000;               // 不让小人自己开枪,只验这颗已出膛的弹

    frames(&g, 80, 10);                // 0.8s:260px/s 足够从 60 跑到 200
    assert(other->hp == 5);            // 人站的那条道不会被这颗弹蹭到
    assert(mine->hp < 5);              // 出膛那条道的僵尸被打了
}

// 同一颗种子跑到第 5 只出场,把槽位里的车道与类型抄出来。全程不开枪,槽位才是出场顺序。
static void spawn_sequence(uint32_t seed, uint8_t lanes[5], uint8_t types[5])
{
    const sg_snapshot_t snap = { .valid = true, .level = 8, .money = 0,
                                 .owned_mask = 1u << SG_WPN_PISTOL,
                                 .equipped = SG_WPN_PISTOL };
    sg_game_t g;
    sg_init(&g, seed, &snap);
    g.reload_ms = 60000;
    while (g.wave_spawned < 5) sg_step(&g, 20);
    for (int i = 0; i < 5; i++) {
        assert(g.zombies[i].alive);
        lanes[i] = g.zombies[i].lane;
        types[i] = (uint8_t)g.zombies[i].type;
    }
}

static void test_collision_costs_one_hp(void)
{
    sg_game_t g;
    sg_init(&g, 3, NULL);
    block_spawns(&g);

    // 贴脸:僵尸就在小人的道上撞过来 → -1 血并且自己消失,不留在原地反复啃。
    g.lane = 1;
    sg_zombie_t *z = place(&g, SG_Z_NORMAL, 1, SG_PLAYER_X + 4, 5);
    z->speed = 0;
    frames(&g, 1, 10);
    assert(!z->alive);
    assert(g.hp == SG_HP_MAX - 1);
    assert(g.phase == SG_PHASE_PLAY);
    assert(g.over_cause == SG_OVER_NONE);   // 原因只在结算那一步写

    // 无敌期:紧接着再撞一只,这一格不重复扣,但僵尸照样消失。
    z = place(&g, SG_Z_NORMAL, 1, SG_PLAYER_X + 4, 5);
    z->speed = 0;
    frames(&g, 1, 10);
    assert(!z->alive);
    assert(g.hp == SG_HP_MAX - 1);

    frames(&g, (SG_HURT_MS / 20) + 2, 20);   // 等无敌过完
    z = place(&g, SG_Z_NORMAL, 1, SG_PLAYER_X + 4, 5);
    z->speed = 0;
    frames(&g, 1, 10);
    assert(g.hp == SG_HP_MAX - 2);

    // 最后一格也是撞人撞没的:死因是"血扣光",结算页该说血槽见底。
    g.hp = 1;
    g.invuln_ms = 0;
    z = place(&g, SG_Z_NORMAL, 1, SG_PLAYER_X + 4, 5);
    z->speed = 0;
    g.save_dirty = false;
    frames(&g, 1, 10);
    assert(g.hp == 0);
    assert(g.phase == SG_PHASE_OVER);
    assert(g.over_cause == SG_OVER_HP);
    assert(g.save_dirty);           // 结束即落盘:成绩和金币跟着一起存
}

static void test_home_breach_ends_the_run(void)
{
    sg_game_t g;
    sg_init(&g, 3, NULL);
    block_spawns(&g);
    g.save_dirty = false;

    // 漏怪:僵尸不在小人的道上,走进老家 → 一次扣光,这一局当场结束。
    g.lane = 0;
    sg_zombie_t *z = place(&g, SG_Z_NORMAL, 2, SG_HOUSE_X + SG_HOUSE_W + 2, 5);
    z->speed = 400;                 // 快进:只为把它推过判定线,不验正常行进速度
    frames(&g, 5, 20);
    assert(!z->alive);
    assert(g.hp == 0);
    assert(g.phase == SG_PHASE_OVER);
    assert(g.over_cause == SG_OVER_HOME);
    assert(g.save_dirty);           // 结束即落盘:成绩和金币都在这一下里
}

static void test_home_breach_ignores_invulnerability(void)
{
    // 无敌只挡"撞小人"那一格血,挡不住老家被破:否则刚挨一下就能横着走回第二条道,
    // 老家这条规则会变成可以白嫖的窗口。
    sg_game_t g;
    sg_init(&g, 11, NULL);
    block_spawns(&g);
    g.lane = 0;
    g.hp = SG_HP_MAX;
    g.invuln_ms = 900;              // 刚被撞过,还在无敌期
    sg_zombie_t *z = place(&g, SG_Z_NORMAL, 2, SG_HOUSE_X + SG_HOUSE_W + 2, 5);
    z->speed = 400;
    frames(&g, 5, 20);
    assert(g.hp == 0);
    assert(g.phase == SG_PHASE_OVER);
    assert(g.over_cause == SG_OVER_HOME);
}

// 打一枪就少一格血的目标:数需要几枪打死,火力卡那条规则要用它跟"没卡时"对比。
static int shots_to_kill(sg_game_t *g, sg_zombie_t *z)
{
    int16_t last = z->hp;
    int shots = 0;
    for (int step = 0; step < 3000 && z->alive; step++) {
        sg_step(g, 10);
        if (z->hp < last) {
            shots++;
            last = z->hp;
        }
    }
    return shots;
}

static void test_barrel_and_card_tables(void)
{
    const sg_hazard_info_t *barrel = sg_hazard_info(SG_HZ_BARREL);
    assert(barrel);
    assert(barrel->damage == 2);              // 用户规则:不躲就"至少伤两滴血"
    assert(barrel->w == 20 && barrel->h == 20);
    assert(sg_hazard_info(SG_HZ_TYPE_COUNT) == NULL);

    const sg_card_info_t *fire = sg_card_info(SG_CARD_FIRE);
    const sg_card_info_t *heal = sg_card_info(SG_CARD_HEAL);
    assert(fire && heal);
    assert(sg_card_info(SG_CARD_TYPE_COUNT) == NULL);
    // 卡片漂得比同关的僵尸慢:它要给的是"来得及换道去接",不是又一个躲闪项。
    for (uint8_t level = 1; level <= 60; level++) {
        assert(fire->speed < sg_zombie_speed(SG_Z_NORMAL, level));
    }

    // 滚筒永远比僵尸快,否则"要躲的东西"会变成背景;但速度有顶,不能一帧跨半条道。
    assert(sg_hazard_speed(SG_HZ_BARREL, 1) == 46);
    for (uint8_t level = 2; level <= 60; level++) {
        assert(sg_hazard_speed(SG_HZ_BARREL, level) >= sg_hazard_speed(SG_HZ_BARREL, level - 1));
        assert(sg_hazard_speed(SG_HZ_BARREL, level) <= 70);
        assert(sg_hazard_speed(SG_HZ_BARREL, level) > sg_zombie_speed(SG_Z_NORMAL, level));
    }

    // 独立时钟:第 1 关 5.2 秒一只,每档收紧,但有 2400ms 的地板 —— 密到贴脸就不是躲而是必中。
    assert(sg_hazard_interval_ms(1) == 5200);
    assert(sg_hazard_interval_ms(11) == 4784);
    assert(sg_hazard_interval_ms(21) < sg_hazard_interval_ms(11));
    assert(sg_hazard_interval_ms(255) == 2400);

    // 卡片概率:回血必须一直比火力低(用户点名的那条),而且两条都有顶。
    // 2026-11-25 用户嫌卡太多,随机档整体下调;连杀 10 只的保底没动。
    assert(sg_fire_card_pct(1) == 10 && sg_heal_card_pct(1) == 4);
    assert(sg_fire_card_pct(11) == 11 && sg_heal_card_pct(11) == 5);
    for (uint8_t level = 1; level <= 120; level++) {
        assert(sg_heal_card_pct(level) < sg_fire_card_pct(level));
        assert(sg_fire_card_pct(level) <= 16);
        assert(sg_heal_card_pct(level) <= 8);
        // 两只加起来不超过 24%:掷骰本身最多 4 只一张,剩下靠保底。
        assert((uint32_t)sg_fire_card_pct(level) + sg_heal_card_pct(level) <= 24u);
    }
    assert(sg_fire_card_pct(255) == 16 && sg_heal_card_pct(255) == 8);
}

static void test_barrel_costs_two_hp_and_cannot_be_shot(void)
{
    sg_game_t g;
    sg_init(&g, 4, NULL);
    block_spawns(&g);
    block_barrels(&g);
    g.lane = 1;

    // 撞上来:一次两格,滚筒自己消失,局还在。
    sg_hazard_t *h = place_barrel(&g, 1, SG_PLAYER_X + 2, 0);
    assert(h);
    frames(&g, 1, 10);
    assert(!h->alive);
    assert(g.hp == SG_HP_MAX - 2);
    assert(g.phase == SG_PHASE_PLAY);
    assert(g.over_cause == SG_OVER_NONE);   // 滚筒不是"老家被破"那一条死法

    // 无敌期再撞:血不叠加,但滚筒照样消失,连杀一样归零。
    h = place_barrel(&g, 1, SG_PLAYER_X + 2, 0);
    frames(&g, 1, 10);
    assert(!h->alive);
    assert(g.hp == SG_HP_MAX - 2);
    assert(g.streak == 0);

    // 换道就躲得开:同一列、别的道,一格血都不掉。
    frames(&g, (SG_HURT_MS / 20) + 2, 20);
    g.lane = 0;
    h = place_barrel(&g, 1, SG_PLAYER_X + 2, 0);
    frames(&g, 2, 10);
    assert(h->alive);
    assert(g.hp == SG_HP_MAX - 2);

    // 打不坏:子弹从碰撞盒里穿过去,既不掉滚筒血,也不把自己消耗掉。
    const uint8_t hp_before = g.hp;
    place_bullet(&g, 1, 205, 9, 260);
    g.reload_ms = 60000;
    frames(&g, 4, 10);
    assert(h->alive);
    assert(g.bullets[0].alive);
    assert(g.bullets[0].x > SG_PX_TO_POS(205));
    assert(g.hp == hp_before);              // 上面那一串都没碰着人,人还在 0 号道

    // 滚过左边界只是出画:不扣血、不算漏怪、更不会把局当场打死。
    h->alive = false;
    h = place_barrel(&g, 2, 8, 300);
    frames(&g, 5, 20);
    assert(!h->alive);
    assert(g.hp == hp_before);
    assert(g.phase == SG_PHASE_PLAY);
    assert(g.over_cause == SG_OVER_NONE);

    // 最后一格是被滚筒扣光的:死因仍是"血槽见底"。
    g.hp = 2;
    g.invuln_ms = 0;
    g.save_dirty = false;
    h = place_barrel(&g, 0, SG_PLAYER_X + 2, 0);
    frames(&g, 1, 10);
    assert(!h->alive);
    assert(g.hp == 0);
    assert(g.phase == SG_PHASE_OVER);
    assert(g.over_cause == SG_OVER_HP);
    assert(g.save_dirty);
}

static void test_barrel_arrives_on_its_own_clock(void)
{
    sg_game_t g;
    sg_init(&g, 21, NULL);
    block_spawns(&g);
    assert(g.hazard_ms == SG_HAZARD_START_MS);   // 开局先给几秒熟悉僵尸
    assert(g.streak == 0 && g.fire_ms == 0);
    assert(SG_POOL_HAZARDS == 2);                // 同屏两只封顶:三条道至少留一条

    // 拿一只站着不动的僵尸占住场子,免得"放完且场上空"立刻判过关卡住计时。
    sg_zombie_t *z = place(&g, SG_Z_NORMAL, 2, 300, 999);
    z->speed = 0;
    const uint16_t spawned_before = g.wave_spawned;

    int guard = 400;
    while (guard-- && !g.hazards[0].alive) sg_step(&g, 20);
    assert(g.hazards[0].alive);
    // 滚筒不吃波次出场名额:它来了,已放只数一格都没多。
    assert(g.wave_spawned == spawned_before);
    assert(g.hazards[0].lane < SG_LANE_COUNT);
    assert(g.hazards[0].type == SG_HZ_BARREL);
    // 出场点在右边界外,和僵尸同一套,玩家看得见它进来。
    assert(SG_POS_TO_PX(g.hazards[0].x) == SG_FIELD_W);
}

static void test_cards_drift_and_expire(void)
{
    sg_game_t g;
    sg_init(&g, 13, NULL);
    block_spawns(&g);
    block_barrels(&g);
    g.lane = 2;                       // 人在最下道,卡片在 0 号道飘过去接不到

    sg_card_t *c = place_card(&g, SG_CARD_HEAL, 0, 120);
    assert(c);
    const int32_t before = c->x;
    frames(&g, 2, 20);
    assert(c->x < before);            // 往左漂
    assert(c->alive);
    assert(g.hp == SG_HP_MAX);        // 别的车道上的卡片什么都碰不到

    frames(&g, 400, 20);              // 30px/s 从 120 飘出左边界
    assert(!c->alive);
    assert(g.phase == SG_PHASE_PLAY);
    assert(g.over_cause == SG_OVER_NONE);
}

static void test_fire_card_doubles_damage_for_twenty_seconds(void)
{
    sg_game_t g;
    sg_init(&g, 5, NULL);
    block_spawns(&g);
    block_barrels(&g);
    g.lane = 1;
    g.equipped = SG_WPN_PISTOL;
    assert(g.fire_ms == 0);

    sg_card_t *c = place_card(&g, SG_CARD_FIRE, 1, SG_PLAYER_X + 2);
    frames(&g, 1, 10);
    assert(!c->alive);                // 一次性:吃到就没了
    assert(g.fire_ms == SG_FIRE_MS);
    assert(g.hp == SG_HP_MAX);        // 卡片本身不伤人

    // 手枪 1→2:第 1 关 3 血僵尸从三枪变两枪。
    sg_zombie_t *z = place(&g, SG_Z_NORMAL, 1, 250, sg_zombie_hp(SG_Z_NORMAL, 1));
    assert(shots_to_kill(&g, z) == 2);

    // 双倍只改伤害,不改射速:间隔还是那把枪自己的。
    assert(g.reload_ms <= sg_weapon_info(SG_WPN_PISTOL)->interval_ms);

    // 20 秒到点自动掉回原价:同一关同一把枪又变回三枪。
    g.fire_ms = 0;
    z = place(&g, SG_Z_NORMAL, 1, 250, sg_zombie_hp(SG_Z_NORMAL, 1));
    assert(shots_to_kill(&g, z) == 3);

    // 已经出膛的弹按那一刻定价:双倍时间中途到期也不会把半路的子弹改回半伤。
    g.fire_ms = 60;
    g.reload_ms = 1;
    frames(&g, 1, 10);
    assert(!g.bullets[0].alive || g.bullets[0].damage == 2);
    const sg_bullet_t *b = &g.bullets[0];
    assert(b->alive && b->damage == 2);
    frames(&g, 8, 10);
    assert(g.fire_ms == 0);
    assert(b->alive && b->damage == 2);   // 这颗弹还是双倍的

    // 重复吃到只把 20 秒重新计满,不会叠成四倍。
    g.fire_ms = 500;
    c = place_card(&g, SG_CARD_FIRE, (uint8_t)g.lane, SG_PLAYER_X + 2);
    frames(&g, 1, 10);
    assert(g.fire_ms == SG_FIRE_MS);
    g.reload_ms = 1;
    g.bullets[0].alive = false;
    frames(&g, 1, 10);
    assert(g.bullets[0].damage == 2);
}

static void test_heal_card_restores_one_hp_without_overheal(void)
{
    sg_game_t g;
    sg_init(&g, 17, NULL);
    block_spawns(&g);
    block_barrels(&g);
    g.lane = 1;
    g.hp = 2;

    sg_card_t *c = place_card(&g, SG_CARD_HEAL, 1, SG_PLAYER_X + 2);
    frames(&g, 1, 10);
    assert(!c->alive);
    assert(g.hp == 3);                // 回一格,不是一口气回满
    assert(g.phase == SG_PHASE_PLAY);

    // 顶到上限就不再加:血格不会涨过 SG_HP_MAX,HUD 那排格子也就不用跟着改。
    g.hp = SG_HP_MAX;
    c = place_card(&g, SG_CARD_HEAL, 1, SG_PLAYER_X + 2);
    frames(&g, 1, 10);
    assert(!c->alive);
    assert(g.hp == SG_HP_MAX);
}

static void test_ten_kill_streak_guarantees_a_card(void)
{
    sg_game_t g;
    sg_init(&g, 77, NULL);
    block_spawns(&g);
    block_barrels(&g);

    for (int i = 1; i < SG_STREAK_CARD; i++) {
        assert(kill_one(&g, 0));
        assert(g.streak == i);        // 一只算一只,不越级
    }
    // 血还满着(全程没被撞):保底这一张换成火力卡,免得给一张什么都不会发生的空卡。
    assert(g.hp == SG_HP_MAX);
    memset(g.cards, 0, sizeof(g.cards));   // 清掉前九只可能掷出来的随机卡,只验保底这一张
    assert(kill_one(&g, 0));
    assert(g.streak == 0);            // 给完就重新数
    int alive = 0;
    sg_card_type_t got = SG_CARD_FIRE;
    for (int i = 0; i < SG_POOL_CARDS; i++) {
        if (!g.cards[i].alive) continue;
        alive++;
        got = g.cards[i].type;
        assert(g.cards[i].lane == 0);   // 掉在自己打死的那条道上
    }
    assert(alive == 1);
    assert(got == SG_CARD_FIRE);

    // 缺血时同一条保底给的就是回血卡。
    g.hp = 2;
    for (int i = 1; i < SG_STREAK_CARD; i++) assert(kill_one(&g, 1));
    memset(g.cards, 0, sizeof(g.cards));   // 同样先清掉随机掉的那几张
    assert(kill_one(&g, 1));
    assert(g.streak == 0);
    alive = 0;
    got = SG_CARD_FIRE;
    for (int i = 0; i < SG_POOL_CARDS; i++) {
        if (!g.cards[i].alive) continue;
        alive++;
        got = g.cards[i].type;
    }
    assert(alive == 1 && got == SG_CARD_HEAL);
    assert(g.hp == 2);                // 卡片要飘到人才生效,掉出来那一刻不回血
}

static void test_streak_breaks_when_hurt(void)
{
    sg_game_t g;
    sg_init(&g, 23, NULL);
    block_spawns(&g);
    block_barrels(&g);
    g.lane = 1;

    for (int i = 0; i < 6; i++) assert(kill_one(&g, 0));
    assert(g.streak == 6);

    // 僵尸撞一下就算断链,滚筒撞一下同样断:保底奖励的是"没漏没撞"。
    place_barrel(&g, 1, SG_PLAYER_X + 2, 0);
    frames(&g, 1, 10);
    assert(g.streak == 0);

    for (int i = 0; i < 4; i++) assert(kill_one(&g, 0));
    assert(g.streak == 4);
    sg_zombie_t *z = place(&g, SG_Z_NORMAL, 1, SG_PLAYER_X + 4, 5);
    z->speed = 0;
    g.invuln_ms = 0;
    frames(&g, 1, 10);
    assert(!z->alive);
    assert(g.streak == 0);

    // 无敌期白挨一下也要断链:否则靠 1 秒无敌连躲三只就能把保底刷出来。
    for (int i = 0; i < 5; i++) assert(kill_one(&g, 0));
    assert(g.streak == 5);
    z = place(&g, SG_Z_NORMAL, 1, SG_PLAYER_X + 4, 5);
    z->speed = 0;
    frames(&g, 1, 10);              // 还在上一拍的无敌里,血不掉
    assert(!z->alive);
    assert(g.streak == 0);
}

static void test_retry_run_clears_barrels_and_cards(void)
{
    sg_game_t g;
    sg_init(&g, 29, NULL);
    place_barrel(&g, 0, 150, 40);
    place_card(&g, SG_CARD_FIRE, 1, 150);
    g.fire_ms = 9000;
    g.streak = 7;
    g.hp = 1;
    assert(sg_alive_count(&g) == 0);   // 滚筒和卡片都不算"场上僵尸":它们不卡过关卡

    sg_retry_run(&g);
    assert(!g.hazards[0].alive && !g.hazards[1].alive);
    assert(!g.cards[0].alive && !g.cards[1].alive && !g.cards[2].alive);
    assert(g.fire_ms == 0 && g.streak == 0);
    assert(g.hp == SG_HP_MAX);
    assert(g.hazard_ms == SG_HAZARD_START_MS);   // 新一局重新给那几秒缓冲

    // 场上只剩滚筒和卡片时,波次照样能过:过关判定只看僵尸清空。
    sg_init(&g, 31, NULL);
    block_spawns(&g);
    place_barrel(&g, 0, 200, 0);
    place_card(&g, SG_CARD_HEAL, 2, 200);
    g.levelup_ms = 0;
    const uint8_t level_before = g.level;
    frames(&g, 2, 10);
    assert(g.level == level_before + 1);
}

// 把一局跑固定拍数后能区分开来的东西压成一个数:滚筒车道、卡片种类、连杀、双倍剩余。
static uint32_t drop_signature(const sg_game_t *g)
{
    uint32_t acc = 2166136261u;
    acc = acc * 131u + g->streak;
    acc = acc * 131u + g->fire_ms;
    for (int i = 0; i < SG_POOL_HAZARDS; i++) {
        acc = acc * 131u + (g->hazards[i].alive ? (uint32_t)g->hazards[i].lane + 1u : 0u);
    }
    for (int i = 0; i < SG_POOL_CARDS; i++) {
        acc = acc * 131u + (g->cards[i].alive ? (uint32_t)g->cards[i].type + 1u : 0u);
    }
    return acc;
}

static uint32_t run_to_signature(uint32_t seed, int *cards_seen, int *barrels_seen)
{
    sg_game_t g;
    sg_init(&g, seed, NULL);
    // 这里验的是随机序列,所以要把场面调到"一直在打死僵尸":高等级 + 加特林。
    // 按第 1 关的手枪原样跑,小人只打得到中间那条道,60 秒也攒不出几次掉落,
    // "两边都没掉卡"就会让相等断言变成假通过。
    g.level = 20;
    g.wave_total = sg_wave_total(g.level);
    g.owned_mask |= (uint8_t)(1u << SG_WPN_GATLING);
    g.equipped = SG_WPN_GATLING;

    int cards = 0, barrels = 0;
    for (int i = 0; i < 3000; i++) {
        // 只验随机序列:血补满、局不结束,免得一次漏怪提前掐掉后面的掷骰。
        g.hp = SG_HP_MAX;
        g.phase = SG_PHASE_PLAY;
        sg_step(&g, 20);
        for (int c = 0; c < SG_POOL_CARDS; c++) {
            if (g.cards[c].alive) cards++;
        }
        for (int h = 0; h < SG_POOL_HAZARDS; h++) {
            if (g.hazards[h].alive) barrels++;
        }
    }
    *cards_seen = cards;
    *barrels_seen = barrels;
    return drop_signature(&g);
}

static void test_drops_and_barrels_are_reproducible(void)
{
    // 滚筒和卡片都吃同一颗 rng:同一颗种子必须给出同一串,换种子则给出另一串。
    int cards_a = 0, cards_b = 0, cards_c = 0, barrels = 0;
    const uint32_t sig_a = run_to_signature(31337, &cards_a, &barrels);
    const uint32_t sig_b = run_to_signature(31337, &cards_b, &barrels);
    const uint32_t sig_c = run_to_signature(31338, &cards_c, &barrels);
    assert(sig_a == sig_b);
    assert(sig_a != sig_c);
    // 这一局里真的掉过卡片、真的滚过滚筒,否则"相等"可能只是两边什么都没有。
    assert(cards_a > 0 && cards_a == cards_b);
    assert(cards_c > 0);
    assert(barrels > 0);
}

static void test_run_score_counts_earned_not_wallet(void)
{
    sg_game_t g;
    sg_init(&g, 5, NULL);
    block_spawns(&g);

    // 打死一只普通僵尸:+2 元进钱包,同时 +2 元进成绩(第 1 关那一档)。
    sg_zombie_t *z = place(&g, SG_Z_NORMAL, 1, 200, 1);
    z->speed = 0;
    sg_bullet_t *b = place_bullet(&g, 1, 198, 1, 260);
    b->x = z->x - SG_PX_TO_POS(2);
    frames(&g, 4, 10);
    assert(!z->alive);
    assert(g.kills == 1);
    assert(g.money == sg_zombie_reward(SG_Z_NORMAL, 1));
    assert(g.money_earned == sg_zombie_reward(SG_Z_NORMAL, 1));

    // 花钱买枪:钱包瘦了,成绩不变 —— "累计金币"记的是赚到过多少,不是还剩多少。
    g.focus = SG_FOCUS_SHOP;
    g.shop_cursor = SG_WPN_RIFLE;
    g.money = 60;
    const uint16_t earned_before = g.money_earned;
    assert(sg_press_ok(&g));                        // 步枪 50 元
    assert(g.money == 10);
    assert(g.money_earned == earned_before);

    // 巨人僵尸按双倍付:钱包和成绩一起涨。
    block_spawns(&g);
    z = place(&g, SG_Z_GIANT, 0, 100, 1);
    z->speed = 0;
    b = place_bullet(&g, 0, 98, 1, 260);
    b->x = z->x - SG_PX_TO_POS(2);
    frames(&g, 4, 10);
    assert(!z->alive);
    assert(g.money == (uint16_t)(10 + sg_zombie_reward(SG_Z_GIANT, 1)));
    assert(g.money_earned == (uint16_t)(earned_before + sg_zombie_reward(SG_Z_GIANT, 1)));
}

static void test_game_over_and_pause(void)
{
    sg_game_t g;
    sg_init(&g, 6, NULL);
    block_spawns(&g);
    g.hp = 1;
    g.lane = 0;

    sg_zombie_t *z = place(&g, SG_Z_NORMAL, 0, SG_HOUSE_X + SG_HOUSE_W + 2, 5);
    z->speed = 400;
    frames(&g, 5, 20);
    assert(g.hp == 0);
    assert(g.phase == SG_PHASE_OVER);

    // 结束后停不了,也不再刷怪、不再扣血。
    assert(!sg_toggle_pause(&g));
    assert(!g.paused);
    const int alive = sg_alive_count(&g);
    frames(&g, 200, 30);
    assert(sg_alive_count(&g) == alive);

    // 游玩中长按 OK 暂停:僵尸与子弹一格都不动。
    sg_init(&g, 6, NULL);
    block_spawns(&g);
    sg_zombie_t *w = place(&g, SG_Z_NORMAL, 1, 200, 5);
    w->speed = 30;
    place_bullet(&g, 1, 100, 1, 260);
    const int32_t zx = w->x;
    const int32_t bx = g.bullets[0].x;

    assert(sg_toggle_pause(&g));
    assert(sg_is_paused(&g));
    frames(&g, 30, 20);
    assert(w->x == zx);
    assert(g.bullets[0].x == bx);

    assert(sg_toggle_pause(&g));
    assert(!sg_is_paused(&g));
    frames(&g, 30, 20);
    assert(w->x < zx);
}

static void test_wave_clears_and_levels_up(void)
{
    sg_game_t g;
    sg_init(&g, 77, NULL);
    assert(g.wave_total == 3);

    // 第 1 关:放完 3 只且场上空,才算过关。
    block_spawns(&g);
    sg_zombie_t *z = place(&g, SG_Z_NORMAL, 1, 200, 1);
    assert(!z->alive || sg_alive_count(&g) == 1);
    const uint8_t level_before = g.level;
    g.save_dirty = false;

    place_bullet(&g, 1, 199, 1, 260);
    frames(&g, 1, 10);                 // 就一帧:再多一步 levelup_ms 就被倒计时吃掉了
    assert(!z->alive);
    // 出场名额用完、场上空 → 升关横幅,并把断点标脏。
    assert(g.level == level_before + 1);
    assert(g.levelup_ms == SG_LEVELUP_MS);
    assert(g.save_dirty);
    assert(g.wave_total == sg_wave_total(g.level));

    // 横幅期间不再刷怪,也不重复升关。
    g.spawn_ms = 1;
    frames(&g, 10, 20);
    assert(sg_alive_count(&g) == 0);
    assert(g.level == level_before + 1);

    // 横幅走完才继续刷怪。
    frames(&g, (SG_LEVELUP_MS / 20) + 5, 20);
    assert(g.levelup_ms == 0);
    for (int i = 0; i < 400 && sg_alive_count(&g) == 0; i++) sg_step(&g, 20);
    assert(sg_alive_count(&g) == 1);
}

static void test_levelup_countdown_with_the_real_33ms_tick(void)
{
    // 回归:app_shooter.c 每 33ms 喂一步,而 1800 不是 33 的整数倍。老写法把最后一格
    // 算成 (uint16_t)(18-33)=65501,升关分支再也出不去 —— 现象就是"过了第 1 关没僵尸"。
    sg_game_t g;
    sg_init(&g, 77, NULL);
    block_spawns(&g);
    place(&g, SG_Z_NORMAL, 1, 200, 1);
    place_bullet(&g, 1, 199, 1, 260);
    frames(&g, 1, 33);
    assert(g.level == 2);
    assert(g.levelup_ms == SG_LEVELUP_MS);

    // 倒计时只许单调走到 0,不许绕回大数。
    uint16_t previous = g.levelup_ms;
    for (int i = 0; i < 200 && g.levelup_ms > 0; i++) {
        sg_step(&g, 33);
        assert(g.levelup_ms <= previous);
        previous = g.levelup_ms;
    }
    assert(g.levelup_ms == 0);

    // 横幅一过,第 2 关必须重新出怪。
    for (int i = 0; i < 200 && sg_alive_count(&g) == 0; i++) sg_step(&g, 33);
    assert(sg_alive_count(&g) > 0);

    // 受击白闪用的是同一个倒计时写法,一起钉住:剩余时间小于 dt 时夹到 0。
    sg_zombie_t *z = place(&g, SG_Z_NORMAL, 1, 200, 5);
    z->flash_ms = 10;
    sg_step(&g, 33);
    assert(z->flash_ms == 0);
}

static void test_spawns_respect_wave_and_screen_cap(void)
{
    sg_game_t g;
    sg_init(&g, 2024, NULL);
    g.level = 30;                 // 高关卡:波次封顶 16
    g.wave_total = sg_wave_total(g.level);
    g.wave_spawned = 0;
    assert(g.wave_total == SG_WAVE_MAX);

    int max_alive = 0;
    for (int i = 0; i < 6000; i++) {
        // 第 30 关的波次要跑很久,中途一定会漏怪。这里只验刷怪节奏,所以把血补满,
        // 不让 GAME OVER 提前把 sg_step 挡掉、把"绝不超发"这条断言变成假通过。
        g.hp = SG_HP_MAX;
        g.phase = SG_PHASE_PLAY;
        sg_step(&g, 20);
        const int alive = sg_alive_count(&g);
        if (alive > max_alive) max_alive = alive;
        if (g.wave_spawned >= g.wave_total) break;
    }
    assert(g.wave_spawned <= g.wave_total);   // 绝不超发
    assert(max_alive <= SG_SPAWN_CAP);       // 同屏不超过 5 只
    assert(g.wave_spawned == g.wave_total);
    assert(max_alive > 1);                    // 真的挤到过同屏多只,不是空转一圈就结束
}

static void test_spawn_is_reproducible_from_seed(void)
{
    // 同一颗种子必须给出同一串车道与同一串类型:主机测试靠它钉住"这局长什么样",
    // 也保证以后换随机实现时能立刻发现。
    uint8_t lanes_a[5], lanes_b[5], types_a[5], types_b[5];
    spawn_sequence(31337, lanes_a, types_a);
    spawn_sequence(31337, lanes_b, types_b);
    for (int i = 0; i < 5; i++) {
        assert(lanes_a[i] < SG_LANE_COUNT);
        assert(lanes_a[i] == lanes_b[i]);
        assert(types_a[i] == types_b[i]);
    }

    // 第 8 关已经有巨人,序列里应当出现巨人也应当出现普通僵尸。
    int giants = 0;
    for (int i = 0; i < 5; i++) {
        if (types_a[i] == SG_Z_GIANT) giants++;
    }
    assert(giants > 0 && giants < 5);
}

static void test_dt_clamping(void)
{
    sg_game_t g;
    sg_init(&g, 8, NULL);
    block_spawns(&g);
    sg_zombie_t *z = place(&g, SG_Z_NORMAL, 1, 200, 5);
    z->speed = 30;

    // 抖动帧直接丢弃:不然 1ms 会被整数除法算成"僵尸不动、计时器照扣"。
    const int32_t before = z->x;
    frames(&g, 3, 1);
    assert(z->x == before);

    // 超大 dt 夹在 60ms:串口停了一下回来不会让僵尸瞬移到家。
    frames(&g, 1, 5000);
    const int32_t moved = before - z->x;
    const int32_t max_move = ((int32_t)z->speed << SG_POS_SHIFT) * SG_DT_MAX_MS / 1000;
    assert(moved <= max_move);
    assert(moved > 0);
}

static void test_snapshot_codec(void)
{
    sg_game_t g;
    sg_init(&g, 1, NULL);
    g.level = 23;
    g.money = 378;
    g.owned_mask = (1u << SG_WPN_PISTOL) | (1u << SG_WPN_RIFLE) | (1u << SG_WPN_GATLING);
    g.equipped = SG_WPN_GATLING;
    g.kills = 421;
    g.money_earned = 930;

    sg_snapshot_t snap;
    sg_snapshot_from_game(&g, &snap);
    uint8_t buf[SG_SNAP_BYTES];
    const uint8_t len = sg_snapshot_encode(&snap, buf);
    assert(len == 11);

    sg_snapshot_t back;
    assert(sg_snapshot_decode(buf, len, &back));
    assert(back.valid && back.level == 23 && back.money == 378);
    assert(back.owned_mask == snap.owned_mask);
    assert(back.equipped == SG_WPN_GATLING);
    assert(back.kills == 421 && back.earned == 930);   // 成绩跟着断点一起存

    // 从这份快照重建,关卡/钱/武器/成绩全部回来。
    sg_init(&g, 2, &back);
    assert(g.level == 23 && g.money == 378 && g.equipped == SG_WPN_GATLING);
    assert(g.kills == 421 && g.money_earned == 930);

    // 坏数据一律判"没有存档",而不是猜一个能用的。
    buf[0] = 99;
    assert(!sg_snapshot_decode(buf, len, &back));
    assert(!back.valid);

    sg_snapshot_encode(&snap, buf);
    buf[10] ^= 0xFF;
    assert(!sg_snapshot_decode(buf, len, &back));

    sg_snapshot_encode(&snap, buf);
    buf[1] = 0;                        // 第 0 关不合法
    assert(!sg_snapshot_decode(buf, len, &back));

    sg_snapshot_encode(&snap, buf);
    buf[4] = 1u << SG_WPN_PISTOL;      // 没拥有加特林却装备着它
    assert(!sg_snapshot_decode(buf, len, &back));

    assert(!sg_snapshot_decode(buf, 6, &back));
    assert(!sg_snapshot_decode(NULL, 7, &back));

    sg_snapshot_t bad = { .valid = false };
    assert(sg_snapshot_encode(&bad, buf) == 0);

    // 旧版 v1 断点(7 字节)必须还能读:升级固件不该把玩家已有的进度判成"没有存档"。
    uint8_t v1[7];
    v1[0] = 1;                    // 旧版本号
    v1[1] = 9;                    // 第 9 关
    v1[2] = 0x01; v1[3] = 0xF4;   // 500 元
    v1[4] = (1u << SG_WPN_PISTOL) | (1u << SG_WPN_RIFLE);
    v1[5] = SG_WPN_RIFLE;
    uint8_t sum = 0;
    for (int i = 0; i < 6; i++) sum = (uint8_t)(sum + v1[i]);
    v1[6] = sum;
    sg_snapshot_t old;
    assert(sg_snapshot_decode(v1, sizeof(v1), &old));
    assert(old.valid && old.level == 9 && old.money == 500);
    assert(old.equipped == SG_WPN_RIFLE);
    assert(old.kills == 0 && old.earned == 0);   // v1 没有成绩,从 0 起算

    // v2 的校验位在第 10 个字节;长度不够就退回 v1 判定,不能半个版本混着解。
    assert(!sg_snapshot_decode(buf, 9, &old));
    assert(!old.valid);
}

static void test_best_record_merge(void)
{
    sg_best_t best = { .valid = false };

    // 第一次结算没有可比的过去:三项直接立起来,算新纪录。
    assert(sg_best_merge(&best, 4, 20, 40));
    assert(best.valid && best.level == 4 && best.kills == 20 && best.earned == 40);

    // 之后只有"更高"才算刷新,三项各自取最大值。
    assert(!sg_best_merge(&best, 4, 19, 39));                 // 全部持平或更低
    assert(best.level == 4 && best.kills == 20 && best.earned == 40);
    assert(sg_best_merge(&best, 5, 3, 3));                    // 只有关卡更高
    assert(best.level == 5 && best.kills == 20 && best.earned == 40);
    assert(sg_best_merge(&best, 5, 999, 5));                  // 只有击杀更高
    assert(best.level == 5 && best.kills == 999 && best.earned == 40);
    assert(sg_best_merge(&best, 5, 999, 999));                // 只有金币更高
    assert(best.earned == 999);

    // 编码/解码:坏数据必须判"没有记录",而不是给出半截成绩。
    uint8_t bytes[SG_BEST_BYTES];
    assert(sg_best_encode(&best, bytes) == 7);
    sg_best_t back;
    assert(sg_best_decode(bytes, 7, &back));
    assert(back.valid && back.level == 5 && back.kills == 999 && back.earned == 999);

    sg_best_encode(&best, bytes);
    bytes[6] ^= 0xFF;
    assert(!sg_best_decode(bytes, 7, &back));
    assert(!back.valid);
    sg_best_encode(&best, bytes);
    bytes[0] = 42;
    assert(!sg_best_decode(bytes, 7, &back));
    assert(!sg_best_decode(bytes, 6, &back));
    sg_best_t empty = { .valid = false };
    assert(sg_best_encode(&empty, bytes) == 0);
}

static void test_retry_run_keeps_progress_resets_battle(void)
{
    sg_game_t g;
    sg_init(&g, 11, NULL);
    g.level = 12;
    g.money = 180;
    g.owned_mask = (1u << SG_WPN_PISTOL) | (1u << SG_WPN_AK47);
    g.equipped = SG_WPN_AK47;
    g.hp = 1;
    g.kills = 66;
    g.money_earned = 132;
    place(&g, SG_Z_NORMAL, 0, 200, 5);
    place_bullet(&g, 0, 190, 4, 340);
    g.phase = SG_PHASE_PLAY;

    // "下一局":金币、武器、关卡全部留着 —— 这一局赚的钱下一局照样能花。
    sg_retry_run(&g);
    assert(g.phase == SG_PHASE_PLAY);
    assert(g.level == 12 && g.money == 180);
    assert(g.owned_mask == ((1u << SG_WPN_PISTOL) | (1u << SG_WPN_AK47)));
    assert(g.equipped == SG_WPN_AK47);
    // 战场与成绩清零:血回满、僵尸子弹清空、击杀与累计金币重算。
    assert(g.hp == SG_HP_MAX);
    assert(g.kills == 0 && g.money_earned == 0);
    assert(sg_alive_count(&g) == 0);
    assert(g.over_cause == SG_OVER_NONE && !g.paused && !g.save_dirty);

    // 主页"新游戏"才是真的从头开始:关卡归 1、金币清零、只留手枪。
    sg_new_game(&g);
    assert(g.level == 1 && g.money == 0);
    assert(g.owned_mask == (1u << SG_WPN_PISTOL) && g.equipped == SG_WPN_PISTOL);
}

int main(void)
{
    test_geometry();
    test_weapon_table_is_the_user_spec();
    test_zombie_table_is_the_user_spec();
    test_difficulty_ladder();
    test_hp_ramp_only_goes_up();
    test_init_and_new_game();
    test_lane_and_shop_navigation();
    test_purchase_equip_and_deny();
    test_money_caps_and_rewards();
    test_shots_to_kill_match_the_user_numbers();
    test_bullet_only_hits_its_own_lane();
    test_collision_costs_one_hp();
    test_home_breach_ends_the_run();
    test_home_breach_ignores_invulnerability();
    test_barrel_and_card_tables();
    test_barrel_costs_two_hp_and_cannot_be_shot();
    test_barrel_arrives_on_its_own_clock();
    test_cards_drift_and_expire();
    test_fire_card_doubles_damage_for_twenty_seconds();
    test_heal_card_restores_one_hp_without_overheal();
    test_ten_kill_streak_guarantees_a_card();
    test_streak_breaks_when_hurt();
    test_retry_run_clears_barrels_and_cards();
    test_drops_and_barrels_are_reproducible();
    test_run_score_counts_earned_not_wallet();
    test_game_over_and_pause();
    test_wave_clears_and_levels_up();
    test_levelup_countdown_with_the_real_33ms_tick();
    test_spawns_respect_wave_and_screen_cap();
    test_spawn_is_reproducible_from_seed();
    test_dt_clamping();
    test_snapshot_codec();
    test_best_record_merge();
    test_retry_run_keeps_progress_resets_battle();
    printf("shooter_game: all host tests passed\n");
    return 0;
}
