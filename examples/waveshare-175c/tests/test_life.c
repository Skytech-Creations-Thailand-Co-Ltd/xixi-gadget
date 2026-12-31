/*
 * test_life.c — xixi 養成引擎 v1.0 單元測試
 *
 * 覆蓋: 破殼 / 3餐 / 死亡 / 日界 / 滿分 / 任務 / 進化 / 重生
 *       + 飢餓速率、分支性格、禮物解鎖、連續日禮盒、夜睡、餓叫/自主小動靜
 *
 * 編譯: clang -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined \
 *              -g -O1 -o test_life test_life.c
 */
#include <stdio.h>
#include <string.h>

#include "life.h"

static int g_checks = 0;
static int g_fails = 0;
static const char *g_case = "";

#define CHECK(cond, ...)                                                      \
    do {                                                                      \
        g_checks++;                                                           \
        if (!(cond)) {                                                        \
            g_fails++;                                                        \
            printf("  FAIL [%s] %s:%d: ", g_case, __FILE__, __LINE__);        \
            printf(__VA_ARGS__);                                              \
            printf("\n");                                                     \
        }                                                                     \
    } while (0)

static void case_begin(const char *name)
{
    g_case = name;
    printf("- %s\n", name);
}

/* 摸夠 XP 破殼 (8 次摸頭 = 2+5 首次獎勵 + 7*2 = 21 XP) */
static void hatch(life_t *l)
{
    for (int i = 0; i < 8; i++) { life_act(l, LIFE_ACT_PAT); }
}

/* ------------------------------------------------------------------ */
static void test_init(void)
{
    case_begin("init 初始狀態");
    life_t l;
    life_init(&l);
    CHECK(l.day == 1, "day=%d", l.day);
    CHECK(l.stage == LIFE_STAGE_EGG, "stage=%d", l.stage);
    CHECK(l.generation == 1, "generation=%d", l.generation);
    CHECK(l.xp == 0 && l.today == 0, "xp=%d today=%d", l.xp, l.today);
    CHECK(l.food == 100.0f, "food=%f", (double)l.food);
    CHECK(l.zero_min == 0 && l.dead == 0 && l.ill == 0, "life state");
    CHECK(l.branch == LIFE_BRANCH_NONE, "branch=%d", l.branch);
    CHECK(l.gifts == 0, "gifts=%d", l.gifts);
    CHECK(l.streak == 0 && l.done == 0, "streak/done");
    CHECK(l.sleep_start == 23 && l.sleep_end == 7, "sleep window %d-%d",
          l.sleep_start, l.sleep_end);
    CHECK(l.minute == 0, "minute=%d", l.minute);
    CHECK(l.muted == 0, "muted");
}

/* 破殼: 蛋期不消耗, 20 XP 後升 BB */
static void test_hatch(void)
{
    case_begin("hatch 破殼");
    life_t l;
    life_init(&l);
    life_tick(&l, 30);
    CHECK(l.food == 100.0f, "蛋唔會餓死 food=%f", (double)l.food);
    CHECK(l.stage == LIFE_STAGE_EGG, "仍然係蛋 stage=%d", l.stage);
    CHECK(l.egg_phase >= 1, "蛋狀態 phase=%d (egg_min=%d)", l.egg_phase, l.egg_min);

    hatch(&l);
    CHECK(l.stage == LIFE_STAGE_BB, "破殼 stage=%d", l.stage);
    CHECK(l.xp >= 20, "xp=%d", l.xp);
    CHECK(l.ev_hatch == 1, "ev_hatch=%d", l.ev_hatch);
    CHECK(l.top_stage == LIFE_STAGE_BB, "top_stage=%d", l.top_stage);
    CHECK(l.egg_wobble == 1, "首次摸蛋搖動");
}

