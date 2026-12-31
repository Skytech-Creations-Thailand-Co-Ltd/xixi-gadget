/*
 * life.h — xixi 養成引擎 v1.0
 *
 * 來源: game.md「xixi 伴我成長 · 遊戲規則 1.0」
 *
 * 特性: header-only / C11 static inline / 無 heap / 無 ESP-IDF 依賴
 *       飽食度用 1/60 點整數結算 (game.md §08), food 欄位為 0..100 浮點視圖
 *
 * 引擎負責: 計分、限額、餵食、飢餓、生病/危急/死亡、每日重置、進化、分支性格、禮物
 * 外部負責: 時間校準/本地日期、存檔、顯示、音效播放、互動冷卻
 *           (摸頭/肚 10 秒、指定按鍵 5 分鐘、指定句子 — 引擎唔會重複計冷卻內的互動)
 *
 * 事件旗標 (ev_*, snd_*, egg_bonus) 為 latch: 外部層讀取後自行清零。
 */
#ifndef LIFE_H
#define LIFE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------------------------------------------ */
/* 常數                                                                */
/* ------------------------------------------------------------------ */

enum {                                  /* 階段 0..7 */
    LIFE_STAGE_EGG     = 0,             /* 蛋 */
    LIFE_STAGE_BB      = 1,             /* BB */
    LIFE_STAGE_TODDLER = 2,             /* 幼兒 */
    LIFE_STAGE_CHILD   = 3,             /* 幼年 */
    LIFE_STAGE_KID     = 4,             /* 小童 */
    LIFE_STAGE_TEEN    = 5,             /* 少年 */
    LIFE_STAGE_ADULT   = 6,             /* 成年 */
    LIFE_STAGE_SPECIAL = 7,             /* 特別形態 */
    LIFE_STAGE_COUNT   = 8
};

enum {                                  /* action 參數 */
    LIFE_ACT_PAT   = 0,                 /* 摸頭／摸蛋 */
    LIFE_ACT_BELLY = 1,                 /* 撳肚仔 */
    LIFE_ACT_KEY   = 2,                 /* 指定按鍵 */
    LIFE_ACT_TALK  = 3,                 /* 同 Agent 傾計 */
    LIFE_ACT_SENT  = 4                  /* 指定句子 */
};

enum {                                  /* 隱藏性格分支 */
    LIFE_BRANCH_NONE  = 0,              /* 中性 */
    LIFE_BRANCH_TALK  = 1,              /* 健談 (傾計) */
    LIFE_BRANCH_CLING = 2,              /* 黐人 (觸摸) */
    LIFE_BRANCH_SMART = 3               /* 聰明 (指定句子) */
};

enum {                                  /* 飽食度分級 */
    LIFE_TIER_EMPTY  = 0,               /* 0 */
    LIFE_TIER_WEAK   = 1,               /* >0, <20 */
    LIFE_TIER_HUNGRY = 2,               /* 20-39 */
    LIFE_TIER_HINT   = 3,               /* 40-59 */
    LIFE_TIER_NORMAL = 4,               /* 60-79 */
    LIFE_TIER_FULL   = 5                /* 80-100 */
};

#define LIFE_DAILY_TOUCH_XP_MAX  10     /* 每日頭 10 次觸摸有 XP */
#define LIFE_DAILY_KEY_XP_MAX    5      /* 每日頭 5 次按鍵練習有 XP */
#define LIFE_DAILY_SENT_XP_MAX   3      /* 每日頭 3 次指定句子有 XP */
#define LIFE_DAILY_XP_CAP        150    /* 每日 XP 上限 */

#define LIFE_ILL_MIN             1440   /* 零飽食 24h -> 生病 */
#define LIFE_CRIT_MIN            2880   /* 零飽食 48h -> 危急 */
#define LIFE_DEATH_MIN           4320   /* 零飽食 72h -> 離世 */

