#include "account.h"
#include "logger.h"
#include "sha256.h"
#include <ctype.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define MAX_FAILS 3

typedef struct {
    char name[17];
    char pass[100];     /* muối$băm */
    int  status, role;
    int  fails;         /* số lần sai liên tiếp (chỉ trong bộ nhớ) */
    int  online;
} account_t;

static account_t *acc;
static int nacc, capacc;
static char acc_path[512];

static void hex(const uint8_t *in, size_t n, char *out)
{
    static const char *d = "0123456789abcdef";
    for (size_t i = 0; i < n; i++) { out[2*i] = d[in[i] >> 4]; out[2*i+1] = d[in[i] & 15]; }
    out[2*n] = '\0';
}

static void hash_pass(const char *salt, const char *pass, char out[65])
{
    char buf[128]; uint8_t dg[32];
    int n = snprintf(buf, sizeof buf, "%s%s", salt, pass);
    sha256((const uint8_t *)buf, (size_t)n, dg);
    hex(dg, 32, out);
}

static void make_stored(const char *pass, char *out, size_t cap)
{
    uint8_t rnd[8]; char salt[17], h[65];
    FILE *f = fopen("/dev/urandom", "rb");
    if (!f || fread(rnd, 1, sizeof rnd, f) != sizeof rnd) { for (int i = 0; i < 8; i++) rnd[i] = (uint8_t)rand(); }
    if (f) fclose(f);
    hex(rnd, 8, salt);
    hash_pass(salt, pass, h);
    snprintf(out, cap, "%s$%s", salt, h);
}

static int check_stored(const char *stored, const char *pass)
{
    char salt[17], h[65];
    const char *dollar = strchr(stored, '$');
    if (!dollar || dollar - stored != 16) return 0;
    memcpy(salt, stored, 16); salt[16] = '\0';
    hash_pass(salt, pass, h);
    return strcmp(h, dollar + 1) == 0;
}

static int save(void)
{
    char tmp[600];
    snprintf(tmp, sizeof tmp, "%s.tmp", acc_path);
    FILE *f = fopen(tmp, "w");
    if (!f) return -1;
    for (int i = 0; i < nacc; i++)
        fprintf(f, "%s %s %d %d\n", acc[i].name, acc[i].pass, acc[i].status, acc[i].role);
    fclose(f);
    return rename(tmp, acc_path);
}

static account_t *find(const char *name)
{
    for (int i = 0; i < nacc; i++) if (strcmp(acc[i].name, name) == 0) return &acc[i];
    return NULL;
}

static account_t *append(void)
{
    if (nacc == capacc) {
        capacc = capacc ? capacc * 2 : 16;
        acc = realloc(acc, (size_t)capacc * sizeof *acc);
        if (!acc) { perror("realloc"); exit(1); }
    }
    memset(&acc[nacc], 0, sizeof acc[nacc]);
    return &acc[nacc++];
}

int acc_load(const char *path)
{
    snprintf(acc_path, sizeof acc_path, "%s", path);
    FILE *f = fopen(path, "r");
    if (!f) return 0;                    /* chưa có file: coi như rỗng */
    char line[256];
    while (fgets(line, sizeof line, f)) {
        char n[64], p[128]; int st, role;
        if (sscanf(line, "%63s %127s %d %d", n, p, &st, &role) != 4) continue;
        if (!acc_valid_name(n) || find(n)) continue;
        account_t *a = append();
        snprintf(a->name, sizeof a->name, "%.16s", n);
        snprintf(a->pass, sizeof a->pass, "%.99s", p);
        a->status = st; a->role = role ? 1 : 0;
    }
    fclose(f);
    return nacc;
}

int acc_valid_name(const char *s)
{
    size_t n = strlen(s);
    if (n < 3 || n > 16) return 0;
    for (size_t i = 0; i < n; i++) if (!isalnum((unsigned char)s[i]) && s[i] != '_') return 0;
    return 1;
}

int acc_valid_pass(const char *s)
{
    size_t n = strlen(s);
    if (n < 3 || n > 32) return 0;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c <= 32 || c == '|' || c == 127) return 0;
    }
    return 1;
}

int acc_add(const char *name, const char *pass, int role)
{
    if (!acc_valid_name(name) || !acc_valid_pass(pass)) return 1;
    if (find(name)) return 2;
    account_t *a = append();
    snprintf(a->name, sizeof a->name, "%s", name);
    make_stored(pass, a->pass, sizeof a->pass);
    a->status = 1; a->role = role ? 1 : 0;
    return save() == 0 ? 0 : 1;
}

int acc_register(const char *name, const char *pass) { return acc_add(name, pass, 0); }

int acc_login(const char *name, const char *pass, int *is_admin)
{
    account_t *a = find(name);
    if (!a) return 3;
    if (a->status == 0) return 4;
    if (!check_stored(a->pass, pass)) {
        if (++a->fails >= MAX_FAILS) {
            a->status = 0; save();
            LOGW("tai khoan %s bi khoa (sai mat khau %d lan)", a->name, MAX_FAILS);
            return 4;
        }
        return 3;
    }
    if (a->online) return 5;
    a->fails = 0; a->online = 1;
    *is_admin = a->role;
    return 0;
}

void acc_logout(const char *name)
{
    account_t *a = find(name);
    if (a) a->online = 0;
}

int acc_admin_count(void)
{
    int c = 0;
    for (int i = 0; i < nacc; i++) if (acc[i].role && acc[i].status) c++;
    return c;
}
