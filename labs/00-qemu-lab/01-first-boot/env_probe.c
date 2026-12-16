#include <stdio.h>        /* printf / fopen / fprintf / perror 等标准输入输出函数 */
#include <stdlib.h>       /* 标准库通用定义 */
#include <sys/utsname.h>  /* struct utsname 与 uname()，用于获取当前系统的内核和主机信息 */
#include <unistd.h>       /* getcwd()、getpid() 等 POSIX 系统调用封装 */

int main(void) {
    /*
     * struct utsname 用来保存内核返回的系统信息：
     *   - nodename : 当前主机名（Hostname）
     *   - sysname  : 操作系统名（例如 Linux）
     *   - release  : 内核版本号
     *   - machine  : CPU 架构（例如 x86_64、aarch64）
     */
    struct utsname info;

    /* 用来存放当前工作目录（Current Working Directory）的路径字符串 */
    char cwd[512];

    /* uname() 向内核查询当前系统信息；返回 0 表示成功，非 0 表示失败 */
    if (uname(&info) != 0) {
        perror("uname");
        return 1;
    }

    /* getcwd() 获取当前进程所在的目录路径；失败时返回 NULL */
    if (getcwd(cwd, sizeof(cwd)) == NULL) {
        perror("getcwd");
        return 1;
    }

    /* 打印当前运行环境信息，用于对比 Host 容器与 QEMU 靶机的隔离边界 */
    printf("=== Environment Probe ===\n");
    printf("Hostname : %s\n", info.nodename);
    printf("Kernel   : %s %s\n", info.sysname, info.release);
    printf("Arch     : %s\n", info.machine);
    printf("PID      : %d\n", getpid()); /* getpid() 返回当前进程在本系统中的进程号 */
    printf("CWD      : %s\n", cwd);

    /*
     * 以追加模式（"a"）打开当前目录下的 run_log.txt：
     *   - 如果文件不存在会自动创建；
     *   - 如果已存在，则在文件末尾追加一行，保留之前的运行记录。
     * 因为开发容器与 QEMU 靶机通过 9P 共享同一目录，两边运行的结果会写入同一个文件。
     */
    FILE *fp = fopen("run_log.txt", "a");
    if (fp != NULL) {
        fprintf(fp, "[%s] kernel=%s pid=%d cwd=%s\n",
                info.nodename, info.release, getpid(), cwd);
        fclose(fp);
        printf("Log      : appended to run_log.txt\n");
    }

    return 0;
}