#define LIFE_CRY_PER_DAY         3      /* 每日最多餓叫 3 次 */
#define LIFE_CRY_GAP_MIN         180    /* 餓叫最少隔 3 小時 */
#define LIFE_IDLE_PER_DAY        2      /* 每日最多自主小動靜 2 次 */
#define LIFE_IDLE_GAP_MIN        240    /* 自主小動靜間隔 */
#define LIFE_IDLE_CRY_GAP_MIN    60     /* 自主小動靜最少隔餓提示 1 小時 */
#define LIFE_BOWL_MARK           70     /* 跌到 70 望一望食物碗 */
#define LIFE_STREAK_GIFT         7      /* 連續 7 日送禮盒 */
#define LIFE_HIST_MAX            16     /* 歷代紀念卡上限 */
#define LIFE_FOOD_SCALE          60     /* 飽食度 1/60 點單位 */
#define LIFE_FOOD_MAX            6000   /* 100 點 = 6000 單位 */

/* ------------------------------------------------------------------ */
/* 狀態                                                                */
/* ------------------------------------------------------------------ */
typedef struct {
    /* ===== 必備欄位 (API 契約) ===== */
    int   day;            /* 養成日, 1 起 (每累積 24h 開機時間 +1) */
    int   stage;          /* 0..7 */
    int   xp;             /* 本世累積 XP */
    int   today;          /* 今日 XP (每日 150 上限) */
    float food;           /* 0..100 飽食度 */
    int   zero_min;       /* 連續零飽食分鐘 */
    int   dead;           /* 1 = 已離世 */
    int   generation;     /* 世代, 1 起 */
    int   branch;         /* 0 中性 / 1 健談 / 2 黐人 / 3 聰明 */
    int   pat;            /* 今日摸頭次數 */
    int   feed;           /* 今日餵食次數 */
    int   talk;           /* 今日傾計次數 */
    int   key;            /* 今日按鍵練習次數 */
    int   done;           /* 今日任務完成 */
    int   streak;         /* 連續有有效互動嘅日數 */
    int   gifts;          /* 已解鎖禮物數 (0..8) */
    int   gift_mask;      /* 已解鎖禮物位圖 (bit0..bit7) */
    int   sleep_start;    /* 夜睡開始 0..23 (預設 23) */
    int   sleep_end;      /* 夜睡結束 0..23 (預設 7) */
    int   muted;          /* 靜音 */
    int   minute;         /* 0..1439 本地分鐘 */

    /* ===== 追加欄位 ===== */
    int   food_x;         /* 飽食度真值 (1/60 點, 0..6000) */
    int   ill;            /* 0 健康 / 1 生病 / 2 危急 */
    int   top_stage;      /* 本世最高階段 */
    int   belly;          /* 今日摸肚次數 */
    int   touch;          /* 今日觸摸次數 (pat + belly) */
    int   sent;           /* 今日指定句子次數 */
    int   first_done;     /* 今日首次互動獎勵已領 */
    int   task_paid;      /* 今日任務獎勵已領 (跨代保留) */
    int   fw_small;       /* 今日小煙花已放 */
    int   fw_large;       /* 今日大型煙花已放 */
    int   cry_today;      /* 今日餓叫次數 */
    int   idle_today;     /* 今日自主小動靜次數 */
    int   had_today;      /* 今日有有效互動 */
    int   awake;          /* 1 = 被 PTT 喚醒 (外部設定) */
    int   quiet;          /* 1 = 收音/會議/耳機等外部靜音場合 */
    int   month;          /* 外部設定: 本地月 1..12 */
    int   dom;            /* 外部設定: 本地日 1..31 */
    int   year, hatch_year;
    int   date_ok;        /* 外部設定: 有可靠本地日期 */
    int   tier;           /* 飽食度分級 (見 LIFE_TIER_*) */
    int   ev_cry;         /* 餓叫事件 */
    int   ev_idle;        /* 自主小動靜事件 */
    int   ev_bowl;        /* 跌到 70 望食物碗事件 */
    int   ev_fw;          /* 煙花事件: 1 小 / 2 大 */
    int   ev_giftbox;     /* 連續 7 日禮盒事件 */
    int   ev_unlock;      /* 新解鎖禮物編號 1..8 */
    int   ev_hatch;       /* 破殼事件 */
    int   ev_stage;       /* 進化事件 (新階段) */
    int   ev_bday;        /* 生日事件 */
    int   ev_fest;        /* 節日事件 */
    int   snd_cry;        /* 餓叫短音 (已考慮靜音/夜睡) */
    int   snd_idle;       /* 自主小動靜短音 */
    int   egg_bonus;      /* 日常彩蛋 1..7 (第 1-7 日首次互動) */
    int   reward_pri;     /* 獎勵優先級 1 生日 / 2 節日 / 3 普通禮物 */
    int   egg_phase;      /* 蛋狀態 0 完整 / 1 裂紋 / 2 見眼 / 3 將破殼 */
    int   egg_min;        /* 蛋期累計分鐘 */
    int   egg_wobble;     /* 首次摸蛋搖動 */
    int   egg_shown_day;  /* 已出日常彩蛋嘅養成日 */
    int   hatch_min;      /* 破殼時嘅開機分鐘 */
    int   hatch_month;    /* 破殼月份 (需可靠日期) */
    int   hatch_dom;      /* 破殼日 (需可靠日期) */
    int   br_touch_acc;   /* 觸摸比例累積 */
    int   br_talk_acc;    /* 傾計比例累積 */
    int   br_sent_acc;    /* 指定句子比例累積 */
    int   br_touch_last;  /* 觸摸最近完成 (開機分鐘) */
    int   br_talk_last;   /* 傾計最近完成 */
    int   br_sent_last;   /* 指定句子最近完成 */
    int   branch_locked;  /* 1 = 特別形態已鎖定分支 */
    int   bday_shown;     /* 今日已出生日 */
    int   fest_shown;     /* 今日已出節日 */
    int   last_cry_min;   /* 上次餓叫 (開機分鐘) */
    int   last_idle_min;  /* 上次自主小動靜 */
    long long uptime_min; /* 本世開機分鐘 */
    int   hist_count;     /* 歷代紀念卡數 */
    int   hist_gen[LIFE_HIST_MAX];    /* 紀念卡: 世代 */
    int   hist_age[LIFE_HIST_MAX];    /* 紀念卡: 日齡 */
    int   hist_stage[LIFE_HIST_MAX];  /* 紀念卡: 最高階段 */
    int   hist_branch[LIFE_HIST_MAX]; /* 紀念卡: 性格 */
    int   hist_xp[LIFE_HIST_MAX];     /* 紀念卡: 總分 */
} life_t;

