/* client.c - client dòng lệnh. Dùng poll() trên (stdin, socket): vừa nhận thông báo từ server
 * vừa nhận lệnh gõ vào, không bị chặn ở bên nào. */
#define _GNU_SOURCE
#include "proto.h"
#include <arpa/inet.h>
#include <errno.h>
#include <netdb.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <termios.h>
#include <unistd.h>

#define C_RESET "\033[0m"
#define C_BOLD  "\033[1m"
#define C_RED   "\033[31m"
#define C_GREEN "\033[32m"
#define C_YEL   "\033[33m"
#define C_CYAN  "\033[36m"
#define C_DIM   "\033[2m"

static int fd = -1;
static int is_admin, cur_round, cur_phase_main, can_answer;
static char my_name[64];
static uint8_t inbuf[HDR_LEN + MAX_PAYLOAD];
static size_t inlen;

/* ---------- tìm server bằng UDP broadcast (bậc 8) ---------- */
static int discover(char *host, size_t hl, int *port, int udp_port)
{
    int s = socket(AF_INET, SOCK_DGRAM, 0), on = 1;
    setsockopt(s, SOL_SOCKET, SO_BROADCAST, &on, sizeof on);
    struct timeval tv = {2, 0};
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    struct sockaddr_in to = {.sin_family = AF_INET, .sin_port = htons((uint16_t)udp_port)};
    inet_pton(AF_INET, "255.255.255.255", &to.sin_addr);
    sendto(s, "DT_DISCOVER", 11, 0, (struct sockaddr *)&to, sizeof to);
    char b[128]; struct sockaddr_in from; socklen_t fl = sizeof from;
    ssize_t k = recvfrom(s, b, sizeof b - 1, 0, (struct sockaddr *)&from, &fl);
    close(s);
    if (k <= 0) return -1;
    b[k] = '\0';
    if (strncmp(b, "DT_SERVER|", 10) != 0) return -1;
    *port = atoi(b + 10);
    snprintf(host, hl, "%s", inet_ntoa(from.sin_addr));
    return 0;
}

static int connect_to(const char *host, int port)
{
    struct addrinfo hints = {.ai_family = AF_INET, .ai_socktype = SOCK_STREAM}, *res;
    char ps[16]; snprintf(ps, sizeof ps, "%d", port);
    if (getaddrinfo(host, ps, &hints, &res) != 0) return -1;
    int s = socket(AF_INET, SOCK_STREAM, 0);
    if (connect(s, res->ai_addr, res->ai_addrlen) < 0) { close(s); freeaddrinfo(res); return -1; }
    freeaddrinfo(res);
    return s;
}

static void read_line(const char *prompt, char *out, size_t cap, int hide)
{
    struct termios old, nw;
    printf("%s", prompt); fflush(stdout);
    if (hide && tcgetattr(0, &old) == 0) { nw = old; nw.c_lflag &= ~(tcflag_t)ECHO; tcsetattr(0, TCSANOW, &nw); }
    if (!fgets(out, (int)cap, stdin)) { printf("\n"); exit(0); }
    if (hide) { tcsetattr(0, TCSANOW, &old); printf("\n"); }
    out[strcspn(out, "\r\n")] = '\0';
}

/* ---------- hiển thị thông điệp server ---------- */
static const char *reason_vn(const char *r)
{
    if (!strcmp(r, "WRONG")) return "trả lời sai";
    if (!strcmp(r, "TIMEOUT")) return "không kịp trả lời";
    if (!strcmp(r, "MAIN_WRONG")) return "người chơi chính trả lời sai";
    if (!strcmp(r, "DISCONNECT")) return "mất kết nối";
    return r;
}

static void show_scoreboard(char *p)
{
    printf(C_BOLD "  Bảng điểm" C_RESET "\n");
    for (char *e = strtok(p, ";"); e; e = strtok(NULL, ";")) {
        char *c1 = strchr(e, ':'); if (!c1) continue; *c1++ = '\0';
        char *c2 = strchr(c1, ':'); if (!c2) continue; *c2++ = '\0';
        int out = c2[0] == 'E';
        printf("   %s%-16s %4s%s%s\n", out ? C_DIM : "", e, c1, out ? "  (bị loại)" : "", out ? C_RESET : "");
    }
}

static void print_help(void)
{
    printf("Lệnh: " C_BOLD "a b c d" C_RESET " trả lời | " C_BOLD "skip" C_RESET " bỏ qua (người chính) | "
           C_BOLD "start" C_RESET " bắt đầu (admin) | " C_BOLD "logout" C_RESET " | " C_BOLD "quit" C_RESET "\n");
}

