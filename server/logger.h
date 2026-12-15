#ifndef LOGGER_H
#define LOGGER_H
/* Ghi log bằng một luồng riêng: các luồng khác chỉ đưa dòng log vào hàng đợi
 * (mutex + condition variable), luồng log mới ghi ra file/stderr/syslog. */
int  log_init(const char *path, int to_stderr, int use_syslog);
void log_msg(const char *level, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
void log_close(void);   /* đợi ghi hết hàng đợi rồi dừng luồng */
#define LOGI(...) log_msg("INFO", __VA_ARGS__)
#define LOGW(...) log_msg("WARN", __VA_ARGS__)
#define LOGE(...) log_msg("ERROR", __VA_ARGS__)
#endif