/* ------------------------------------------------------------------ */
/* 內部工具                                                            */
/* ------------------------------------------------------------------ */

static inline bool life_sleeping(const life_t *l);

static inline void life_zero(void *p, size_t n)
{
    unsigned char *b = (unsigned char *)p;
    while (n--) { *b++ = 0u; }
}

/* 飽食度真值 (food_x) 同浮點視圖 (food) 同步;
   外部直接寫 food 時接管, 否則以 food_x 為準 (唔會蓋走引擎內部消耗) */
static inline void life_store_food(life_t *l)
{
    l->food = (float)l->food_x / (float)LIFE_FOOD_SCALE;
}

static inline void life_sync_food(life_t *l)
{
    float mirror = (float)l->food_x / (float)LIFE_FOOD_SCALE;
    if (l->food != mirror) {
        int f = (int)(l->food * (float)LIFE_FOOD_SCALE + 0.5f);
        if (f < 0) { f = 0; }
        if (f > LIFE_FOOD_MAX) { f = LIFE_FOOD_MAX; }
        l->food_x = f;
    }
    life_store_food(l);
}

/* 階段升級條件 (日數 / 本世累積 XP) */
static inline int life_stage_day_req(int stage)
{
    switch (stage) {
    case 1: return 1;
    case 2: return 2;
    case 3: return 3;
    case 4: return 5;
    case 5: return 10;
    case 6: return 30;
    case 7: return 60;
    default: return 1;
    }
}

static inline int life_stage_xp_req(int stage)
{
    switch (stage) {
    case 1: return 20;
    case 2: return 100;
    case 3: return 200;
    case 4: return 400;
    case 5: return 900;
    case 6: return 2500;
    case 7: return 5000;
    default: return 0;
    }
}

