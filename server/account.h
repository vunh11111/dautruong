#ifndef ACCOUNT_H
#define ACCOUNT_H
/* account.txt: mỗi dòng "username password status role"
 *   password = muối$băm (SHA-256 hex), status 1 = hoạt động / 0 = bị khóa, role 1 = admin / 0 = người chơi */
int  acc_load(const char *path);
int  acc_valid_name(const char *s);
int  acc_valid_pass(const char *s);
int  acc_register(const char *name, const char *pass);               /* 0 ok, 1 sai định dạng, 2 trùng tên */
int  acc_login(const char *name, const char *pass, int *is_admin);   /* 0 ok, 3 sai, 4 khóa, 5 đang đăng nhập */
void acc_logout(const char *name);
int  acc_add(const char *name, const char *pass, int role);          /* dùng cho --mkadmin */
int  acc_admin_count(void);
#endif