/* 3餐: 餵食生效, 上限 100 冇溢出 */
static void test_meals(void)
{
    case_begin("meals 三餐/餵食上限");
    life_t l;
    life_init(&l);
    hatch(&l);
    CHECK(l.stage == LIFE_STAGE_BB, "hatched stage=%d", l.stage);

    life_rollover(&l); l.first_done=1;  /* exclude hatching actions and daily bonus */
    l.minute = 720;                       /* 12:00 清醒 */
    life_tick(&l, 600);                   /* 10 小時清醒 -> -50 點 */
    CHECK(l.food > 49.0f && l.food < 51.0f, "food=%f", (double)l.food);

    life_act(&l, LIFE_ACT_PAT);           /* +3 */
    life_act(&l, LIFE_ACT_BELLY);         /* +2 */
    life_act(&l, LIFE_ACT_TALK);          /* +10 */
    CHECK(l.feed == 3, "feed count=%d", l.feed);
    CHECK(l.food > 64.0f && l.food < 66.0f, "food=%f", (double)l.food);
    CHECK(l.pat == 1 && l.belly == 1 && l.talk == 1, "counters pat=%d belly=%d talk=%d",
          l.pat, l.belly, l.talk);

    for (int i = 0; i < 10; i++) { life_act(&l, LIFE_ACT_SENT); }
    CHECK(l.food == 100.0f, "飽食上限 100 food=%f", (double)l.food);
}

/* 飢餓速率: 清醒 -5/小時, 夜睡 -1/小時 */
static void test_hunger_rate(void)
{
    case_begin("hunger 飢餓速率");
    life_t l;
    life_init(&l);
    hatch(&l);

    l.minute = 720;                       /* 12:00 */
    life_tick(&l, 60);
    CHECK(l.food > 94.9f && l.food < 95.1f, "清醒 1h -> food=%f", (double)l.food);

    l.minute = 1380;                      /* 23:00 */
    life_tick(&l, 60);
    CHECK(l.food > 93.9f && l.food < 94.1f, "夜睡 1h -> food=%f", (double)l.food);
}

/* 死亡: game.md §08 平衡校對時間線 */
static void test_death(void)
{
    case_begin("death 生病/危急/離世");
    life_t l;
    life_init(&l);
    hatch(&l);
    l.minute = 420;                       /* 第 1 日 07:00 滿飽食破殼 */

    life_tick(&l, 1584);                  /* 26h24m -> 第 2 日 09:24 歸零 */
    CHECK(l.food == 0.0f, "food=%f", (double)l.food);
    CHECK(l.zero_min == 0, "zero_min=%d", l.zero_min);
    CHECK(l.dead == 0 && l.ill == 0, "未死/未病 ill=%d", l.ill);

    life_tick(&l, 1440);                  /* 第 3 日 09:24 生病 */
    CHECK(l.ill == 1, "ill=%d", l.ill);
    CHECK(l.day == 3, "day=%d", l.day);

    life_tick(&l, 1440);                  /* 第 4 日 09:24 危急 */
    CHECK(l.ill == 2, "ill=%d", l.ill);
    CHECK(l.dead == 0, "未死");

    life_tick(&l, 1440);                  /* 第 5 日 09:24 離世 */
    CHECK(l.dead == 1, "dead=%d", l.dead);
    CHECK(l.hist_count == 1, "紀念卡數=%d", l.hist_count);
    CHECK(l.hist_gen[0] == 1, "紀念卡世代=%d", l.hist_gen[0]);
    CHECK(l.hist_age[0] == l.day, "紀念卡日齡=%d (day=%d)", l.hist_age[0], l.day);
    CHECK(l.hist_xp[0] == l.xp, "紀念卡總分=%d (xp=%d)", l.hist_xp[0], l.xp);
    CHECK(l.hist_stage[0] == l.top_stage, "紀念卡最高階段=%d", l.hist_stage[0]);

    /* 離世後唔計分 */
    int xp_before = l.xp;
    life_act(&l, LIFE_ACT_TALK);
    CHECK(l.xp == xp_before, "離世後唔計分 xp=%d", l.xp);
}

/* 日界: 每日重置, 養成日另計, 連續日 */
static void test_day_rollover(void)
{
    case_begin("rollover 日界重置");
    life_t l;
    life_init(&l);
    life_act(&l, LIFE_ACT_PAT);           /* today=7 (2+5) */
    CHECK(l.today == 7, "today=%d", l.today);
    CHECK(l.pat == 1 && l.feed == 1, "pat=%d feed=%d", l.pat, l.feed);

    l.minute = 1435;                      /* 23:55 */
    life_tick(&l, 10);                    /* 跨午夜 */
    CHECK(l.minute == 5, "minute=%d", l.minute);
    CHECK(l.today == 0, "today reset=%d", l.today);
    CHECK(l.pat == 0 && l.feed == 0 && l.talk == 0 && l.key == 0,
          "counters not reset pat=%d feed=%d", l.pat, l.feed);
    CHECK(l.first_done == 0, "首次獎勵未重置");
    CHECK(l.done == 0, "任務未重置");
    CHECK(l.xp == 7, "本世分數保留 xp=%d", l.xp);
    CHECK(l.day == 1, "養成日另計 day=%d", l.day);
    CHECK(l.streak == 1, "streak=%d", l.streak);

    l.minute = 1435;
    life_tick(&l, 10);                    /* 冇互動嘅一日 */
    CHECK(l.streak == 0, "漏一日 streak=%d", l.streak);

    life_t m;
    life_init(&m);
    life_tick(&m, 1440);
    CHECK(m.day == 2, "24h 開機 -> 養成日 %d", m.day);
}