/* 禮物解鎖門檻 (本世累積 XP), idx 1..8 */
static inline int life_gift_xp_req(int idx)
{
    switch (idx) {
    case 1: return 50;    /* 食物碗 */
    case 2: return 100;   /* 枕頭 */
    case 3: return 200;   /* 小床 */
    case 4: return 300;   /* 玩具波 */
    case 5: return 500;   /* 小屋 */
    case 6: return 800;   /* 第一件衣服 */
    case 7: return 1000;  /* 花園 */
    case 8: return 2000;  /* 新屋 */
    default: return 0;
    }
}

static inline bool life_sleep_window(const life_t *l, int minute)
{
    int s = l->sleep_start * 60;
    int e = l->sleep_end * 60;
    if (s == e) { return false; }
    if (s < e)  { return (minute >= s && minute < e); }
    return (minute >= s || minute < e);      /* 跨夜時段 */
}

/* 每日完成比例 (0..100): 傾計 5 次 / 觸摸 10 次 / 指定句子 3 次 為滿值 */
static inline int life_ratio_touch(const life_t *l)
{
    int n = (l->touch > 10) ? 10 : l->touch;
    return n * 10;
}
static inline int life_ratio_talk(const life_t *l)
{
    int n = (l->talk > 5) ? 5 : l->talk;
    return n * 20;
}
static inline int life_ratio_sent(const life_t *l)
{
    int n = (l->sent > 3) ? 3 : l->sent;
    return (n * 100) / 3;
}

static inline void life_update_tier(life_t *l)
{
    if (l->food_x <= 0) { l->tier = LIFE_TIER_EMPTY; return; }
    int f = l->food_x / LIFE_FOOD_SCALE;
    if (f < 20)      { l->tier = LIFE_TIER_WEAK; }
    else if (f < 40) { l->tier = LIFE_TIER_HUNGRY; }
    else if (f < 60) { l->tier = LIFE_TIER_HINT; }
    else if (f < 80) { l->tier = LIFE_TIER_NORMAL; }
    else             { l->tier = LIFE_TIER_FULL; }
}

static inline void life_update_branch(life_t *l)
{
    if (l->branch_locked) { return; }

    int r[3], last[3];
    r[0] = l->br_talk_acc  + life_ratio_talk(l);   last[0] = l->br_talk_last;
    r[1] = l->br_touch_acc + life_ratio_touch(l);  last[1] = l->br_touch_last;
    r[2] = l->br_sent_acc  + life_ratio_sent(l);   last[2] = l->br_sent_last;

    int best = 0;
    for (int i = 0; i < 3; i++) { if (r[i] > best) { best = r[i]; } }
    if (best <= 0) { l->branch = LIFE_BRANCH_NONE; return; }

    int chosen = -1;
    for (int i = 0; i < 3; i++) {
        if (r[i] != best) { continue; }
        if (chosen < 0) { chosen = i; continue; }
        if (last[i] > last[chosen]) { chosen = i; }       /* 平手取最近完成 */
        else if (last[i] == last[chosen] && i < chosen) { chosen = i; }
    }
    l->branch = (chosen == 0) ? LIFE_BRANCH_TALK
             : (chosen == 1) ? LIFE_BRANCH_CLING
             :                  LIFE_BRANCH_SMART;
}

static inline void life_check_gifts(life_t *l)
{
    for (int i = 1; i <= 8; i++) {
        int bit = 1 << (i - 1);
        if ((l->gift_mask & bit) == 0 && l->xp >= life_gift_xp_req(i)) {
            l->gift_mask |= bit;
            l->gifts++;
            l->ev_unlock = i;
            if (l->reward_pri == 0) { l->reward_pri = 3; }
        }
    }
}

