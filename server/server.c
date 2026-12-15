/* server.c - tầng mạng: một luồng chính dùng poll() cho TCP (non-blocking), UDP discovery,
 * kèm luồng log, multicast cho khán giả và chế độ daemon. */
#define _GNU_SOURCE
#include "account.h"
#include "game.h"
#include "logger.h"
#include "proto.h"
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <getopt.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#define OUT_LIMIT (256 * 1024)         /* client đọc quá chậm: ngắt */
#define MCAST_ADDR "239.255.42.99"

typedef struct {
    int      fd;                          /* -1 = ô trống */
    uint8_t  in[HDR_LEN + MAX_PAYLOAD];
    size_t   inlen;
    uint8_t *out;
    size_t   outlen, outcap, outpos;
    int      logged, is_admin;
    char     name[17];
    char     addr[48];
} client_t;

static client_t cl[MAXC];
static volatile sig_atomic_t running = 1;
static int udp_fd = -1, mc_fd = -1;
static int tcp_port = 5500, udp_port = 5501, mc_port = 5502;
static struct sockaddr_in mc_dst;

static void on_signal(int s) { (void)s; running = 0; }

/* ---------- gửi ---------- */
static void drop_client(int cid, const char *why);

static void flush_out(int cid)
{
    client_t *c = &cl[cid];
    while (c->fd >= 0 && c->outpos < c->outlen) {
        ssize_t k = send(c->fd, c->out + c->outpos, c->outlen - c->outpos, MSG_NOSIGNAL);
        if (k < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) return;
            if (errno == EINTR) continue;
            drop_client(cid, "loi gui"); return;
        }
        c->outpos += (size_t)k;
    }
    if (c->outpos == c->outlen) c->outpos = c->outlen = 0;
}

static void queue_msg(int cid, uint8_t op, const char *payload)
{
    client_t *c = &cl[cid];
    if (c->fd < 0) return;
    size_t len = payload ? strlen(payload) : 0;
    if (c->outlen + HDR_LEN + len > c->outcap) {
        size_t ncap = c->outcap ? c->outcap * 2 : 4096;
        while (ncap < c->outlen + HDR_LEN + len) ncap *= 2;
        c->out = realloc(c->out, ncap); c->outcap = ncap;
    }
    c->outlen += frame_encode(op, payload, len, c->out + c->outlen);
    if (c->outlen - c->outpos > OUT_LIMIT) { drop_client(cid, "client doc qua cham"); return; }
    flush_out(cid);
}

static void send_ok(int cid, int req_op, const char *note) { char b[160]; snprintf(b, sizeof b, "%d|%s", req_op, note); queue_msg(cid, OP_OK, b); }

static const char *err_text(int code)
{
    switch (code) {
    case 1: return "Sai dinh dang"; case 2: return "Ten da ton tai"; case 3: return "Sai ten hoac mat khau";
    case 4: return "Tai khoan bi khoa"; case 5: return "Tai khoan dang dang nhap noi khac";
    case 6: return "Sanh da du 100 nguoi"; case 7: return "Van dang dien ra";
    case 8: return "Chua du 2 nguoi de bat dau"; case 9: return "Ban khong phai nguoi chinh";
    case 10: return "Khong duoc bo qua"; case 11: return "Sai ma vong hoac het gio";
    case 12: return "Da tra loi cau nay roi"; case 13: return "Chua dang nhap";
    case 14: return "Ban chi duoc xem"; case 15: return "Chi admin moi duoc START";
    default: return "Loi";
    }
}

static void send_err(int cid, int code) { char b[96]; snprintf(b, sizeof b, "%d|%s", code, err_text(code)); queue_msg(cid, OP_ERR, b); }

/* ---------- game callbacks ---------- */
static void game_send(int cid, uint8_t op, const char *payload) { queue_msg(cid, op, payload); }