/* 滿分: 每日 150 XP 上限 + 煙火門檻 */
static void test_daily_cap(void)
{
    case_begin("cap 每日 XP 上限/煙火");
    life_t l;
    life_init(&l);
    l.today = 99; l.xp = 99; l.first_done = 1;
    life_act(&l, LIFE_ACT_TALK);          /* +5 -> 104 */
    CHECK(l.today == 104, "today=%d", l.today);
    CHECK(l.fw_small == 1 && l.fw_large == 0, "只放小煙花 small=%d large=%d",
          l.fw_small, l.fw_large);
    CHECK(l.ev_fw == 1, "ev_fw=%d", l.ev_fw);

    life_t m;
    life_init(&m);
    m.today = 149; m.xp = 149; m.first_done = 1;
    life_act(&m, LIFE_ACT_TALK);          /* 實得 1 */
    CHECK(m.today == 150, "today=%d", m.today);
    CHECK(m.xp == 150, "xp=%d", m.xp);
    CHECK(m.fw_large == 1 && m.fw_small == 0, "只放大煙花 small=%d large=%d",
          m.fw_small, m.fw_large);

    /* 滿分後可以餵 */
    m.food = 50.0f;
    float before = m.food;
    life_act(&m, LIFE_ACT_PAT);
    CHECK(m.today == 150 && m.xp == 150, "XP 唔再加 today=%d xp=%d", m.today, m.xp);
    CHECK(m.food > before, "滿分後仍然餵食 food %f -> %f",
          (double)before, (double)m.food);

    /* 真實路徑: 升過 100 只放一次小煙花 */
    life_t p;
    life_init(&p);
    while (p.today < 100) { life_act(&p, LIFE_ACT_TALK); }
    CHECK(p.fw_small == 1 && p.fw_large == 0, "small=%d large=%d", p.fw_small, p.fw_large);
    while (p.today < 150) { life_act(&p, LIFE_ACT_TALK); }
    CHECK(p.today == 150, "today=%d", p.today);
    CHECK(p.fw_large == 1, "large=%d", p.fw_large);
}

/* 任務: 摸頭兩次 + 餵食三次 + 對話/句子一次 (兩次按鍵可代替) */
static void test_daily_task(void)
{
    case_begin("task 每日任務");
    life_t l;
    life_init(&l);
    hatch(&l);                            /* xp=21, pat=8, feed=8 */
    CHECK(l.done == 0, "未完成 done=%d", l.done);
    life_act(&l, LIFE_ACT_TALK);          /* 第三項: 傾計一次 */
    CHECK(l.done == 1, "任務未完成 done=%d", l.done);
    CHECK(l.xp == 46, "xp=%d (21 + 5 + 20)", l.xp);
    CHECK(l.task_paid == 1, "task_paid=%d", l.task_paid);

    /* 按鍵代替第三項 */
    life_t k;
    life_init(&k);
    life_act(&k, LIFE_ACT_PAT);
    life_act(&k, LIFE_ACT_PAT);           /* 摸頭兩次 */
    life_act(&k, LIFE_ACT_BELLY);         /* 餵食三次 */
    CHECK(k.done == 0, "未夠第三項 done=%d", k.done);
    life_act(&k, LIFE_ACT_KEY);           /* 第一次按鍵 */
    CHECK(k.done == 0, "一次按鍵唔夠 done=%d", k.done);
    life_act(&k, LIFE_ACT_KEY);           /* 兩次按鍵練習 */
    CHECK(k.done == 1, "按鍵代替未生效 done=%d", k.done);
}