/* 進化: 日數 + 累積 XP 兩個條件都達到先升; 病危期間先救援, 康復後補發 */
static inline void life_check_stage(life_t *l)
{
    if (l->ill) { return; }
    while (l->stage < LIFE_STAGE_SPECIAL) {
        int ns = l->stage + 1;
        if (l->day < life_stage_day_req(ns) || l->xp < life_stage_xp_req(ns)) { break; }
        int old = l->stage;
        l->stage = ns;
        if (l->stage > l->top_stage) { l->top_stage = l->stage; }
        l->ev_stage = l->stage;
        if (old == LIFE_STAGE_EGG) {
            l->ev_hatch = 1;
            l->hatch_min = (int)l->uptime_min;
            l->hatch_year=l->year;
            l->hatch_month = l->month;
            l->hatch_dom = l->dom;
        }
    }
    if (l->stage >= LIFE_STAGE_SPECIAL) {
        life_update_branch(l);            /* 特別形態時鎖定今世分支 */
        l->branch_locked = 1;
    }
}

static inline void life_push_hist(life_t *l)
{
    if (l->hist_count >= LIFE_HIST_MAX) {
        for (int i = 1; i < LIFE_HIST_MAX; i++) {
            l->hist_gen[i - 1]    = l->hist_gen[i];
            l->hist_age[i - 1]    = l->hist_age[i];
            l->hist_stage[i - 1]  = l->hist_stage[i];
            l->hist_branch[i - 1] = l->hist_branch[i];
            l->hist_xp[i - 1]     = l->hist_xp[i];
        }
        l->hist_count = LIFE_HIST_MAX - 1;
    }
    int i = l->hist_count++;
    l->hist_gen[i]    = l->generation;
    l->hist_age[i]    = l->day;
    l->hist_stage[i]  = l->top_stage;
    l->hist_branch[i] = l->branch;
    l->hist_xp[i]     = l->xp;
}

/* 每日重置 (本地午夜): 任務/限額/煙火; 成長日另計 */
static inline int life_month_days(int y,int m) {
    static const int lengths[]={0,31,28,31,30,31,30,31,31,30,31,30,31};
    if(m<1||m>12)return 0;
    return lengths[m]+(m==2 && y%4==0 && (y%100!=0||y%400==0));
}
static inline void life_rollover(life_t *l)
{
    if(l->date_ok && ++l->dom>life_month_days(l->year,l->month)){
        l->dom=1;
        if(++l->month>12){l->year++;l->month=1;}
    }
    l->br_touch_acc += life_ratio_touch(l);
    l->br_talk_acc  += life_ratio_talk(l);
    l->br_sent_acc  += life_ratio_sent(l);

    if (l->had_today) {
        l->streak++;
        if (l->streak > 0 && (l->streak % LIFE_STREAK_GIFT) == 0) {
            l->ev_giftbox = 1;
            if (l->reward_pri == 0) { l->reward_pri = 3; }
        }
    } else {
        l->streak = 0;
    }

    l->today = 0;
    l->pat = 0; l->belly = 0; l->touch = 0; l->feed = 0;
    l->talk = 0; l->key = 0; l->sent = 0;
    l->done = 0; l->first_done = 0; l->task_paid = 0;
    l->fw_small = 0; l->fw_large = 0;
    l->cry_today = 0; l->idle_today = 0;
    l->had_today = 0;
    l->bday_shown = 0; l->fest_shown = 0;

    life_update_branch(l);
}

/* 餓叫 / 自主小動靜 */
static inline void life_idle_cry(life_t *l)
{
    long long now = l->uptime_min;
    bool sleeping = life_sleeping(l);

    /* 降到 40 以下先叫; 仍然餓最多每 3 小時一次, 每日最多 3 次 */
    if (l->stage>0 && l->food_x < 40 * LIFE_FOOD_SCALE) {
        bool gap = (l->last_cry_min < 0) ||
                   (now - (long long)l->last_cry_min >= LIFE_CRY_GAP_MIN);
        if (l->cry_today < LIFE_CRY_PER_DAY && gap) {
            l->last_cry_min = (int)now;
            l->cry_today++;
            l->ev_cry = 1;
            if (!l->muted && !l->quiet && !sleeping) { l->snd_cry = 1; }
        }
    }

    /* 偶爾自主小動靜: 每日最多 2 次, 與餓提示至少相隔 1 小時 */
    if (l->idle_today < LIFE_IDLE_PER_DAY && !sleeping && l->food_x>0) {
        bool cry_gap = (l->last_cry_min < 0) ||
                       (now - (long long)l->last_cry_min >= LIFE_IDLE_CRY_GAP_MIN);
        bool due = (now - (long long)l->last_idle_min >= LIFE_IDLE_GAP_MIN);
        if (cry_gap && due) {
            l->last_idle_min = (int)now;
            l->idle_today++;
            l->ev_idle = 1;
            if (!l->muted && !l->quiet) { l->snd_idle = 1; }
        }
    }
}

