/* game.c - máy trạng thái của ván chơi: LOBBY -> QUALIFY -> MAIN_TURN -> GAME_OVER.
 * Không đụng tới socket: mọi thứ gửi ra đều qua ops->send. */
#include "game.h"
#include "logger.h"
#include "proto.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

typedef struct { char *line; char *f[6]; } question_t;      /* f: câu hỏi, A, B, C, D, chữ đúng */

enum { PH_LOBBY, PH_QUALIFY, PH_MAIN };
enum { D_NONE, D_ANSWER, D_SKIP, D_WRONG };                   /* quyết định của người chính */

typedef struct {
    int  used, admin, connected;
    char name[17];
    int  score;
    char status;            /* 'A' còn, 'E' bị loại */
    int  answered;
    char choice;
    int64_t ans_ns;
} player_t;

static question_t *Q; static int nq;
static int *order; static int qidx;
static player_t pl[MAXC];
static game_cfg_t cfg;
static game_ops_t ops;

static int phase = PH_LOBBY;
static int round_no;
static question_t *cur;
static int main_id = -1, skips_left, decision;
static int sub_closed, pending_next;
static int64_t next_at, qual_deadline, sub_deadline, main_deadline;
static char main_choice;

int64_t now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000000LL + ts.tv_nsec;
}

/* ---------- nạp câu hỏi ---------- */
int game_load_questions(const char *path)
{
    FILE *f = fopen(path, "r");
    if (!f) { LOGE("khong mo duoc %s", path); return 0; }
    char buf[1024]; int lineno = 0, cap = 0;
    while (fgets(buf, sizeof buf, f)) {
        lineno++;
        buf[strcspn(buf, "\r\n")] = '\0';
        if (buf[0] == '\0' || buf[0] == '#') continue;
        char *copy = strdup(buf), *f6[6]; int n = 0;
        char *p = copy;
        while (n < 6) { f6[n++] = p; char *bar = strchr(p, '|'); if (!bar) break; *bar = '\0'; p = bar + 1; }
        int ok = (n == 6 && strchr(f6[5], '|') == NULL && strlen(f6[5]) == 1 && strchr("ABCD", f6[5][0]));
        if (!ok) { LOGW("questions.txt dong %d sai dinh dang, bo qua", lineno); free(copy); continue; }
        if (nq == cap) { cap = cap ? cap * 2 : 64; Q = realloc(Q, (size_t)cap * sizeof *Q); }
        Q[nq].line = copy;
        memcpy(Q[nq].f, f6, sizeof f6);
        nq++;
    }
    fclose(f);
    order = realloc(order, (size_t)(nq ? nq : 1) * sizeof *order);
    for (int i = 0; i < nq; i++) order[i] = i;
    return nq;
}

void game_init(const game_cfg_t *c, const game_ops_t *o) { cfg = *c; ops = *o; srand((unsigned)time(NULL)); }

/* ---------- tiện ích gửi ---------- */
static void send_to(int cid, uint8_t op, const char *payload)
{
    if (pl[cid].used && pl[cid].connected) ops.send(cid, op, payload);
}

static void broadcast(uint8_t op, const char *payload)
{
    for (int i = 0; i < MAXC; i++) send_to(i, op, payload);
}