static void game_spectate(const char *line)
{
    if (mc_fd < 0) return;
    sendto(mc_fd, line, strlen(line), 0, (struct sockaddr *)&mc_dst, sizeof mc_dst);
}

/* ---------- đóng kết nối ---------- */
static void drop_client(int cid, const char *why)
{
    client_t *c = &cl[cid];
    if (c->fd < 0) return;
    LOGI("dong ket noi %s (%s)%s%s", c->addr, why, c->logged ? " user=" : "", c->logged ? c->name : "");
    int was = c->logged;
    close(c->fd);
    c->fd = -1;
    free(c->out); c->out = NULL; c->outlen = c->outcap = c->outpos = c->inlen = 0;
    if (was) { game_leave(cid); acc_logout(c->name); }
    c->logged = 0;
}

/* ---------- xử lý một thông điệp ---------- */
static int split(char *s, char **f, int max)      /* tách theo '|', trả số trường */
{
    int n = 0;
    while (n < max) { f[n++] = s; char *b = strchr(s, '|'); if (!b) break; *b = '\0'; s = b + 1; }
    return n;
}

static void handle_msg(int cid, const msg_t *m, int64_t ts)
{
    client_t *c = &cl[cid];
    char buf[MAX_PAYLOAD + 1], *f[4]; int nf, err;
    memcpy(buf, m->payload, m->len + 1);

    switch (m->op) {
    case OP_REGISTER: case OP_LOGIN:
        if (c->logged) { send_err(cid, 1); return; }
        nf = split(buf, f, 4);
        if (nf != 2 || !acc_valid_name(f[0]) || !acc_valid_pass(f[1])) { send_err(cid, m->op == OP_LOGIN ? 3 : 1); return; }
        if (m->op == OP_REGISTER) {
            err = acc_register(f[0], f[1]);
            if (err) send_err(cid, err); else { LOGI("dang ky %s", f[0]); send_ok(cid, OP_REGISTER, "registered"); }
            return;
        }
        {
            int admin = 0;
            err = acc_login(f[0], f[1], &admin);
            if (err) { send_err(cid, err); return; }
            if ((err = game_can_join(admin))) { acc_logout(f[0]); send_err(cid, err); return; }
            c->logged = 1; c->is_admin = admin;
            snprintf(c->name, sizeof c->name, "%s", f[0]);
            LOGI("dang nhap %s (%s) tu %s", c->name, admin ? "ADMIN" : "PLAYER", c->addr);
            send_ok(cid, OP_LOGIN, admin ? "ADMIN" : "PLAYER");       /* OK trước, rồi mới đẩy LOBBY */
            game_join(cid, c->name, admin);
        }
        return;
    }
    if (!c->logged) { send_err(cid, 13); return; }

    switch (m->op) {
    case OP_LOGOUT:
        send_ok(cid, OP_LOGOUT, "bye");
        game_leave(cid); acc_logout(c->name); c->logged = 0;
        LOGI("dang xuat %s", c->name);
        break;
    case OP_START:
        if ((err = game_can_start(cid))) { send_err(cid, err); break; }
        send_ok(cid, OP_START, "started");
        game_start();
        break;
    case OP_ANSWER:
        nf = split(buf, f, 4);
        if (nf != 2 || strlen(f[1]) != 1) { send_err(cid, 1); break; }
        if ((err = game_answer(cid, atoi(f[0]), f[1][0], ts))) send_err(cid, err); else send_ok(cid, OP_ANSWER, "received");
        break;
    case OP_SKIP:
        nf = split(buf, f, 4);
        if (nf != 1) { send_err(cid, 1); break; }
        if ((err = game_skip(cid, atoi(f[0])))) send_err(cid, err); else send_ok(cid, OP_SKIP, "skipped");
        break;
    default:
        drop_client(cid, "opcode la");
    }
}

