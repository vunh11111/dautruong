# Đấu trường tri thức – IT4062

Gameshow đố vui trực tuyến, tối đa 100 người chơi. Hai giao diện dùng chung một server C:
**CLI** (C thuần, Linux) và **Web** (trình duyệt, qua gateway Node.js). Luật và giao thức nằm trong tài liệu
"Đặc tả luật và giao thức"; code bám đúng từng opcode và mã lỗi trong đó.

## Cài và chạy

```bash
sudo apt install build-essential nodejs npm      # Ubuntu / WSL
./run.sh                                         # build, chạy server (cổng 5500) và web (cổng 8080)
```
- Web: mở http://localhost:8080 (đăng ký rồi đăng nhập). Có thể mở nhiều tab để thử nhiều người.
- CLI: `./bin/client` (hoặc `./bin/client -h IP -p 5500`, hoặc `./bin/client -d` để tự tìm server bằng UDP broadcast).
- Khán giả: `./bin/spectator` (nghe kênh multicast 239.255.42.99:5502, chỉ xem).
- Admin mặc định: `admin` / `admin123`. Đổi/thêm: `./bin/server --mkadmin TEN MATKHAU`. **Chỉ admin mới bấm được START** và admin không chơi.
- Chạy nền (daemon): `./bin/server -D -P server.pid -l /đường/dẫn/server.log`, dừng bằng `kill $(cat server.pid)`.
- Chạy thử nhanh (rút ngắn thời gian): `./bin/server --qual 5 --sub 5 --main 10 --pause 1000`.

Tùy chọn server: `-p` cổng TCP, `-a` account.txt, `-q` questions.txt, `-l` file log, `-D` daemon, `-P` pid file,
`--udp`/`--mcast` cổng discovery/multicast.

## Kiểm thử

```bash
make && python3 tests/scenarios.py        # 6 kịch bản theo đặc tả (ví dụ 1-4, bỏ qua, rớt mạng, lỗi giao thức)
python3 tests/bot.py --bots 100           # thử tải: 100 bot chơi hết một ván (server đang chạy, có admin)
```
`tests/web_e2e.js` chơi một ván trên giao diện web bằng Playwright (cần `npm i playwright`).

## Cấu trúc và nơi dùng kiến thức môn học

| File | Nội dung | Bậc trong sổ tay |
|---|---|---|
| `common/proto.c/.h` | khung `Opcode(1B) | Length(2B, htons) | Payload`, `frame_decode` gom byte, `send_n/recv_n` | 2, 3, 4 |
| `server/server.c` | một luồng `poll()`, socket non-blocking, bộ đệm vào/ra riêng từng client, UDP discovery, multicast, daemon (fork 2 lần, `setsid`, PID file, SIGTERM) | 5, 6, 7, 8 |
| `server/game.c` | máy trạng thái LOBBY → QUALIFY → MAIN_TURN → GAME_OVER, tính điểm, đồng hồ do server giữ, xếp thứ tự bằng `CLOCK_MONOTONIC` | 5 |
| `server/account.c`, `sha256.c` | `account.txt` (`username muối$băm status role`), khóa sau 3 lần sai, băm SHA-256 có muối | HW1/HW5 |
| `server/logger.c` | luồng ghi log riêng, hàng đợi mutex + condvar | 6 |
| `client/client.c` | CLI: `poll()` trên stdin và socket, tự tìm server bằng UDP broadcast | 4, 8 |
| `client/spectator.c` | khán giả nghe multicast | 8 |
| `gateway/gateway.js` | WebSocket/JSON ↔ TCP nhị phân; mỗi tab một kết nối TCP | 9 |
| `web/index.html` | giao diện web một file | 9 |
| `tests/` | bot Python + kịch bản kiểm thử | |

## Quyết định thiết kế cần nói khi trình bày
- **Server quyết định mọi thứ**: giờ, thứ tự trả lời (lúc gói ANSWER đến server), đúng/sai, điểm. Client chỉ hiển thị.
- **`round`** trong ANSWER/SKIP chặn gói cũ đến muộn (ERR 11).
- **Đơn luồng + poll** nên không cần khóa cho trạng thái game; chỉ luồng log có mutex.
- Đáp án phụ **không lộ** cho đến lúc tính điểm; OK của ANSWER chỉ xác nhận đã nhận.

## Giới hạn đã biết (nên tự nêu trước khi cô hỏi)
- Mật khẩu **được băm khi lưu** nhưng **đi dạng rõ trên mạng** (chưa có TLS).
- Mất kết nối giữa trận là bị loại, **chưa hỗ trợ vào lại**; tải lại trang web cũng tính là mất kết nối.
- Người chính rớt mạng **trong lúc nghỉ giữa hai câu** (chưa có câu hỏi để tính sai): server chọn lại người chính bằng một vòng chọn mới. Đặc tả chưa nói trường hợp này.
- Phụ gửi ANSWER sau khi hết 30 giây nhận ERR 11 ("quá giờ hoặc sai vòng"); đặc tả chưa có mã lỗi riêng cho hết giờ.
- Khi hết câu hỏi (64 câu, không lặp), ván kết thúc `OUT_OF_QUESTIONS`, người điểm cao nhất thắng.
- Thời gian nghỉ giữa các câu (3 giây) là thêm vào để người chơi kịp đọc kết quả; đổi bằng `--pause`.
- Multicast cần mạng cho phép (WSL2 mặc định hay chặn broadcast/multicast giữa máy; chạy trong cùng máy vẫn được).

## Gợi ý chia việc cho 3 người
1. **Giao thức + server**: `proto.c`, `server.c`, `logger.c`, daemon.
2. **Luật chơi**: `game.c`, `account.c`, đọc kỹ đặc tả mục 1–2 và đối chiếu với `tests/scenarios.py`.
3. **Client + web**: `client.c`, `spectator.c`, `gateway.js`, `index.html`.
Mỗi người nên đọc hết file của hai người còn lại ít nhất một lần để trả lời được câu hỏi của cô.
