#include "proto.h"
#include <arpa/inet.h>
#include <errno.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

size_t frame_encode(uint8_t op, const char *payload, size_t len, uint8_t *out)
{
    if (len > MAX_PAYLOAD) return 0;
    uint16_t nlen = htons((uint16_t)len);
    out[0] = op;
    memcpy(out + 1, &nlen, 2);
    if (len) memcpy(out + HDR_LEN, payload, len);
    return HDR_LEN + len;
}

int frame_decode(const uint8_t *buf, size_t n, msg_t *m)
{
    if (n < HDR_LEN) return 0;
    uint16_t nlen;
    memcpy(&nlen, buf + 1, 2);
    size_t len = ntohs(nlen);
    if (len > MAX_PAYLOAD) return -1;
    if (n < HDR_LEN + len) return 0;
    m->op = buf[0];
    m->len = (uint16_t)len;
    memcpy(m->payload, buf + HDR_LEN, len);
    m->payload[len] = '\0';
    return (int)(HDR_LEN + len);
}

int send_n(int fd, const void *buf, size_t n)
{
    const char *p = buf;
    while (n > 0) {
        ssize_t k = send(fd, p, n, MSG_NOSIGNAL);
        if (k < 0) { if (errno == EINTR) continue; return -1; }
        p += k; n -= (size_t)k;
    }
    return 0;
}

int recv_n(int fd, void *buf, size_t n)
{
    char *p = buf;
    size_t got = 0;
    while (got < n) {
        ssize_t k = recv(fd, p + got, n - got, 0);
        if (k == 0) return 0;
        if (k < 0) { if (errno == EINTR) continue; return -1; }
        got += (size_t)k;
    }
    return 1;
}

int send_msg(int fd, uint8_t op, const char *payload)
{
    uint8_t buf[HDR_LEN + MAX_PAYLOAD];
    size_t len = payload ? strlen(payload) : 0;
    size_t total = frame_encode(op, payload, len, buf);
    if (!total) return -1;
    return send_n(fd, buf, total);
}

int recv_msg(int fd, msg_t *m)
{
    uint8_t hdr[HDR_LEN];
    int r = recv_n(fd, hdr, HDR_LEN);
    if (r <= 0) return r;
    uint16_t nlen;
    memcpy(&nlen, hdr + 1, 2);
    size_t len = ntohs(nlen);
    if (len > MAX_PAYLOAD) return -1;
    m->op = hdr[0];
    m->len = (uint16_t)len;
    if (len) { r = recv_n(fd, m->payload, len); if (r <= 0) return r; }
    m->payload[len] = '\0';
    return 1;
}

const char *op_name(uint8_t op)
{
    switch (op) {
    case OP_REGISTER: return "REGISTER"; case OP_LOGIN: return "LOGIN";
    case OP_LOGOUT: return "LOGOUT"; case OP_START: return "START";
    case OP_ANSWER: return "ANSWER"; case OP_SKIP: return "SKIP";
    case OP_OK: return "OK"; case OP_ERR: return "ERR";
    case OP_LOBBY: return "LOBBY"; case OP_GAME_START: return "GAME_START";
    case OP_QUESTION: return "QUESTION"; case OP_SUB_TIME_UP: return "SUB_TIME_UP";
    case OP_TURN_RESULT: return "TURN_RESULT"; case OP_SCOREBOARD: return "SCOREBOARD";
    case OP_MAIN_IS: return "MAIN_IS"; case OP_ELIMINATED: return "ELIMINATED";
    case OP_GAME_OVER: return "GAME_OVER";
    default: return "?";
    }
}