/* Đọc dữ liệu: gom byte vào bộ đệm riêng, đủ 3 + Length byte thì tách một thông điệp. */
static void on_readable(int cid)
{
    client_t *c = &cl[cid];
    ssize_t k = recv(c->fd, c->in + c->inlen, sizeof c->in - c->inlen, 0);
    int64_t ts = now_ns();                           /* mốc đến server dùng để xếp thứ tự trả lời */
    if (k == 0) { drop_client(cid, "client dong"); return; }
    if (k < 0) { if (errno != EAGAIN && errno != EINTR && errno != EWOULDBLOCK) drop_client(cid, "loi doc"); return; }
    c->inlen += (size_t)k;
    size_t pos = 0; msg_t m;
    while (c->fd >= 0) {
        int used = frame_decode(c->in + pos, c->inlen - pos, &m);
        if (used < 0) { drop_client(cid, "khung sai"); return; }
        if (used == 0) break;
        pos += (size_t)used;
        handle_msg(cid, &m, ts);
    }
    if (c->fd >= 0) { memmove(c->in, c->in + pos, c->inlen - pos); c->inlen -= pos; }
}

static void on_accept(int lfd)
{
    struct sockaddr_in sa; socklen_t sl = sizeof sa;
    int fd = accept(lfd, (struct sockaddr *)&sa, &sl);
    if (fd < 0) return;
    int cid = -1;
    for (int i = 0; i < MAXC; i++) if (cl[i].fd < 0) { cid = i; break; }
    if (cid < 0) { close(fd); LOGW("het cho ket noi"); return; }
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
    int one = 1; setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
    client_t *c = &cl[cid];
    memset(c, 0, sizeof *c); c->fd = fd;
    snprintf(c->addr, sizeof c->addr, "%s:%d", inet_ntoa(sa.sin_addr), ntohs(sa.sin_port));
    LOGI("ket noi moi %s (slot %d)", c->addr, cid);
}

/* UDP discovery: client broadcast "DT_DISCOVER", server trả "DT_SERVER|cổng_tcp|số_người_chơi|đang_chơi". */
static void on_discover(void)
{
    char b[128]; struct sockaddr_in from; socklen_t fl = sizeof from;
    ssize_t k = recvfrom(udp_fd, b, sizeof b - 1, 0, (struct sockaddr *)&from, &fl);
    if (k <= 0) return;
    b[k] = '\0';
    if (strncmp(b, "DT_DISCOVER", 11) != 0) return;
    char r[96];
    snprintf(r, sizeof r, "DT_SERVER|%d|%d|%d", tcp_port, game_lobby_count(), game_running());
    sendto(udp_fd, r, strlen(r), 0, (struct sockaddr *)&from, fl);
    LOGI("discovery tu %s", inet_ntoa(from.sin_addr));
}

/* ---------- khởi tạo socket ---------- */
static int make_listen(int port)
{
    int fd = socket(AF_INET, SOCK_STREAM, 0), one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons((uint16_t)port), .sin_addr.s_addr = htonl(INADDR_ANY)};
    if (bind(fd, (struct sockaddr *)&a, sizeof a) < 0 || listen(fd, 128) < 0) { perror("bind/listen tcp"); exit(1); }
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
    return fd;
}

static void make_udp(void)
{
    int one = 1;
    udp_fd = socket(AF_INET, SOCK_DGRAM, 0);
    setsockopt(udp_fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    setsockopt(udp_fd, SOL_SOCKET, SO_BROADCAST, &one, sizeof one);
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons((uint16_t)udp_port), .sin_addr.s_addr = htonl(INADDR_ANY)};
    if (bind(udp_fd, (struct sockaddr *)&a, sizeof a) < 0) { LOGW("khong bind duoc UDP %d: %s (tat discovery)", udp_port, strerror(errno)); close(udp_fd); udp_fd = -1; }
    mc_fd = socket(AF_INET, SOCK_DGRAM, 0);
    unsigned char ttl = 1, loop = 1;
    setsockopt(mc_fd, IPPROTO_IP, IP_MULTICAST_TTL, &ttl, sizeof ttl);
    setsockopt(mc_fd, IPPROTO_IP, IP_MULTICAST_LOOP, &loop, sizeof loop);
    memset(&mc_dst, 0, sizeof mc_dst);
    mc_dst.sin_family = AF_INET; mc_dst.sin_port = htons((uint16_t)mc_port);
    inet_pton(AF_INET, MCAST_ADDR, &mc_dst.sin_addr);
}

