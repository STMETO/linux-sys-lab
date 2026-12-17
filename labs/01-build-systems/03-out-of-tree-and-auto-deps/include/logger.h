#ifndef LOGGER_H
#define LOGGER_H

/*
 * 阶段日志接口（仅被 main.c 和 logger.c 包含，writer.c 与 reader.c 不包含它）：
 * 用于验证自动头文件依赖只会精确重编受影响的目标文件，而不会误编无关文件。
 */
void log_stage(const char *msg);

#endif /* LOGGER_H */
