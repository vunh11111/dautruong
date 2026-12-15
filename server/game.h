#ifndef GAME_H
#define GAME_H
#include <stdint.h>

#define MAXC 256            /* số kết nối tối đa; chỉ số kết nối cũng là id người chơi */
#define MAX_PLAYERS 100

typedef struct {
    int qual_sec, sub_sec, main_sec, pause_ms;
} game_cfg_t;

typedef struct {
    void (*send)(int cid, uint8_t op, const char *payload);   /* gửi cho một kết nối */
    void (*spectate)(const char *line);                       /* kênh khán giả (multicast) */
} game_ops_t;

int  game_load_questions(const char *path);                   /* số câu nạp được */
void game_init(const game_cfg_t *cfg, const game_ops_t *ops);

/* Trả 0 nếu được, ngược lại là mã ERR (6, 7, 8, 15...). */
int  game_can_join(int is_admin);
void game_join(int cid, const char *name, int is_admin);
void game_leave(int cid);                                     /* logout hoặc mất kết nối */
int  game_can_start(int cid);
void game_start(void);
int  game_answer(int cid, int round, char choice, int64_t ts_ns);
int  game_skip(int cid, int round);

void game_tick(int64_t now_ns);                               /* chạy đồng hồ và tính điểm */
int  game_timeout_ms(int64_t now_ns);                         /* -1 nếu không có mốc giờ nào */
int  game_running(void);
int  game_lobby_count(void);
int64_t now_ns(void);
#endif