/* ---------- daemon: fork hai lần, setsid, chdir "/", đóng fd chuẩn ---------- */
static void daemonize(void)
{
    pid_t p = fork();
    if (p < 0) { perror("fork"); exit(1); }
    if (p > 0) _exit(0);
    if (setsid() < 0) exit(1);
    p = fork();
    if (p < 0) exit(1);
    if (p > 0) _exit(0);
    umask(027);
    if (chdir("/") < 0) exit(1);
    int nul = open("/dev/null", O_RDWR);
    dup2(nul, 0); dup2(nul, 1); dup2(nul, 2);
    if (nul > 2) close(nul);
}

static void usage(const char *a)
{
    fprintf(stderr,
        "Dung: %s [tuy chon]\n"
        "  -p PORT        cong TCP (mac dinh 5500)\n"
        "  -a FILE        account.txt (data/account.txt)\n"
        "  -q FILE        questions.txt (data/questions.txt)\n"
        "  -l FILE        file log (server.log)\n"
        "  -D             chay nen (daemon)\n"
        "  -P FILE        ghi PID vao FILE (khi -D)\n"
        "  --qual N --sub N --main N --pause MS   chinh thoi gian (30/30/60/3000), de test cho nhanh\n"
        "  --mkadmin TEN MATKHAU                  them tai khoan admin roi thoat\n", a);
}

static char *abspath(const char *p, char *out, size_t cap)
{
    if (p[0] == '/') { snprintf(out, cap, "%s", p); return out; }
    char cwd[400]; if (!getcwd(cwd, sizeof cwd)) cwd[0] = '\0';
    snprintf(out, cap, "%s/%s", cwd, p); return out;
}

