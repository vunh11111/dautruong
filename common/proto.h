/* proto.h - khung thông điệp nhị phân dùng chung (server, client CLI).
 * Khung: Opcode(1B) | Length(2B, big-endian) | Payload(UTF-8, trường cách nhau '|') */
#ifndef PROTO_H
#define PROTO_H
#include <stdint.h>
#include <stddef.h>

#define MAX_PAYLOAD 4096
#define HDR_LEN 3

enum {
    /* client -> server */
    OP_REGISTER = 0x01, OP_LOGIN = 0x02, OP_LOGOUT = 0x03,
    OP_START = 0x04, OP_ANSWER = 0x05, OP_SKIP = 0x06,
    /* server -> client */
    OP_OK = 0x81, OP_ERR = 0x82, OP_LOBBY = 0x83, OP_GAME_START = 0x84,
    OP_QUESTION = 0x85, OP_SUB_TIME_UP = 0x86, OP_TURN_RESULT = 0x87,
    OP_SCOREBOARD = 0x88, OP_MAIN_IS = 0x89, OP_ELIMINATED = 0x8A,
    OP_GAME_OVER = 0x8B
};

typedef struct {
    uint8_t  op;
    uint16_t len;
    char     payload[MAX_PAYLOAD + 1];   /* luôn kết thúc bằng '\0' */
} msg_t;

/* Mã hóa một khung vào out (cần >= HDR_LEN + len byte). Trả về tổng số byte, 0 nếu quá dài. */
size_t frame_encode(uint8_t op, const char *payload, size_t len, uint8_t *out);

/* Tách một khung từ đầu bộ đệm.
 * Trả về: >0 = số byte đã dùng (đã tách xong 1 khung), 0 = chưa đủ byte, -1 = khung sai. */
int frame_decode(const uint8_t *buf, size_t n, msg_t *m);

/* Gửi/nhận chặn (blocking) cho client CLI. */
int send_n(int fd, const void *buf, size_t n);
int recv_n(int fd, void *buf, size_t n);
int send_msg(int fd, uint8_t op, const char *payload);
int recv_msg(int fd, msg_t *m);          /* 1 = ok, 0 = đóng kết nối, -1 = lỗi */

const char *op_name(uint8_t op);
#endif
