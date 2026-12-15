/* spectator.c - khán giả: tham gia nhóm multicast 239.255.42.99:5502 và in mọi sự kiện công khai
 * (câu hỏi, kết quả, bảng điểm). Nhiều khán giả cùng nghe một luồng, server chỉ gửi một lần (bậc 8). */
#include <arpa/inet.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

int main(int argc, char **argv)
{
    int port = argc > 1 ? atoi(argv[1]) : 5502;
    int s = socket(AF_INET, SOCK_DGRAM, 0), on = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
#ifdef SO_REUSEPORT
    setsockopt(s, SOL_SOCKET, SO_REUSEPORT, &on, sizeof on);
#endif
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons((uint16_t)port), .sin_addr.s_addr = htonl(INADDR_ANY)};
    if (bind(s, (struct sockaddr *)&a, sizeof a) < 0) { perror("bind"); return 1; }
    struct ip_mreq mr;
    inet_pton(AF_INET, "239.255.42.99", &mr.imr_multiaddr);
    mr.imr_interface.s_addr = htonl(INADDR_ANY);
    if (setsockopt(s, IPPROTO_IP, IP_ADD_MEMBERSHIP, &mr, sizeof mr) < 0) { perror("IP_ADD_MEMBERSHIP"); return 1; }
    printf("Khán giả: đang nghe 239.255.42.99:%d ...\n", port);
    fflush(stdout);
    char b[1024];
    for (;;) {
        ssize_t k = recv(s, b, sizeof b - 1, 0);
        if (k < 0) { perror("recv"); return 1; }
        b[k] = '\0';
        printf("%s\n", b); fflush(stdout);
    }
}