/* 生日 / 節日 (需要外部提供可靠本地日期) */
static inline void life_check_calendar(life_t *l)
{
    if (!l->date_ok) { return; }
    if (!l->bday_shown && l->year>l->hatch_year && l->hatch_month > 0 &&
        l->month == l->hatch_month && l->dom == l->hatch_dom) {
        l->bday_shown = 1;
        l->ev_bday = 1;
        l->reward_pri = 1;                       /* 撞期先生日 */
    }
    if (!l->fest_shown) {
        bool fest = (l->month == 1  && l->dom == 1)  ||
                    (l->month == 10 && l->dom == 31) ||
                    (l->month == 12 && l->dom == 25);
        if (fest) {
            l->fest_shown = 1;
            l->ev_fest = 1;
            if (l->reward_pri == 0) { l->reward_pri = 2; }   /* 再節日 */
        }
    }
}

/* ------------------------------------------------------------------ */
/* 公開 API                                                            */
/* ------------------------------------------------------------------ */

/* 初始化: 第 1 日 / 蛋 / 飽食 100 / 夜睡 23:00-07:00 */
static inline void life_init(life_t *l)
{
    if (!l) { return; }
    life_zero(l, sizeof(*l));
    l->day = 1;
    l->stage = LIFE_STAGE_EGG;
    l->top_stage = LIFE_STAGE_EGG;
    l->generation = 1;
    l->sleep_start = 23;
    l->sleep_end = 7;
    l->food_x = LIFE_FOOD_MAX;
    l->food = 100.0f;
    l->tier = LIFE_TIER_FULL;
    l->last_cry_min = -1;
    l->last_idle_min = 0;
    l->br_touch_last = -1;
    l->br_talk_last = -1;
    l->br_sent_last = -1;
}

/* 模擬開機 minutes 分鐘: 時鐘、養成日、飢餓、疾病、死亡、每日重置 */
static inline void life_tick(life_t *l, unsigned minutes)
{
    if (!l) { return; }
    life_sync_food(l);

    for (unsigned i = 0; i < minutes; i++) {
        bool was_sleeping=life_sleeping(l);
        /* 本地時鐘 */
        l->minute++;
        if (l->minute >= 1440) {
            l->minute = 0;
            life_rollover(l);
        }
        if (l->dead) { continue; }              /* 離世: 只有時鐘行 */

        /* 開機生活時間 -> 養成日 (含夜睡/待機) */
        l->uptime_min++;
        int d = (int)(l->uptime_min / 1440) + 1;
        if (d != l->day) { l->day = d; }

        /* 零飽食計時 -> 生病 / 危急 / 離世 */
        if (l->food_x == 0) {
            l->zero_min++;
            if (l->zero_min >= LIFE_DEATH_MIN) {
                l->dead = 1;
                l->ill = 2;
                life_push_hist(l);
                life_update_tier(l);
                life_sync_food(l);
                continue;
            }
            if (l->zero_min >= LIFE_CRIT_MIN) { l->ill = 2; }
            else if (l->zero_min >= LIFE_ILL_MIN) { l->ill = 1; }
        } else {
            l->zero_min = 0;
            if (l->ill) { l->ill = 0; }          /* 餵到大於 0 即脫險 */
        }

        /* 飽食度消耗: 清醒 5 點/小時, 夜睡 1 點/小時 (1/60 點結算) */
        if (l->stage > LIFE_STAGE_EGG) {        /* 蛋唔會餓死 */
            int before = l->food_x;
            l->food_x -= was_sleeping ? 1 : 5;
            if (l->food_x < 0) { l->food_x = 0; }
            if (before >= LIFE_BOWL_MARK * LIFE_FOOD_SCALE &&
                l->food_x  <  LIFE_BOWL_MARK * LIFE_FOOD_SCALE) {
                l->ev_bowl = 1;
            }
            life_store_food(l);
        } else {
            l->egg_min++;
            if (l->egg_min >= 20)      { l->egg_phase = 3; }
            else if (l->egg_min >= 10) { l->egg_phase = 2; }
            else if (l->egg_min >= 5)  { l->egg_phase = 1; }
            else                       { l->egg_phase = 0; }
        }

        life_update_tier(l);
        life_idle_cry(l);
        life_check_stage(l);
        life_check_calendar(l);
    }
    life_sync_food(l);
}