int main(int argc, char **argv)
{
    char accf[512], qf[512], logf[512], pidf[512] = "";
    abspath("data/account.txt", accf, sizeof accf); abspath("data/questions.txt", qf, sizeof qf); abspath("server.log", logf, sizeof logf);
    game_cfg_t cfg = {30, 30, 60, 3000};
    int daemon_mode = 0; const char *mk_user = NULL, *mk_pass = NULL;

    static struct option lo[] = {
        {"qual", 1, 0, 1000}, {"sub", 1, 0, 1001}, {"main", 1, 0, 1002}, {"pause", 1, 0, 1003},
        {"mkadmin", 1, 0, 1004}, {"udp", 1, 0, 1005}, {"mcast", 1, 0, 1006}, {0, 0, 0, 0}};
    int o;
    while ((o = getopt_long(argc, argv, "p:a:q:l:DP:h", lo, NULL)) != -1) {
        switch (o) {
        case 'p': tcp_port = atoi(optarg); break;
        case 'a': abspath(optarg, accf, sizeof accf); break;
        case 'q': abspath(optarg, qf, sizeof qf); break;
        case 'l': abspath(optarg, logf, sizeof logf); break;
        case 'D': daemon_mode = 1; break;
        case 'P': abspath(optarg, pidf, sizeof pidf); break;
        case 1000: cfg.qual_sec = atoi(optarg); break;
        case 1001: cfg.sub_sec = atoi(optarg); break;
        case 1002: cfg.main_sec = atoi(optarg); break;
        case 1003: cfg.pause_ms = atoi(optarg); break;
        case 1004: mk_user = optarg; if (optind < argc) mk_pass = argv[optind++]; break;
        case 1005: udp_port = atoi(optarg); break;
        case 1006: mc_port = atoi(optarg); break;
        default: usage(argv[0]); return 1;
        }
    }
    if (mk_user) {
        if (!mk_pass) { usage(argv[0]); return 1; }
        acc_load(accf);
        int r = acc_add(mk_user, mk_pass, 1);
        if (r == 0) printf("Da them admin %s vao %s\n", mk_user, accf);
        else printf("Khong them duoc (ma %d: 1 = sai dinh dang, 2 = trung ten)\n", r);
        return r;
    }

    for (int i = 0; i < MAXC; i++) cl[i].fd = -1;
    acc_load(accf);
    if (acc_admin_count() == 0) { fprintf(stderr, "Chua co tai khoan admin trong %s. Chay: %s --mkadmin TEN MATKHAU\n", accf, argv[0]); return 1; }
    int nq = game_load_questions(qf);
    if (nq == 0) { fprintf(stderr, "Khong nap duoc cau hoi nao tu %s\n", qf); return 1; }

    int lfd = make_listen(tcp_port);                  /* bind trước khi daemonize để báo lỗi cho người chạy */
    make_udp();
    if (daemon_mode) daemonize();
    /* Luồng không sống sót qua fork(), nên phải tạo luồng log SAU khi daemonize.
     * Các dòng log phát sinh trước đó (nạp câu hỏi) nằm sẵn trong hàng đợi và được ghi ra ở đây. */
    if (log_init(logf, !daemon_mode, daemon_mode) < 0) { perror("log"); return 1; }
    if (pidf[0]) { FILE *f = fopen(pidf, "w"); if (f) { fprintf(f, "%d\n", getpid()); fclose(f); } }

    struct sigaction sa; memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_signal; sigaction(SIGTERM, &sa, NULL); sigaction(SIGINT, &sa, NULL);
    signal(SIGPIPE, SIG_IGN);

    game_ops_t ops = {game_send, game_spectate};
    game_init(&cfg, &ops);
    LOGI("server chay: tcp %d, udp %d, multicast %s:%d, %d cau hoi, thoi gian %d/%d/%d giay",
         tcp_port, udp_port, MCAST_ADDR, mc_port, nq, cfg.qual_sec, cfg.sub_sec, cfg.main_sec);

    struct pollfd pf[MAXC + 2]; int map[MAXC + 2];
    while (running) {
        int n = 0;
        pf[n] = (struct pollfd){lfd, POLLIN, 0}; map[n++] = -1;
        if (udp_fd >= 0) { pf[n] = (struct pollfd){udp_fd, POLLIN, 0}; map[n++] = -2; }
        for (int i = 0; i < MAXC; i++) {
            if (cl[i].fd < 0) continue;
            pf[n] = (struct pollfd){cl[i].fd, POLLIN | (cl[i].outpos < cl[i].outlen ? POLLOUT : 0), 0};
            map[n++] = i;
        }
        int to = game_timeout_ms(now_ns());            /* thời gian poll = mốc giờ gần nhất của game */
        if (to < 0 || to > 1000) to = 1000;
        int r = poll(pf, (nfds_t)n, to);
        if (r < 0 && errno != EINTR) { LOGE("poll: %s", strerror(errno)); break; }
        if (r > 0) {
            for (int k = 0; k < n; k++) {
                if (!pf[k].revents) continue;
                if (map[k] == -1) { on_accept(lfd); continue; }
                if (map[k] == -2) { on_discover(); continue; }
                int cid = map[k];
                if (cl[cid].fd != pf[k].fd) continue;
                if (pf[k].revents & POLLOUT) flush_out(cid);
                if (cl[cid].fd >= 0 && (pf[k].revents & (POLLIN | POLLHUP | POLLERR))) on_readable(cid);
            }
        }
        game_tick(now_ns());
    }
    LOGI("server dung (nhan tin hieu)");
    for (int i = 0; i < MAXC; i++) if (cl[i].fd >= 0) close(cl[i].fd);
    close(lfd);
    if (pidf[0]) unlink(pidf);
    log_close();
    return 0;
}