/* 進化: 日數 + XP 兩條件, 病危期間唔進化, 康復後補發 */
static void test_evolution(void)
{
    case_begin("evolve 進化");
    life_t l;
    life_init(&l);
    hatch(&l);
    l.xp = 250;                          /* XP 夠, 日數唔夠 */
    life_act(&l, LIFE_ACT_TALK);
    CHECK(l.stage == LIFE_STAGE_BB, "日數未到唔升 stage=%d", l.stage);

    l.day = 3;
    life_act(&l, LIFE_ACT_TALK);
    CHECK(l.stage == LIFE_STAGE_CHILD, "stage=%d", l.stage);
    CHECK(l.top_stage == LIFE_STAGE_CHILD, "top_stage=%d", l.top_stage);

    /* 病危期間先處理救援: 零飽食 24h -> 生病, 養成日 2 */
    life_t m;
    life_init(&m);
    hatch(&m);
    m.xp = 250;
    m.food = 0.0f;                       /* 歸零 */
    m.minute = 720;
    life_tick(&m, 1440);                 /* uptime 1440 -> 養成日 2 */
    CHECK(m.ill == 1, "應該生病 ill=%d", m.ill);
    CHECK(m.day == 2, "day=%d", m.day);
    CHECK(m.stage == LIFE_STAGE_BB, "病中唔進化 stage=%d", m.stage);
    life_act(&m, LIFE_ACT_TALK);          /* 餵食脫險 */
    CHECK(m.ill == 0, "未脫險 ill=%d", m.ill);
    CHECK(m.stage == LIFE_STAGE_TODDLER, "康復後補發進化 stage=%d", m.stage);

    /* 特別形態鎖定分支 */
    life_t s;
    life_init(&s);
    hatch(&s);
    s.xp = 5000; s.day = 60;
    life_act(&s, LIFE_ACT_TALK);
    CHECK(s.stage == LIFE_STAGE_SPECIAL, "stage=%d", s.stage);
    CHECK(s.branch_locked == 1, "branch 未鎖 %d", s.branch_locked);
}

/* 重生: 迎接下一代 */
static void test_restart(void)
{
    case_begin("restart 重生");
    life_t l;
    life_init(&l);
    hatch(&l);                            /* 今日已領首次互動獎勵 */
    CHECK(l.first_done == 1, "首次獎勵未領 first_done=%d", l.first_done);

    /* 同一本地日內離世 (唔跨午夜, 方便驗證同日獎勵唔會重領) */
    l.minute = 100;
    l.food = 0.0f;
    l.zero_min = LIFE_DEATH_MIN - 1;
    life_tick(&l, 1);
    CHECK(l.dead == 1, "dead=%d", l.dead);
    int xp_at_death = l.xp;

    life_restart(&l);
    CHECK(l.dead == 0 && l.ill == 0, "未復活 dead=%d ill=%d", l.dead, l.ill);
    CHECK(l.generation == 2, "generation=%d", l.generation);
    CHECK(l.stage == LIFE_STAGE_EGG, "由蛋開始 stage=%d", l.stage);
    CHECK(l.day == 1, "day=%d", l.day);
    CHECK(l.xp == 0, "今世分數已清 xp=%d", l.xp);
    CHECK(l.gifts == 0 && l.gift_mask == 0, "物品已清 gifts=%d", l.gifts);
    CHECK(l.branch == LIFE_BRANCH_NONE && l.branch_locked == 0, "性格已清 branch=%d", l.branch);
    CHECK(l.food == 100.0f, "food=%f", (double)l.food);
    CHECK(l.hist_count == 1 && l.hist_xp[0] == xp_at_death,
          "歷代紀念卡保留 count=%d xp=%d", l.hist_count, l.hist_xp[0]);
    CHECK(l.hist_age[0] == 1, "紀念卡日齡=%d", l.hist_age[0]);

    /* 新一代唔可以重領同日已發嘅每日獎勵 */
    CHECK(l.first_done == 1, "同日首次獎勵保留 first_done=%d", l.first_done);
    life_act(&l, LIFE_ACT_PAT);
    CHECK(l.xp == 2, "新一代冇首次獎勵 xp=%d", l.xp);

    /* 每日 XP 上限跨代保留 */
    life_t c;
    life_init(&c);
    hatch(&c);
    c.today = 149;
    c.minute = 100;
    c.food = 0.0f;
    c.zero_min = LIFE_DEATH_MIN - 1;
    life_tick(&c, 1);
    life_restart(&c);
    life_act(&c, LIFE_ACT_PAT);
    CHECK(c.today == 150, "每日上限跨代保留 today=%d", c.today);

    /* 未死唔可以重生 */
    life_t a;
    life_init(&a);
    life_restart(&a);
    CHECK(a.generation == 1 && a.dead == 0, "未死重生成無效 gen=%d", a.generation);
}

