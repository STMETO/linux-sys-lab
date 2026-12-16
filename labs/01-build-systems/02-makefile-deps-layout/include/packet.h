#ifndef PACKET_H
#define PACKET_H

/*
 * 演示自动头文件依赖的关键结构体：
 * writer.c 按此结构体写入字段，reader.c 按此结构体读取字段。
 * 实验过程中，你可以取消下面 `int version;` 行的注释，
 * 观察缺少头文件依赖时增量编译产生的内存错位现象。
 */
struct Packet {
    int id;
    /* int version; */
    int payload;
};

/* 在 writer.c 中填充一个数据包 */
void fill_packet(struct Packet *pkt, int id, int payload);

/* 在 reader.c 中打印数据包内容 */
void dump_packet(const struct Packet *pkt);

#endif /* PACKET_H */
