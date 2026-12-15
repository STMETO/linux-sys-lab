#define _POSIX_C_SOURCE 200809L
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

static volatile sig_atomic_t g_running = 1;
static volatile sig_atomic_t g_dump_stats = 0;

static void handle_sigterm(int sig) {
    (void)sig;
    g_running = 0;
}

static void handle_sigusr1(int sig) {
    (void)sig;
    g_dump_stats = 1;
}

int main(void) {
    struct sigaction sa_term = {0};
    sa_term.sa_handler = handle_sigterm;
    sigaction(SIGTERM, &sa_term, NULL);
    sigaction(SIGINT, &sa_term, NULL);

    struct sigaction sa_usr1 = {0};
    sa_usr1.sa_handler = handle_sigusr1;
    sigaction(SIGUSR1, &sa_usr1, NULL);

    FILE *logfp = fopen("/tmp/heartbeat.log", "w");
    if (!logfp) {
        perror("fopen /tmp/heartbeat.log");
        return 1;
    }

    int count = 0;
    printf("heartbeat started: pid=%d, log=/tmp/heartbeat.log\n", getpid());
    printf("Send SIGUSR1 to print stats, SIGTERM or Ctrl+C to stop.\n");
    fflush(stdout);

    while (g_running) {
        count++;
        fprintf(logfp, "beat=%d pid=%d\n", count, getpid());
        fflush(logfp);

        printf("[beat #%03d] alive (pid=%d)\n", count, getpid());
        fflush(stdout);

        if (g_dump_stats) {
            g_dump_stats = 0;
            printf(">>> [SIGUSR1 received] total beats so far: %d <<<\n", count);
            fflush(stdout);
        }
        sleep(1);
    }

    printf("heartbeat exiting cleanly after %d beats.\n", count);
    fclose(logfp);
    return 0;
}
