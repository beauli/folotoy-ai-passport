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
    assert(normal->hp == 5);
    assert(normal->reward == 2);            // 杀一只普通僵尸 +2 元
    assert(giant->hp == 10);                // 巨人 10 格血
    assert(giant->reward == 5);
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

    // 用户规则:血量固定,难度只靠刷怪密度、速度和巨人概率拉开,不再靠血条。
    assert(sg_zombie_hp(SG_Z_NORMAL) == 5);
    assert(sg_zombie_hp(SG_Z_GIANT) == 10);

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
    // 用户规则:手枪 1 伤打 5 血要 5 发,步枪 3 发,AK 2 发,机枪与加特林各 1 发。
    // 血量固定之后这几发在哪一关都一样;巨人的两行同时钉住机枪是 5 伤而不是 10。
    struct { sg_weapon_t wpn; sg_zombie_type_t type; uint8_t shots; } cases[] = {
        { SG_WPN_PISTOL,  SG_Z_NORMAL, 5 },
        { SG_WPN_RIFLE,   SG_Z_NORMAL, 3 },
        { SG_WPN_AK47,    SG_Z_NORMAL, 2 },
        { SG_WPN_MG,      SG_Z_NORMAL, 1 },
        { SG_WPN_GATLING, SG_Z_NORMAL, 1 },
        { SG_WPN_MG,      SG_Z_GIANT,  2 },
        { SG_WPN_GATLING, SG_Z_GIANT,  1 },
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        sg_game_t g;
        sg_init(&g, 1000, NULL);
        block_spawns(&g);
        g.equipped = cases[i].wpn;
        g.reload_ms = 1;
        g.lane = 1;

        sg_zombie_t *z = place(&g, cases[i].type, 1, 250,
                               sg_zombie_hp(cases[i].type));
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
        assert(g.money == sg_zombie_info(cases[i].type)->reward);   // 打死一只只付一次钱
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

static void test_run_score_counts_earned_not_wallet(void)
{
    sg_game_t g;
    sg_init(&g, 5, NULL);
    block_spawns(&g);

    // 打死一只普通僵尸:+2 元进钱包,同时 +2 元进成绩。
    sg_zombie_t *z = place(&g, SG_Z_NORMAL, 1, 200, 1);
    z->speed = 0;
    sg_bullet_t *b = place_bullet(&g, 1, 198, 1, 260);
    b->x = z->x - SG_PX_TO_POS(2);
    frames(&g, 4, 10);
    assert(!z->alive);
    assert(g.kills == 1);
    assert(g.money == 2);
    assert(g.money_earned == 2);

    // 花钱买枪:钱包瘦了,成绩不变 —— "累计金币"记的是赚到过多少,不是还剩多少。
    g.focus = SG_FOCUS_SHOP;
    g.shop_cursor = SG_WPN_RIFLE;
    g.money = 60;
    const uint16_t earned_before = g.money_earned;
    assert(sg_press_ok(&g));                        // 步枪 50 元
    assert(g.money == 10);
    assert(g.money_earned == earned_before);

    // 巨人僵尸 +5 元:钱包和成绩一起涨。
    block_spawns(&g);
    z = place(&g, SG_Z_GIANT, 0, 100, 1);
    z->speed = 0;
    b = place_bullet(&g, 0, 98, 1, 260);
    b->x = z->x - SG_PX_TO_POS(2);
    frames(&g, 4, 10);
    assert(!z->alive);
    assert(g.money == 15);
    assert(g.money_earned == (uint16_t)(earned_before + 5));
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
    test_init_and_new_game();
    test_lane_and_shop_navigation();
    test_purchase_equip_and_deny();
    test_money_caps_and_rewards();
    test_shots_to_kill_match_the_user_numbers();
    test_bullet_only_hits_its_own_lane();
    test_collision_costs_one_hp();
    test_home_breach_ends_the_run();
    test_home_breach_ignores_invulnerability();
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