/* 一次有效互動: 即時餵食 + 計分 + 限額 + 每日任務 */
static inline void life_act(life_t *l, int action)
{
    if (!l) { return; }
    life_sync_food(l);
    if (l->dead) { return; }        /* 離世唔計分, 但唔阻擋 PTT (外部) */

    int base_xp = 0, base_food = 0, score = 1;
    switch (action) {
    case LIFE_ACT_PAT:   base_xp = 2;  base_food = 3;  break;
    case LIFE_ACT_BELLY: base_xp = 1;  base_food = 2;  break;
    case LIFE_ACT_KEY:   base_xp = 3;  base_food = 5;  break;
    case LIFE_ACT_TALK:  base_xp = 5;  base_food = 10; break;
    case LIFE_ACT_SENT:  base_xp = 10; base_food = 15; break;
    default: return;
    }

    /* 每日次數 + 限額 (超出仍有餵食效果, 冇 XP) */
    switch (action) {
    case LIFE_ACT_PAT:
        l->pat++; l->touch++;
        if (l->touch > LIFE_DAILY_TOUCH_XP_MAX) { score = 0; }
        break;
    case LIFE_ACT_BELLY:
        l->belly++; l->touch++;
        if (l->touch > LIFE_DAILY_TOUCH_XP_MAX) { score = 0; }
        break;
    case LIFE_ACT_KEY:
        l->key++;
        if (l->key > LIFE_DAILY_KEY_XP_MAX) { score = 0; }
        break;
    case LIFE_ACT_TALK:
        l->talk++;
        break;
    case LIFE_ACT_SENT:
        l->sent++;
        if (l->sent > LIFE_DAILY_SENT_XP_MAX) { score = 0; }
        break;
    default: break;
    }
    l->feed++;
    l->had_today = 1;

    /* 分支: 記錄最近完成 (平手取最近) */
    int now = (int)l->uptime_min;
    if (action == LIFE_ACT_PAT || action == LIFE_ACT_BELLY) { l->br_touch_last = now; }
    else if (action == LIFE_ACT_TALK) { l->br_talk_last = now; }
    else if (action == LIFE_ACT_SENT) { l->br_sent_last = now; }

    /* 蛋期: 首次摸蛋搖動 */
    if (l->stage == LIFE_STAGE_EGG && action == LIFE_ACT_PAT && !l->egg_wobble) {
        l->egg_wobble = 1;
    }
    /* 第 1-7 日首次互動嘅日常彩蛋 */
    if (l->day >= 1 && l->day <= 7 && l->egg_shown_day != l->day) {
        l->egg_shown_day = l->day;
        l->egg_bonus = l->day;
    }

    /* 首次有效互動獎勵 (每日一次, 自動加) */
    int bonus_xp = 0, bonus_food = 0;
    if (!l->first_done) {
        l->first_done = 1;
        bonus_xp = 5;
        bonus_food = 5;
    }

    /* 每日任務: 摸頭兩次 + 餵食三次 + 成功對話/指定句子一次 (可兩次按鍵代替) */
    int task_xp = 0, task_food = 0;
    if (!l->done) {
        bool c1 = (l->pat >= 2);
        bool c2 = (l->feed >= 3);
        bool c3 = ((l->talk + l->sent) >= 1) || (l->key >= 2);
        if (c1 && c2 && c3) {
            l->done = 1;
            if (!l->task_paid) {
                l->task_paid = 1;
                task_xp = 20;
                task_food = 20;
            }
        }
    }

    /* XP: 每日 150 上限, 按截斷後嘅實得 XP 記分 */
    int want = (score ? base_xp : 0) + bonus_xp + task_xp;
    int old = l->today;
    int room = LIFE_DAILY_XP_CAP - old;
    if (room < 0) { room = 0; }
    int gain = (want < room) ? want : room;
    l->today = old + gain;
    l->xp += gain;

    /* 飽食: 全部生效, 上限 100, 冇溢出儲備 */
    int food_gain = base_food + bonus_food + task_food;
    if (food_gain > 0) {
        l->food_x += food_gain * LIFE_FOOD_SCALE;
        if (l->food_x > LIFE_FOOD_MAX) { l->food_x = LIFE_FOOD_MAX; }
        life_store_food(l);
        if (l->food_x > 0) {
            l->zero_min = 0;
            if (l->ill) { l->ill = 0; }        /* 病中第一次成功餵食即脫險 */
        }
    }

    /* 煙火: 跨過 100 小煙花, 跨過 150 大煙花, 每個門檻每日一次, 一次跨兩個只放大 */
    if (l->today > old) {
        if (old < 150 && l->today >= 150) {
            if (!l->fw_large) { l->fw_large = 1; l->ev_fw = 2; }
        } else if (old < 100 && l->today >= 100) {
            if (!l->fw_small) { l->fw_small = 1; l->ev_fw = 1; }
        }
    }

    life_check_gifts(l);
    life_check_stage(l);
    life_update_branch(l);
    life_sync_food(l);
}

