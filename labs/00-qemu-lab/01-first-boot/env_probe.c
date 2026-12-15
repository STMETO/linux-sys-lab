#include <stdio.h>
#include <stdlib.h>
#include <sys/utsname.h>
#include <unistd.h>

int main(void) {
    struct utsname info;
    char cwd[512];

    if (uname(&info) != 0) {
        perror("uname");
        return 1;
    }
    if (getcwd(cwd, sizeof(cwd)) == NULL) {
        perror("getcwd");
        return 1;
    }

    printf("=== Environment Probe ===\n");
    printf("Hostname : %s\n", info.nodename);
    printf("Kernel   : %s %s\n", info.sysname, info.release);
    printf("Arch     : %s\n", info.machine);
    printf("PID      : %d\n", getpid());
    printf("CWD      : %s\n", cwd);

    FILE *fp = fopen("run_log.txt", "a");
    if (fp != NULL) {
        fprintf(fp, "[%s] kernel=%s pid=%d cwd=%s\n",
                info.nodename, info.release, getpid(), cwd);
        fclose(fp);
        printf("Log      : appended to run_log.txt\n");
    }
    return 0;
}