static void on_message(const msg_t *m)
{
    char p[MAX_PAYLOAD + 1], *f[10]; int n = 0;
    memcpy(p, m->payload, m->len + 1);
    char *s = p;
    while (n < 10) { f[n++] = s; char *b = strchr(s, '|'); if (!b) break; *b = '\0'; s = b + 1; }

    switch (m->op) {
    case OP_OK: if (n >= 2 && atoi(f[0]) == OP_ANSWER) printf(C_DIM "  (đã nhận câu trả lời, kết quả công bố sau)" C_RESET "\n"); break;
    case OP_ERR: printf(C_RED "  ✗ Lỗi %s: %s" C_RESET "\n", f[0], n > 1 ? f[1] : ""); break;
    case OP_LOBBY: printf(C_CYAN "[Sảnh chờ] %s người chơi: %s" C_RESET "\n", f[0], n > 1 ? f[1] : ""); break;
    case OP_GAME_START: printf(C_BOLD C_GREEN "\n=== VÁN BẮT ĐẦU với %s người chơi ===" C_RESET "\n", f[0]); break;
    case OP_QUESTION:
        if (n < 9) break;
        cur_round = atoi(f[0]); cur_phase_main = f[1][0] == 'M';
        can_answer = strcmp(f[2], "OBS") != 0;
        printf("\n" C_BOLD C_YEL "── Câu %s ──" C_RESET " %s\n", f[0], !cur_phase_main ? "(vòng chọn người chơi chính)" : "");
        if (!strcmp(f[2], "MAIN")) printf(C_GREEN "  Bạn là NGƯỜI CHÍNH, có %s giây." C_RESET "\n", f[3]);
        else if (!strcmp(f[2], "SUB")) printf("  Bạn là người phụ, có %s giây.\n", f[3]);
        else if (!strcmp(f[2], "ALL")) printf("  Ai đúng và nhanh nhất làm người chính. Có %s giây.\n", f[3]);
        else printf(C_DIM "  Bạn chỉ được xem." C_RESET "\n");
        printf("  " C_BOLD "%s" C_RESET "\n   A. %s\n   B. %s\n   C. %s\n   D. %s\n", f[4], f[5], f[6], f[7], f[8]);
        break;
    case OP_SUB_TIME_UP: printf(C_YEL "  ⏰ Hết giờ của người phụ, người chính còn 30 giây." C_RESET "\n"); break;
    case OP_MAIN_IS: printf(C_CYAN "  Người chơi chính: %s (còn %s lượt bỏ qua)" C_RESET "\n", f[0], n > 1 ? f[1] : "?"); break;
    case OP_TURN_RESULT: {
        const char *r = f[1], *vn = r;
        if (!strcmp(r, "QUALIFY_DONE")) vn = "đã chọn được người chơi chính";
        else if (!strcmp(r, "QUALIFY_NONE")) vn = "không ai trả lời đúng, hỏi lại";
        else if (!strcmp(r, "MAIN_CORRECT")) vn = "người chính trả lời ĐÚNG";
        else if (!strcmp(r, "MAIN_WRONG")) vn = "người chính trả lời SAI";
        else if (!strcmp(r, "SKIP")) vn = "người chính BỎ QUA";
        printf(C_BOLD "  ▶ Đáp án đúng: %s" C_RESET " — %s%s%s\n", f[2], vn, n > 3 && f[3][0] ? " — " : "", n > 3 ? f[3] : "");
        break; }
    case OP_SCOREBOARD: show_scoreboard(f[0]); break;
    case OP_ELIMINATED: printf(C_RED C_BOLD "  ✗ BẠN BỊ LOẠI (%s). Bạn vẫn xem được tiếp." C_RESET "\n", reason_vn(f[0])); can_answer = 0; break;
    case OP_GAME_OVER: {
        const char *t = f[0];
        printf("\n" C_BOLD C_GREEN "=== KẾT THÚC VÁN ===" C_RESET "\n");
        if (!strcmp(t, "NO_WINNER")) printf("  Không ai chiến thắng.\n");
        else printf("  Người thắng: " C_BOLD "%s" C_RESET " với %s điểm (%s)\n", f[1], n > 2 ? f[2] : "?", t);
        break; }
    default: printf(C_DIM "  [%s] %s" C_RESET "\n", op_name(m->op), m->payload);
    }
}

/* chờ OK/ERR cho yêu cầu đăng nhập (trước khi vào vòng poll) */
static int wait_reply(int want_op, char *role_out)
{
    msg_t m;
    for (;;) {
        int r = recv_msg(fd, &m);
        if (r <= 0) { printf("Mất kết nối.\n"); exit(1); }
        if (m.op == OP_ERR) { char *b = strchr(m.payload, '|'); printf(C_RED "Lỗi %s: %s" C_RESET "\n", m.payload, b ? b + 1 : ""); return -1; }
        if (m.op == OP_OK && atoi(m.payload) == want_op) {
            char *b = strchr(m.payload, '|');
            if (role_out && b) snprintf(role_out, 16, "%s", b + 1);
            return 0;
        }
    }
}