/* 隱藏性格分支 */
static void test_branch(void)
{
    case_begin("branch 隱藏性格");
    life_t l;
    life_init(&l);
    for (int i = 0; i < 10; i++) { life_act(&l, LIFE_ACT_PAT); }
    CHECK(l.branch == LIFE_BRANCH_CLING, "觸摸滿值 -> 黐人 branch=%d", l.branch);

    l.minute = 1435;
    life_tick(&l, 10);                    /* 跨日 */
    for (int i = 0; i < 5; i++) { life_act(&l, LIFE_ACT_TALK); }
    CHECK(l.branch == LIFE_BRANCH_TALK, "同分取最近 -> 健談 branch=%d", l.branch);

    life_t s;
    life_init(&s);
    for (int i = 0; i < 3; i++) { life_act(&s, LIFE_ACT_SENT); }
    CHECK(s.branch == LIFE_BRANCH_SMART, "句子滿值 -> 聰明 branch=%d", s.branch);

    life_t z;
    life_init(&z);
    life_act(&z, LIFE_ACT_KEY);           /* 一次按鍵: 三個比例都係 0 */
    CHECK(z.branch == LIFE_BRANCH_NONE, "全零 -> 中性 branch=%d", z.branch);
}

/* 禮物解鎖 + 連續 7 日禮盒 */
static void test_gifts(void)
{
    case_begin("gifts 禮物/連續日");
    life_t l;
    life_init(&l);
    l.xp = 49; l.first_done = 1;
    life_act(&l, LIFE_ACT_TALK);          /* xp -> 54, 跨過 50 */
    CHECK(l.gifts == 1, "gifts=%d", l.gifts);
    CHECK(l.ev_unlock == 1, "ev_unlock=%d", l.ev_unlock);
    life_act(&l, LIFE_ACT_TALK);          /* xp -> 59 */
    CHECK(l.gifts == 1, "重複唔再加 gifts=%d", l.gifts);
    l.xp = 100;
    life_act(&l, LIFE_ACT_TALK);
    CHECK(l.gifts == 2, "gifts=%d", l.gifts);

    life_t g;
    life_init(&g);
    for (int d = 0; d < 7; d++) {
        life_act(&g, LIFE_ACT_TALK);
        g.minute = 1435;
        life_tick(&g, 10);                /* 跨午夜 */
    }
    CHECK(g.streak == 7, "streak=%d", g.streak);
    CHECK(g.ev_giftbox == 1, "禮盒 ev_giftbox=%d", g.ev_giftbox);
    g.minute = 1435;
    life_tick(&g, 10);                    /* 冇互動嘅一日 */
    CHECK(g.streak == 0, "漏一日 streak=%d", g.streak);
}

/* 夜睡時段 */
static void test_sleep(void)
{
    case_begin("sleep 夜睡時段");
    life_t l;
    life_init(&l);
    l.minute = 1380; CHECK(life_sleeping(&l), "23:00 應該瞓緊");
    l.minute = 60;   CHECK(life_sleeping(&l), "01:00 應該瞓緊");
    l.minute = 419;  CHECK(life_sleeping(&l), "06:59 應該瞓緊");
    l.minute = 420;  CHECK(!life_sleeping(&l), "07:00 應該醒");
    l.minute = 1379; CHECK(!life_sleeping(&l), "22:59 應該醒");
    l.minute = 1380; l.awake = 1;
    CHECK(!life_sleeping(&l), "PTT 喚醒後唔算瞓");
}