static void spec(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void spec(const char *fmt, ...)
{
    if (!ops.spectate) return;
    char b[600];
    va_list ap; va_start(ap, fmt); vsnprintf(b, sizeof b, fmt, ap); va_end(ap);
    ops.spectate(b);
}

static int active_count(void)
{
    int c = 0;
    for (int i = 0; i < MAXC; i++) if (pl[i].used && !pl[i].admin && pl[i].status == 'A') c++;
    return c;
}

int game_lobby_count(void)
{
    int c = 0;
    for (int i = 0; i < MAXC; i++) if (pl[i].used && !pl[i].admin) c++;
    return c;
}

int game_running(void) { return phase != PH_LOBBY; }

static void send_lobby(void)
{
    char b[MAX_PAYLOAD], names[MAX_PAYLOAD - 16] = ""; size_t off = 0; int n = 0;
    for (int i = 0; i < MAXC; i++) {
        if (!pl[i].used || pl[i].admin) continue;
        off += (size_t)snprintf(names + off, sizeof names - off, "%s%s", n ? ";" : "", pl[i].name);
        n++;
    }
    snprintf(b, sizeof b, "%d|%s", n, names);
    broadcast(OP_LOBBY, b);
}

static void send_scoreboard(void)
{
    char b[MAX_PAYLOAD]; size_t off = 0; int n = 0;
    b[0] = '\0';
    for (int i = 0; i < MAXC; i++) {
        if (!pl[i].used || pl[i].admin) continue;
        off += (size_t)snprintf(b + off, sizeof b - off, "%s%s:%d:%c", n ? ";" : "", pl[i].name, pl[i].score, pl[i].status);
        n++;
    }
    broadcast(OP_SCOREBOARD, b);
    spec("SCOREBOARD %s", b);
}

static void eliminate(int cid, const char *reason)
{
    pl[cid].status = 'E';
    send_to(cid, OP_ELIMINATED, reason);
    LOGI("loai %s (%s)", pl[cid].name, reason);
}

/* ---------- vào / ra ---------- */
int game_can_join(int is_admin)
{
    if (phase != PH_LOBBY) return 7;
    if (!is_admin && game_lobby_count() >= MAX_PLAYERS) return 6;
    return 0;
}

void game_join(int cid, const char *name, int is_admin)
{
    player_t *p = &pl[cid];
    memset(p, 0, sizeof *p);
    p->used = 1; p->connected = 1; p->admin = is_admin; p->score = 10; p->status = 'A';
    snprintf(p->name, sizeof p->name, "%s", name);
    send_lobby();
}

static void end_game(const char *type, const char *winners, int score);

void game_leave(int cid)
{
    player_t *p = &pl[cid];
    if (!p->used) return;
    p->connected = 0;
    if (phase == PH_LOBBY) { p->used = 0; send_lobby(); return; }
    if (p->admin) { p->used = 0; return; }
    LOGI("%s mat ket noi giua tran", p->name);
    if (p->status == 'A') {
        if (phase == PH_MAIN && cid == main_id && !pending_next) {
            decision = D_WRONG;             /* người chính rớt mạng = trả lời sai; tính điểm ở tick */
        } else {
            p->status = 'E';
        }
    }
    send_scoreboard();
}

/* ---------- câu hỏi ---------- */
static int next_question(void)
{
    if (qidx >= nq) return 0;
    cur = &Q[order[qidx++]];
    round_no++;
    for (int i = 0; i < MAXC; i++) { pl[i].answered = 0; pl[i].choice = 0; pl[i].ans_ns = 0; }
    return 1;
}

static void send_question(const char *phase_c, int main_phase)
{
    char b[MAX_PAYLOAD];
    for (int i = 0; i < MAXC; i++) {
        if (!pl[i].used || !pl[i].connected) continue;
        const char *role; int sec;
        if (pl[i].admin || pl[i].status != 'A') { role = "OBS"; sec = main_phase ? cfg.main_sec : cfg.qual_sec; }
        else if (!main_phase) { role = "ALL"; sec = cfg.qual_sec; }
        else if (i == main_id) { role = "MAIN"; sec = cfg.main_sec; }
        else { role = "SUB"; sec = cfg.sub_sec; }
        snprintf(b, sizeof b, "%d|%s|%s|%d|%s|%s|%s|%s|%s", round_no, phase_c, role, sec,
                 cur->f[0], cur->f[1], cur->f[2], cur->f[3], cur->f[4]);
        send_to(i, OP_QUESTION, b);
    }
    spec("QUESTION %d [%s] %s | A.%s B.%s C.%s D.%s", round_no, phase_c, cur->f[0], cur->f[1], cur->f[2], cur->f[3], cur->f[4]);
}

static void start_qualify(int64_t now)
{
    phase = PH_QUALIFY;
    if (!next_question()) { end_game("OUT_OF_QUESTIONS", NULL, 0); return; }
    qual_deadline = now + (int64_t)cfg.qual_sec * 1000000000LL;
    send_question("Q", 0);
}

static void start_main_turn(int64_t now)
{
    char b[64];
    if (!next_question()) { end_game("OUT_OF_QUESTIONS", NULL, 0); return; }
    decision = D_NONE; main_choice = 0; sub_closed = 0;
    sub_deadline = now + (int64_t)cfg.sub_sec * 1000000000LL;
    main_deadline = now + (int64_t)cfg.main_sec * 1000000000LL;
    snprintf(b, sizeof b, "%s|%d", pl[main_id].name, skips_left);
    broadcast(OP_MAIN_IS, b);
    spec("MAIN_IS %s", b);
    send_question("M", 1);
}

static void schedule_next(int64_t now) { pending_next = 1; next_at = now + (int64_t)cfg.pause_ms * 1000000LL; }

/* ---------- kết thúc ván ---------- */
static void end_game(const char *type, const char *winners, int score)
{
    char b[256], wbuf[200] = "";
    if (!winners && strcmp(type, "OUT_OF_QUESTIONS") == 0) {         /* điểm cao nhất, hòa thì cùng thắng */
        int best = -1;
        for (int i = 0; i < MAXC; i++) if (pl[i].used && !pl[i].admin && pl[i].status == 'A' && pl[i].score > best) best = pl[i].score;
        for (int i = 0; i < MAXC; i++)
            if (pl[i].used && !pl[i].admin && pl[i].status == 'A' && pl[i].score == best)
                snprintf(wbuf + strlen(wbuf), sizeof wbuf - strlen(wbuf), "%s%s", wbuf[0] ? "," : "", pl[i].name);
        winners = wbuf; score = best < 0 ? 0 : best;
    }
    snprintf(b, sizeof b, "%s|%s|%d", type, winners ? winners : "", score);
    broadcast(OP_GAME_OVER, b);
    spec("GAME_OVER %s", b);
    LOGI("GAME_OVER %s", b);
    /* về sảnh chờ: bỏ người đã rớt mạng, đặt lại điểm cho những người còn kết nối */
    for (int i = 0; i < MAXC; i++) {
        if (!pl[i].used) continue;
        if (!pl[i].connected) { pl[i].used = 0; continue; }
        pl[i].score = 10; pl[i].status = 'A';
    }
    phase = PH_LOBBY; pending_next = 0; main_id = -1; cur = NULL;
    send_lobby();
}

static void check_last_one(void)
{
    int n = active_count();
    if (n == 1) {
        for (int i = 0; i < MAXC; i++)
            if (pl[i].used && !pl[i].admin && pl[i].status == 'A') { end_game("LAST_ONE", pl[i].name, pl[i].score); return; }
    } else if (n == 0) end_game("NO_WINNER", NULL, 0);
}

/* ---------- vào ván ---------- */
int game_can_start(int cid)
{
    if (!pl[cid].used || !pl[cid].admin) return 15;
    if (phase != PH_LOBBY) return 7;
    if (nq == 0 || game_lobby_count() < 2) return 8;
    return 0;
}

void game_start(void)
{
    char b[16];
    for (int i = nq - 1; i > 0; i--) { int j = rand() % (i + 1); int t = order[i]; order[i] = order[j]; order[j] = t; }
    qidx = 0; round_no = 0; main_id = -1; pending_next = 0;
    for (int i = 0; i < MAXC; i++) if (pl[i].used && !pl[i].admin) { pl[i].score = 10; pl[i].status = 'A'; }
    snprintf(b, sizeof b, "%d", game_lobby_count());
    broadcast(OP_GAME_START, b);
    spec("GAME_START %s nguoi choi", b);
    LOGI("GAME_START %s nguoi choi", b);
    send_scoreboard();
    start_qualify(now_ns());
}

/* ---------- ANSWER / SKIP ---------- */
int game_answer(int cid, int round, char choice, int64_t ts)
{
    player_t *p = &pl[cid];
    if (phase == PH_LOBBY || !cur) return 1;
    if (p->admin || p->status != 'A') return 14;
    if (round != round_no) return 11;
    if (!strchr("ABCD", choice)) return 1;
    if (p->answered) return 12;
    if (phase == PH_MAIN && cid != main_id && sub_closed) return 11;      /* hết 30 giây của người phụ */
    if (phase == PH_MAIN && cid == main_id && decision != D_NONE) return 12;
    if (pending_next) return 11;
    p->answered = 1; p->choice = choice; p->ans_ns = ts;
    if (phase == PH_MAIN && cid == main_id) { decision = D_ANSWER; main_choice = choice; }
    return 0;
}

int game_skip(int cid, int round)
{
    player_t *p = &pl[cid];
    if (phase != PH_MAIN || !cur) return 1;
    if (p->admin || p->status != 'A') return 14;
    if (cid != main_id) return 9;
    if (round != round_no || pending_next) return 11;
    if (decision != D_NONE) return 12;
    if (!sub_closed || skips_left <= 0) return 10;
    decision = D_SKIP;
    return 0;
}

/* chia đều pool cho các phụ đúng; phần dư về người nhanh nhất */
static void distribute(int pool, const int *ids, int nc, int fastest)
{
    int share = pool / nc, rem = pool % nc;
    for (int k = 0; k < nc; k++) pl[ids[k]].score += share;
    pl[fastest].score += rem;
}

static void eliminate_wrong(const int *ids, int nw)
{
    for (int k = 0; k < nw; k++) eliminate(ids[k], pl[ids[k]].answered ? "WRONG" : "TIMEOUT");
}

/* ---------- tính điểm một lượt ---------- */
static void score_turn(int64_t now)
{
    player_t *m = &pl[main_id];
    char ans = cur->f[5][0], b[256];
    int correct_ids[MAXC], wrong_ids[MAXC], nc = 0, nw = 0, fastest = -1, wrong_sum = 0;

    for (int i = 0; i < MAXC; i++) {
        if (!pl[i].used || pl[i].admin || pl[i].status != 'A' || i == main_id) continue;
        if (pl[i].answered && pl[i].choice == ans) {
            correct_ids[nc++] = i;
            if (fastest < 0 || pl[i].ans_ns < pl[fastest].ans_ns) fastest = i;
        } else { wrong_ids[nw++] = i; wrong_sum += pl[i].score; }
    }
    int main_correct = (decision == D_ANSWER && main_choice == ans);
    const char *result = main_correct ? "MAIN_CORRECT" : decision == D_SKIP ? "SKIP" : "MAIN_WRONG";
    char main_name[17]; snprintf(main_name, sizeof main_name, "%s", m->name);

    snprintf(b, sizeof b, "%d|%s|%c|%s", round_no, result, ans, main_name);
    broadcast(OP_TURN_RESULT, b);
    spec("RESULT %s", b);
    LOGI("round %d: %s (dap an %c, chinh %s, %d phu dung, %d phu sai)", round_no, result, ans, main_name, nc, nw);

    if (main_correct) {
        m->score += wrong_sum;
        eliminate_wrong(wrong_ids, nw);
        send_scoreboard();
        if (nc == 0) { end_game("MAIN_WIN", main_name, m->score); return; }
    } else if (decision == D_SKIP) {
        skips_left--;
        if (nc == 0) {                                    /* không ai đúng: mọi người chơi mất nửa điểm, không ai bị loại */
            for (int i = 0; i < MAXC; i++)
                if (pl[i].used && !pl[i].admin && pl[i].status == 'A') pl[i].score -= pl[i].score / 2;
        } else {
            int half = m->score / 2;
            m->score -= half;
            distribute(half + wrong_sum, correct_ids, nc, fastest);
            eliminate_wrong(wrong_ids, nw);
        }
        send_scoreboard();
    } else {                                              /* người chính sai / hết giờ / rớt mạng */
        int pool = m->score; m->score = 0;
        eliminate(main_id, "MAIN_WRONG");
        eliminate_wrong(wrong_ids, nw);
        if (nc == 0) { send_scoreboard(); end_game("NO_WINNER", NULL, 0); return; }
        distribute(pool, correct_ids, nc, fastest);
        main_id = fastest; skips_left = 2;
        send_scoreboard();
    }
    check_last_one();
    if (phase == PH_MAIN) schedule_next(now);
}

/* ---------- đồng hồ ---------- */
static int has_active_subs(void)
{
    for (int i = 0; i < MAXC; i++)
        if (pl[i].used && !pl[i].admin && pl[i].status == 'A' && i != main_id) return 1;
    return 0;
}

void game_tick(int64_t now)
{
    if (phase == PH_LOBBY) return;
    char b[256];

    if (pending_next) {
        if (now < next_at) return;
        pending_next = 0;
        if (active_count() < 2) { check_last_one(); if (phase == PH_LOBBY) return; }
        if (phase == PH_MAIN && (main_id < 0 || pl[main_id].status != 'A')) {
            LOGI("nguoi chinh roi mang luc nghi, chon lai nguoi chinh");   /* chưa có câu hỏi để tính sai: vòng chọn lại */
            main_id = -1; start_qualify(now); return;
        }
        if (phase == PH_QUALIFY) start_qualify(now); else start_main_turn(now);
        return;
    }

    if (phase == PH_QUALIFY) {
        if (active_count() < 2) { check_last_one(); return; }
        int winner = -1, all = 1;
        for (int i = 0; i < MAXC; i++) {
            if (!pl[i].used || pl[i].admin || pl[i].status != 'A') continue;
            if (!pl[i].answered) all = 0;
            else if (pl[i].choice == cur->f[5][0] && (winner < 0 || pl[i].ans_ns < pl[winner].ans_ns)) winner = i;
        }
        if (winner >= 0) {
            main_id = winner; skips_left = 2; phase = PH_MAIN;
            snprintf(b, sizeof b, "%d|QUALIFY_DONE|%s|%s", round_no, cur->f[5], pl[winner].name);
            broadcast(OP_TURN_RESULT, b); spec("RESULT %s", b);
            LOGI("chon nguoi choi chinh: %s", pl[winner].name);
            send_scoreboard();
            schedule_next(now);
        } else if (all || now >= qual_deadline) {
            snprintf(b, sizeof b, "%d|QUALIFY_NONE|%s|", round_no, cur->f[5]);
            broadcast(OP_TURN_RESULT, b); spec("RESULT %s", b);
            schedule_next(now);
        }
        return;
    }

    /* PH_MAIN */
    if (!sub_closed && now >= sub_deadline) {
        sub_closed = 1;
        snprintf(b, sizeof b, "%d", round_no);
        broadcast(OP_SUB_TIME_UP, b);
    }
    if (decision == D_NONE && now >= main_deadline) { decision = D_WRONG; LOGI("nguoi chinh %s het gio", pl[main_id].name); }
    if (decision != D_NONE && (sub_closed || !has_active_subs())) score_turn(now);
}

int game_timeout_ms(int64_t now)
{
    if (phase == PH_LOBBY) return -1;
    int64_t t;
    if (pending_next) t = next_at;
    else if (phase == PH_QUALIFY) t = qual_deadline;
    else if (!sub_closed) t = sub_deadline;
    else if (decision == D_NONE) t = main_deadline;
    else return 50;                                   /* đang chờ tính điểm: kiểm tra lại sớm */
    int64_t ms = (t - now) / 1000000LL + 1;
    return ms < 0 ? 0 : (int)(ms > 1000 ? 1000 : ms);
}
