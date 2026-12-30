#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    int user_id;
    int is_admin;   /* 0 = 普通用户，1 = 管理员 */
} UserSession;

typedef struct {
    int job_id;
    int priority;   /* 与 UserSession 大小相同（8 字节），字段偏移也恰好对齐 */
} BgJob;

__attribute__((noinline))
static void close_session(UserSession *s)
{
    /* 释放了会话内存，但调用方手里的指针未置 NULL，埋下悬垂指针隐患 */
    free(s);
}

/* 场景 1：堆内存释放后使用（Heap-Use-After-Free） */
__attribute__((noinline))
static void demo_uaf(void)
{
    UserSession *sess = (UserSession *)malloc(sizeof(UserSession));
    if (!sess) return;
    sess->user_id = 1001;
    sess->is_admin = 0;

    close_session(sess);   /* 第 1 次释放：sess 变成悬垂指针（dangling pointer） */

    /* 紧接着申请同样 8 字节的新对象：普通分配器往往立刻把刚释放的同一块地址复用给 job */
    BgJob *job = (BgJob *)malloc(sizeof(BgJob));
    if (!job) return;
    job->job_id = 77;
    job->priority = 1;

    printf("[uaf] sess=%p, job=%p\n", (void *)sess, (void *)job);
    /* 缺陷：继续通过早已释放的旧指针 sess 读取 is_admin！ */
    printf("[uaf] dangling sess->is_admin = %d (exit without crash!)\n", sess->is_admin);

    free(job);
}

/* 场景 2：双重释放（Double-Free） */
__attribute__((noinline))
static void demo_double_free(void)
{
    UserSession *sess = (UserSession *)malloc(sizeof(UserSession));
    if (!sess) return;
    sess->user_id = 1002;
    sess->is_admin = 0;

    close_session(sess);   /* 辅助函数内部已经 free 了一次 */
    free(sess);            /* 缺陷：外层调用者不知情，又重复 free 了第二次！ */
}

__attribute__((noinline))
static void release_payload(void *ptr)
{
    /* 缺陷：调用方传入的是跳过 8 字节包头后的中间地址，而非 malloc 返回的首地址 */
    free(ptr);
}

/* 场景 3：非法释放（Invalid-Free：释放非 malloc 首地址，例如指针偏移或栈地址） */
__attribute__((noinline))
static void demo_invalid_free(void)
{
    char *buf = (char *)malloc(32);
    if (!buf) return;
    char *payload = buf + 8;   /* 跳过 8 字节包头，指向块中间 */
    release_payload(payload);
}

/* 场景 4：离开局部 {} 作用域后使用栈变量（Stack-Use-After-Scope，影子字节 f8） */
__attribute__((noinline))
static void demo_use_after_scope(int flag)
{
    const int *saved_ptr = NULL;

    if (flag > 0) {
        int local_cfg[4] = {11, 22, 33, 44};
        saved_ptr = local_cfg;   /* 把内层大括号局部数组的地址逃逸到了外层指针 */
    }   /* <-- 跨过这个右大括号，local_cfg 的生命周期就已经结束了！ */

    /* 缺陷：虽然函数还没 return，但 local_cfg 已离开作用域，随时可能被后续局部变量复用覆盖 */
    printf("[scope] saved_ptr[0] = %d (exit without crash!)\n", saved_ptr[0]);
}

/* 辅助把局部栈地址写进外部指针（模拟真实工程中误把局部结构体注册进全局回调队列） */
__attribute__((noinline))
static void leak_frame_addr(const int **out_ptr)
{
    int frame_cfg[4] = {100, 200, 300, 400};
    *out_ptr = frame_cfg;
}   /* <-- 函数返回，整个栈帧已被销毁！ */

/* 场景 5：函数返回后使用已销毁的栈帧内存（Stack-Use-After-Return，影子字节 f5） */
__attribute__((noinline))
static void demo_use_after_return(void)
{
    const int *dangling = NULL;
    leak_frame_addr(&dangling);

    /* 缺陷：读取已经返回销毁的子函数栈帧数据 */
    printf("[return] dangling[0] = %d (exit without crash!)\n", dangling[0]);
}

int main(int argc, char *argv[])
{
    const char *mode = (argc >= 2) ? argv[1] : "uaf";

    if (strcmp(mode, "uaf") == 0) {
        demo_uaf();
    } else if (strcmp(mode, "double") == 0) {
        demo_double_free();
    } else if (strcmp(mode, "badfree") == 0) {
        demo_invalid_free();
    } else if (strcmp(mode, "scope") == 0) {
        demo_use_after_scope(1);
    } else if (strcmp(mode, "return") == 0) {
        demo_use_after_return();
    } else {
        fprintf(stderr, "Usage: %s [uaf|double|badfree|scope|return]\n", argv[0]);
        return 1;
    }

    return 0;
}