/* 餓叫 / 自主小動靜 */
static void test_cry_idle(void)
{
    case_begin("cry/idle 餓叫/自主小動靜");
    life_t l;
    life_init(&l);
    hatch(&l);
    l.food = 30.0f;
    l.minute = 720;
    life_tick(&l, 1);
    CHECK(l.ev_cry == 1, "餓叫 ev_cry=%d", l.ev_cry);
    CHECK(l.snd_cry == 1, "餓叫短音 snd_cry=%d", l.snd_cry);
    CHECK(l.cry_today == 1, "cry_today=%d", l.cry_today);

    l.ev_cry = 0; l.snd_cry = 0;
    life_tick(&l, 60);                    /* 3 小時內唔再叫 */
    CHECK(l.ev_cry == 0, "太密餓叫 ev_cry=%d", l.ev_cry);

    l.minute = 720; life_tick(&l, 180);
    CHECK(l.ev_cry == 1, "3 小時後可以再叫 ev_cry=%d", l.ev_cry);
    l.ev_cry = 0;
    l.minute = 720; life_tick(&l, 180);
    CHECK(l.ev_cry == 1, "第二次 ev_cry=%d", l.ev_cry);
    l.ev_cry = 0;
    l.minute = 720; life_tick(&l, 180);
    CHECK(l.ev_cry == 0, "每日最多 3 次 ev_cry=%d", l.ev_cry);
    CHECK(l.cry_today == 3, "cry_today=%d", l.cry_today);

    /* 靜音 */
    life_t m;
    life_init(&m);
    hatch(&m);
    m.food = 30.0f; m.minute = 720; m.muted = 1;
    life_tick(&m, 1);
    CHECK(m.ev_cry == 1, "靜音都要有視覺提示 ev_cry=%d", m.ev_cry);
    CHECK(m.snd_cry == 0, "靜音唔出聲 snd_cry=%d", m.snd_cry);

    /* 自主小動靜: 每日最多 2 次, 與餓提示相隔 1 小時 */
    life_t i2;
    life_init(&i2);
    i2.minute = 720;                      /* 醒住先做 */
    life_tick(&i2, 240);                  /* uptime 240 */
    CHECK(i2.ev_idle == 1, "自主小動靜 ev_idle=%d", i2.ev_idle);
    i2.ev_idle = 0;
    life_tick(&i2, 60);
    CHECK(i2.ev_idle == 0, "未夠 4 小時唔做 ev_idle=%d", i2.ev_idle);

    life_t i3;
    life_init(&i3);
    hatch(&i3);
    i3.minute = 720;
    life_tick(&i3, 240);                  /* uptime 240 */
    i3.ev_idle = 0;
    i3.food = 30.0f;
    life_tick(&i3, 1);                    /* uptime 241: 餓叫 */
    CHECK(i3.ev_cry == 1, "餓叫 ev_cry=%d", i3.ev_cry);
    i3.last_idle_min = (int)i3.uptime_min - LIFE_IDLE_GAP_MIN;      /* 241-240 */
    i3.ev_idle = 0;
    life_tick(&i3, 1);                    /* uptime 242 */
    CHECK(i3.ev_idle == 0, "餓提示 1 小時內唔做 ev_idle=%d", i3.ev_idle);
    i3.last_cry_min = (int)i3.uptime_min - LIFE_IDLE_CRY_GAP_MIN;  /* 242-60 */
    i3.ev_idle = 0;
    life_tick(&i3, 1);                    /* uptime 243 */
    CHECK(i3.ev_idle == 1, "離開餓提示 1 小時可以做 ev_idle=%d", i3.ev_idle);
}

/* 日常彩蛋 (第 1-7 日首次互動) */
static void test_egg_bonus(void)
{
    case_begin("egg 日常彩蛋");
    life_t l;
    life_init(&l);
    life_act(&l, LIFE_ACT_PAT);
    CHECK(l.egg_bonus == 1, "第 1 日彩蛋=%d", l.egg_bonus);
    life_act(&l, LIFE_ACT_PAT);
    CHECK(l.egg_bonus == 1, "同日只出一次=%d", l.egg_bonus);
}

/* ------------------------------------------------------------------ */
int main(void)
{
    printf("xixi life engine v1.0 — unit tests\n");
    printf("===================================\n");

    test_init();
    test_hatch();
    test_meals();
    test_hunger_rate();
    test_death();
    test_day_rollover();
    test_daily_cap();
    test_daily_task();
    test_evolution();
    test_restart();
    test_branch();
    test_gifts();
    test_sleep();
    test_cry_idle();
    test_egg_bonus();

    printf("===================================\n");
    printf("checks: %d, failures: %d\n", g_checks, g_fails);
    return (g_fails == 0) ? 0 : 1;
}