static void auth_loop(void)
{
    for (;;) {
        char choice[16], user[64], pass[64], payload[160], role[16] = "";
        printf("\n1) Đăng nhập   2) Đăng ký   0) Thoát\n");
        read_line("Chọn: ", choice, sizeof choice, 0);
        if (choice[0] == '0') exit(0);
        if (choice[0] != '1' && choice[0] != '2') continue;
        read_line("Tên: ", user, sizeof user, 0);
        read_line("Mật khẩu: ", pass, sizeof pass, 1);
        snprintf(payload, sizeof payload, "%s|%s", user, pass);
        if (choice[0] == '2') {
            send_msg(fd, OP_REGISTER, payload);
            if (wait_reply(OP_REGISTER, NULL) == 0) printf(C_GREEN "Đăng ký thành công, hãy đăng nhập." C_RESET "\n");
        } else {
            send_msg(fd, OP_LOGIN, payload);
            if (wait_reply(OP_LOGIN, role) == 0) {
                snprintf(my_name, sizeof my_name, "%s", user);
                is_admin = strcmp(role, "ADMIN") == 0;
                printf(C_GREEN "Xin chào %s (%s)." C_RESET "\n", user, is_admin ? "admin, chỉ điều khiển" : "người chơi");
                return;
            }
        }
    }
}

static void on_command(char *line)
{
    char cmd[32] = ""; char buf[16];
    sscanf(line, "%31s", cmd);
    for (char *c = cmd; *c; c++) if (*c >= 'A' && *c <= 'Z') *c = (char)(*c + 32);
    if (!cmd[0]) return;
    if (!strcmp(cmd, "quit") || !strcmp(cmd, "q")) { send_msg(fd, OP_LOGOUT, ""); exit(0); }
    if (!strcmp(cmd, "logout")) { send_msg(fd, OP_LOGOUT, ""); printf("Đã gửi LOGOUT.\n"); return; }
    if (!strcmp(cmd, "help") || !strcmp(cmd, "?")) { print_help(); return; }
    if (!strcmp(cmd, "start")) { send_msg(fd, OP_START, ""); return; }
    if (!strcmp(cmd, "skip")) { snprintf(buf, sizeof buf, "%d", cur_round); send_msg(fd, OP_SKIP, buf); return; }
    if (strlen(cmd) == 1 && strchr("abcd", cmd[0])) {
        char p[32]; snprintf(p, sizeof p, "%d|%c", cur_round, cmd[0] - 32);
        send_msg(fd, OP_ANSWER, p); return;
    }
    printf("Lệnh không hiểu. "); print_help();
}

int main(int argc, char **argv)
{
    char host[128] = "127.0.0.1"; int port = 5500, udp = 5501, disc = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-h") && i + 1 < argc) snprintf(host, sizeof host, "%s", argv[++i]);
        else if (!strcmp(argv[i], "-p") && i + 1 < argc) port = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-u") && i + 1 < argc) udp = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-d")) disc = 1;
        else { fprintf(stderr, "Dùng: %s [-h host] [-p port] [-d (tự tìm server bằng UDP broadcast)] [-u udp_port]\n", argv[0]); return 1; }
    }
    if (disc) {
        printf("Đang tìm server bằng UDP broadcast...\n");
        if (discover(host, sizeof host, &port, udp) < 0) { fprintf(stderr, "Không thấy server nào.\n"); return 1; }
        printf("Tìm thấy server %s:%d\n", host, port);
    }
    fd = connect_to(host, port);
    if (fd < 0) { fprintf(stderr, "Không kết nối được %s:%d\n", host, port); return 1; }
    printf(C_BOLD "ĐẤU TRƯỜNG TRI THỨC" C_RESET " — đã kết nối %s:%d\n", host, port);
    auth_loop();
    print_help();

    struct pollfd pf[2] = {{0, POLLIN, 0}, {fd, POLLIN, 0}};
    for (;;) {
        if (poll(pf, 2, -1) < 0) { if (errno == EINTR) continue; break; }
        if (pf[0].revents & POLLIN) {
            char line[256];
            if (!fgets(line, sizeof line, stdin)) { send_msg(fd, OP_LOGOUT, ""); break; }
            on_command(line);
        }
        if (pf[1].revents & (POLLIN | POLLHUP)) {
            ssize_t k = recv(fd, inbuf + inlen, sizeof inbuf - inlen, 0);
            if (k <= 0) { printf("\nServer đã đóng kết nối.\n"); break; }
            inlen += (size_t)k;
            size_t pos = 0; msg_t m; int u;
            while ((u = frame_decode(inbuf + pos, inlen - pos, &m)) > 0) { pos += (size_t)u; on_message(&m); }
            if (u < 0) { printf("Khung sai từ server.\n"); break; }
            memmove(inbuf, inbuf + pos, inlen - pos); inlen -= pos;
            fflush(stdout);
        }
    }
    close(fd);
    return 0;
}
