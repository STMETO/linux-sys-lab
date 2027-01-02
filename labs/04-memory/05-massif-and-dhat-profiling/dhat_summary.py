#!/usr/bin/env python3
"""在无浏览器的容器 / SSH 终端中，将 DHAT 生成的 dhat.out (JSON) 解析为可读的分配点/拷贝点报表。"""
import json
import sys

path = sys.argv[1] if len(sys.argv) > 1 else "dhat.out"
with open(path, "r", encoding="utf-8") as f:
    data = json.load(f)

ftbl = data["ftbl"]
mode = data.get("mode", "heap")
tu = data.get("tu", "instrs")
pps = sorted(data["pps"], key=lambda p: p.get("tb", 0), reverse=True)

print(f"Command : {data['cmd']} (PID {data['pid']}, mode={mode})")
if "tg" in data:
    print(f"Peak t-gmax @ {data['tg']:,} {tu}, End t-end @ {data['te']:,} {tu}\n")
else:
    print(f"End t-end @ {data['te']:,} {tu}\n")

for idx, pp in enumerate(pps, 1):
    tb, tbk = pp.get("tb", 0), pp.get("tbk", 0)
    if mode == "heap":
        mb, mbk = pp.get("mb", 0), pp.get("mbk", 0)
        rb, wb = pp.get("rb", 0), pp.get("wb", 0)
        avg_life = (pp.get("tl", 0) // tbk) if tbk else 0
        read_ratio = (rb / tb * 100.0) if tb else 0.0
        write_ratio = (wb / tb * 100.0) if tb else 0.0
        print(f"[PP #{idx}] Total: {tb:,} B in {tbk:,} blocks | Peak(t-gmax): {mb:,} B in {mbk:,} blocks")
        print(f"        Reads: {rb:,} B ({read_ratio:.2f}% of Total) | Writes: {wb:,} B ({write_ratio:.2f}% of Total) | Avg life: {avg_life:,} {tu}")
    else:
        print(f"[PP #{idx}] Copied: {tb:,} B across {tbk:,} calls")
    for fi in pp["fs"][:3]:
        print(f"          -> {ftbl[fi]}")
    print()