/* 迎接下一代: 只可以喺離世後; 保留歷代紀錄 / 同日已領獎勵 / 連續日 */
static inline void life_restart(life_t *l)
{
    if (!l) { return; }
    if (!l->dead) { return; }

    l->dead = 0;
    l->ill = 0;
    l->stage = LIFE_STAGE_EGG;
    l->top_stage = LIFE_STAGE_EGG;
    l->day = 1;
    l->uptime_min = 0;
    l->xp = 0;                       /* 清除今世分數 */
    l->food_x = LIFE_FOOD_MAX;
    l->food = 100.0f;
    l->zero_min = 0;
    l->branch = LIFE_BRANCH_NONE;    /* 清除性格 */
    l->branch_locked = 0;
    l->br_touch_acc = 0; l->br_talk_acc = 0; l->br_sent_acc = 0;
    l->br_touch_last = -1; l->br_talk_last = -1; l->br_sent_last = -1;
    l->gifts = 0;                    /* 清除物品 */
    l->gift_mask = 0;
    l->pat = 0; l->belly = 0; l->touch = 0; l->feed = 0;
    l->talk = 0; l->key = 0; l->sent = 0;
    l->done = 0;                     /* 清除今世任務 */
    /* 保留 (同一日已領獎勵): today / first_done / task_paid / fw_* / streak
       -> 新一代唔可以重領同日已發嘅每日獎勵 */
    l->streak=0; l->had_today=0;
    l->generation++;
    l->tier = LIFE_TIER_FULL;
    l->egg_min = 0; l->egg_phase = 0; l->egg_wobble = 0;
    l->egg_shown_day = 0; l->egg_bonus = 0;
    l->hatch_min = 0; l->hatch_month = 0; l->hatch_dom = 0;
    l->last_cry_min = -1; l->last_idle_min = 0;
    l->cry_today = 0; l->idle_today = 0;
    l->ev_cry = 0; l->ev_idle = 0; l->ev_bowl = 0; l->ev_fw = 0;
    l->ev_giftbox = 0; l->ev_unlock = 0; l->ev_hatch = 0; l->ev_stage = 0;
    l->ev_bday = 0; l->ev_fest = 0;
    l->snd_cry = 0; l->snd_idle = 0;
    l->reward_pri = 0;
    l->awake = 0;
    life_sync_food(l);
}

/* 現時係咪瞓緊 (夜睡時段, 冇被 PTT 喚醒, 未離世) */
static inline bool life_sleeping(const life_t *l)
{
    if (!l) { return false; }
    if (l->dead) { return false; }
    if (l->awake) { return false; }
    return life_sleep_window(l, l->minute);
}

#ifdef __cplusplus
}
#endif

#endif /* LIFE_H */
