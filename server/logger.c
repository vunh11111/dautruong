#include "logger.h"
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <syslog.h>
#include <time.h>

#define QCAP 1024
#define LINE 512

static char queue[QCAP][LINE];
static int qhead, qtail, qcount;
static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t not_empty = PTHREAD_COND_INITIALIZER;
static pthread_t th;
static int running, started, g_stderr, g_syslog;
static FILE *fp;

static void *writer(void *arg)
{
    (void)arg;
    char line[LINE];
    pthread_mutex_lock(&mu);
    for (;;) {
        while (qcount == 0 && running) pthread_cond_wait(&not_empty, &mu);
        if (qcount == 0 && !running) break;
        memcpy(line, queue[qhead], LINE);
        qhead = (qhead + 1) % QCAP; qcount--;
        pthread_mutex_unlock(&mu);          /* ghi file ngoài vùng khóa */
        if (fp) { fputs(line, fp); fputc('\n', fp); fflush(fp); }
        if (g_stderr) fprintf(stderr, "%s\n", line);
        if (g_syslog) syslog(LOG_INFO, "%s", line);
        pthread_mutex_lock(&mu);
    }
    pthread_mutex_unlock(&mu);
    return NULL;
}

int log_init(const char *path, int to_stderr, int use_syslog)
{
    g_stderr = to_stderr; g_syslog = use_syslog;
    if (path) { fp = fopen(path, "a"); if (!fp) return -1; }
    if (use_syslog) openlog("dautruong", LOG_PID, LOG_DAEMON);
    running = 1;
    if (pthread_create(&th, NULL, writer, NULL) != 0) return -1;
    started = 1;
    return 0;
}

void log_msg(const char *level, const char *fmt, ...)
{
    char body[LINE - 40], line[LINE], ts[24];
    va_list ap;
    va_start(ap, fmt); vsnprintf(body, sizeof body, fmt, ap); va_end(ap);
    time_t t = time(NULL); struct tm tm; localtime_r(&t, &tm);
    strftime(ts, sizeof ts, "%Y-%m-%d %H:%M:%S", &tm);
    snprintf(line, sizeof line, "%s [%s] %s", ts, level, body);
    pthread_mutex_lock(&mu);
    if (qcount < QCAP) {                    /* đầy thì bỏ dòng mới, không chặn game */
        memcpy(queue[qtail], line, LINE);
        qtail = (qtail + 1) % QCAP; qcount++;
        pthread_cond_signal(&not_empty);
    }
    pthread_mutex_unlock(&mu);
}

void log_close(void)
{
    if (!started) return;
    pthread_mutex_lock(&mu);
    running = 0;
    pthread_cond_broadcast(&not_empty);
    pthread_mutex_unlock(&mu);
    pthread_join(th, NULL);
    started = 0;
    if (fp) { fclose(fp); fp = NULL; }
    if (g_syslog) closelog();
}
