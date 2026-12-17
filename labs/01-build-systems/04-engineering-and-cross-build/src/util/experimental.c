/*
 * 未完成的草稿文件：用来演示 Makefile 中 $(filter-out ...) 如何从 wildcard
 * 扫描出的列表里精确剔除不需要参与编译的文件。
 * 如果不小心把它编进了主程序，下面的 #error 会立刻在编译阶段报错提醒。
 */
#error "experimental.c should be excluded by filter-out in Makefile!"
