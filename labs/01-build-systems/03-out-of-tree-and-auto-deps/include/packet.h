#ifndef PACKET_H
#define PACKET_H

/*
 * 数据包结构体定义（被 main.c、writer.c、reader.c 共同包含）：
 *   - writer.c 负责向该结构体写入字段；
 *   - reader.c 负责从该结构体读取字段并打印。
 * 实验中取消 `int version;` 注释，即可观察头文件修改后未全量重编引发的内存错位。
 */
struct Packet {
    int id;
    /* int version; */
    int payload;
};

/* 向 pkt 指向的结构体填入 id 与 payload */
void fill_packet(struct Packet *pkt, int id, int payload);

/* 打印 pkt 的字节大小与各字段内容 */
void dump_packet(const struct Packet *pkt);

#endif /* PACKET_H */
