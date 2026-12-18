#ifndef SYSLAB_CORE_INTERNAL_H
#define SYSLAB_CORE_INTERNAL_H

/*
 * 私有内部常量：放在 src/ 下并通过 PRIVATE include 目录隐藏。
 * 只有 libs/core 自己内部编译时能看到它，下游的 codec 与 app 无法包含此文件。
 */
#define CORE_HASH_MULTIPLIER 31u

#endif /* SYSLAB_CORE_INTERNAL_H */
