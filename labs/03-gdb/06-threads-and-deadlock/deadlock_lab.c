#define _GNU_SOURCE
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

/* 两把保护不同资源的互斥锁：加锁顺序不一致时会形成经典 AB-BA 死锁 */
static pthread_mutex_t g_lock_a = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t g_lock_b = PTHREAD_MUTEX_INITIALIZER;

/* 共享统计变量：heartbeat 线程每秒自增，用于演示“部分线程卡死、但整个进程并未崩溃” */
static volatile int g_heartbeat = 0;
static volatile int g_running = 1;
static int g_shared_data = 0;

/* 线程 2：后台心跳线程（不抢 A/B 锁，即使发生死锁它依然正常运转） */
static void *heartbeat_thread(void *arg)
{
    (void)arg;
    pthread_setname_np(pthread_self(), "heartbeat");

    while (g_running) {
        g_heartbeat++;
        usleep(200000);   /* 每 200ms 跳动一次 */
    }
    return NULL;
}

/* 线程 3（死锁模式）：先锁 A，短暂停顿后再申请锁 B */
static void *worker_ab(void *arg)
{
    (void)arg;
    pthread_setname_np(pthread_self(), "worker_ab");

    printf("[worker_ab] acquiring lock A...\n");
    fflush(stdout);
    pthread_mutex_lock(&g_lock_a);

    /* 故意停顿 100ms，确保 worker_ba 有足够时间先拿到锁 B，稳定复现死锁 */
    usleep(100000);

    printf("[worker_ab] holding lock A, waiting for lock B...\n");
    fflush(stdout);
    pthread_mutex_lock(&g_lock_b);   /* 卡死点：B 已被 worker_ba 占住 */

    g_shared_data += 10;
    pthread_mutex_unlock(&g_lock_b);
    pthread_mutex_unlock(&g_lock_a);
    return NULL;
}

/* 线程 4（死锁模式）：加锁顺序相反——先锁 B，短暂停顿后再申请锁 A */
static void *worker_ba(void *arg)
{
    (void)arg;
    pthread_setname_np(pthread_self(), "worker_ba");

    printf("[worker_ba] acquiring lock B...\n");
    fflush(stdout);
    pthread_mutex_lock(&g_lock_b);

    usleep(100000);

    printf("[worker_ba] holding lock B, waiting for lock A...\n");
    fflush(stdout);
    pthread_mutex_lock(&g_lock_a);   /* 卡死点：A 已被 worker_ab 占住 */

    g_shared_data += 20;
    pthread_mutex_unlock(&g_lock_a);
    pthread_mutex_unlock(&g_lock_b);
    return NULL;
}

/* 安全模式工作线程（./deadlock_lab step）：统一先锁 A 再锁 B，用于练习 scheduler-locking */
static void *worker_safe(void *arg)
{
    const char *name = (const char *)arg;
    pthread_setname_np(pthread_self(), name);

    for (int i = 1; i <= 3; i++) {
        pthread_mutex_lock(&g_lock_a);
        pthread_mutex_lock(&g_lock_b);
        g_shared_data += i;
        printf("[%s] round %d: shared_data=%d\n", name, i, g_shared_data);
        fflush(stdout);
        pthread_mutex_unlock(&g_lock_b);
        pthread_mutex_unlock(&g_lock_a);
        usleep(100000);
    }
    return NULL;
}

int main(int argc, char *argv[])
{
    int safe_mode = (argc >= 2 && strcmp(argv[1], "step") == 0);
    pthread_t t_hb, t_1, t_2;

    printf("[main] pid=%d, mode=%s\n", getpid(), safe_mode ? "step" : "deadlock");
    fflush(stdout);

    pthread_create(&t_hb, NULL, heartbeat_thread, NULL);

    if (safe_mode) {
        pthread_create(&t_1, NULL, worker_safe, "worker_1");
        pthread_create(&t_2, NULL, worker_safe, "worker_2");
    } else {
        pthread_create(&t_1, NULL, worker_ab, NULL);
        pthread_create(&t_2, NULL, worker_ba, NULL);
    }

    pthread_join(t_1, NULL);
    pthread_join(t_2, NULL);

    g_running = 0;
    pthread_join(t_hb, NULL);

    printf("[main] all done: shared_data=%d, heartbeat=%d\n",
           g_shared_data, g_heartbeat);
    return 0;
}
