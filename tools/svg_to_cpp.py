#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
把 Clawd 的 SVG 动作文件解析成 Arduino C++ 绘制代码。
解析 <rect> 和 <circle>，正确处理 fill 继承（<g fill=...> 分组）。
输出 CrabRect 数组（rect）+ 圆点数组（circle）。
"""
import argparse
import re, sys, os

# 颜色名 → RGB565（16 位）
def hex_to_rgb565(h):
    h = h.lstrip('#')
    if len(h) == 3:  # 3 位简写 #RGB → #RRGGBB
        h = h[0]*2 + h[1]*2 + h[2]*2
    r = int(h[0:2], 16); g = int(h[2:4], 16); b = int(h[4:6], 16)
    return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3)

def rgb565_to_c(v):
    return f"0x{v:04X}"

# 已知颜色的 RGB565（用上面的函数算，脚本运行时打印）
COLOR_CACHE = {}

def parse_svg(path):
    txt = open(path, encoding='utf-8').read()
    # 移除 <defs> 和 <style> 块（避免干扰）
    txt = re.sub(r'<defs>.*?</defs>', '', txt, flags=re.DOTALL)
    txt = re.sub(r'<style>.*?</style>', '', txt, flags=re.DOTALL)
    txt = re.sub(r'<text\b.*?</text>', '', txt, flags=re.DOTALL)

    # 逐个解析元素，跟踪 fill 继承栈
    rects = []   # (x, y, w, h, fill_hex)
    circles = [] # (cx, cy, r, fill_hex)

    # 用正则匹配所有 <g ...> 和 </g> 和 <rect> <circle>，按顺序处理
    tokens = re.findall(r'<g\b[^>]*>|</g>|<rect\b[^>]*/?>|<circle\b[^>]*/?>', txt)
    fill_stack = [None]

    for tok in tokens:
        if tok.startswith('</g>'):
            if len(fill_stack) > 1:
                fill_stack.pop()
            continue
        if tok.startswith('<g'):
            m = re.search(r'fill="([^"]+)"', tok)
            parent = fill_stack[-1]
            fill_stack.append(m.group(1) if m else parent)
            continue
        if tok.startswith('<rect'):
            m = re.search(r'fill="([^"]+)"', tok)
            fill = m.group(1) if m else fill_stack[-1]
            x = re.search(r'x="([-\d.]+)"', tok)
            y = re.search(r'y="([-\d.]+)"', tok)
            w = re.search(r'width="([-\d.]+)"', tok)
            h = re.search(r'height="([-\d.]+)"', tok)
            if x and y and w and h and fill and fill.startswith('#'):
                rects.append((float(x.group(1)), float(y.group(1)),
                              float(w.group(1)), float(h.group(1)), fill))
            continue
        if tok.startswith('<circle'):
            m = re.search(r'fill="([^"]+)"', tok)
            fill = m.group(1) if m else fill_stack[-1]
            cx = re.search(r'cx="([-\d.]+)"', tok)
            cy = re.search(r'cy="([-\d.]+)"', tok)
            r = re.search(r'r="([-\d.]+)"', tok)
            if cx and cy and r and fill and fill.startswith('#'):
                circles.append((float(cx.group(1)), float(cy.group(1)),
                                float(r.group(1)), fill))
            continue

    return rects, circles


def is_body_rect(x, y, w, h, fill):
    """判断是否为螃蟹本体（身体/腿/臂/眼睛/阴影），这些需过滤掉，用固件已有的本体绘制。"""
    # 阴影：x≈3 y=15 w=9 h=1
    if abs(x-3) < 0.6 and abs(y-15) < 0.6 and abs(w-9) < 0.6 and abs(h-1) < 0.6:
        return True
    # 身体 torso：x≈2 y=6 w=11 h=7
    if abs(x-2) < 0.6 and abs(y-6) < 0.6 and abs(w-11) < 0.6 and abs(h-7) < 0.6:
        return True
    # 腿：x∈{3,5,9,11} y∈{11,12,13} w=1 h=2~4
    if abs(w-1) < 0.2 and (abs(x-3)<0.3 or abs(x-5)<0.3 or abs(x-9)<0.3 or abs(x-11)<0.3) and (11 <= y <= 14) and (2 <= h <= 5):
        return True
    # 臂：x∈{0,13,-1,14} y=9 w=2 h=2
    if abs(w-2) < 0.3 and abs(h-2) < 0.3 and (abs(x-0)<0.3 or abs(x-13)<0.3 or abs(x+1)<0.3 or abs(x-14)<0.3) and abs(y-9) < 0.5:
        return True
    # 眼睛：x∈{4,10} y=8 w=1 h=2 黑色
    if abs(w-1) < 0.2 and abs(h-2) < 0.3 and (abs(x-4)<0.3 or abs(x-10)<0.3) and abs(y-8) < 0.5:
        return True
    return False


def emit(name, rects, circles, scale=16, filter_body=True):
    """生成 C++ 代码：一个绘制附加元素的函数（可选过滤本体）。"""
    lines = []
    lines.append(f"// {name} —— 精确复刻自 Clawd SVG（附加元素）")
    lines.append(f"void draw{name}(int ox, int oy) {{")
    count = 0
    for x, y, w, h, fill in rects:
        if filter_body and is_body_rect(x, y, w, h, fill):
            continue
        c = rgb565_to_c(hex_to_rgb565(fill))
        # 预计算整数坐标（scale 固定，四舍五入）
        px = round(x * scale); py = round(y * scale)
        pw = round(w * scale); ph = round(h * scale)
        if pw < 1: pw = 1
        if ph < 1: ph = 1
        lines.append(f"  canvas->fillRect(ox + {px}, oy + {py}, {pw}, {ph}, {c});")
        count += 1
    for cx, cy, r, fill in circles:
        if filter_body:
            # 杂耍球等 circle 都是附加元素，不过滤
            pass
        c = rgb565_to_c(hex_to_rgb565(fill))
        pcx = round(cx * scale); pcy = round(cy * scale)
        pr = round(r * scale)
        if pr < 1: pr = 1
        lines.append(f"  canvas->fillCircle(ox + {pcx}, oy + {pcy}, {pr}, {c});")
        count += 1
    lines.append("}")
    return "\n".join(lines)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description="Convert Clawd SVG assets into Arduino drawing code")
    parser.add_argument("svg_dir", help="directory containing the Clawd SVG assets")
    args = parser.parse_args()
    svg_dir = os.path.abspath(args.svg_dir)
    # 需要精确复刻的动作（附加元素部分）
    targets = [
        # (SVG 文件名, 生成的函数名)
        ('clawd-headphones-groove.svg', 'HeadphonesExact'),
        ('clawd-working-typing.svg', 'ComputerExact'),
        ('clawd-working-sweeping.svg', 'BroomExact'),
        ('clawd-working-carrying.svg', 'BoxExact'),
        ('clawd-working-building.svg', 'BuildingExact'),
        ('clawd-working-juggling.svg', 'JuggleExact'),
        ('clawd-dizzy.svg', 'DizzyExact'),
        ('clawd-idle-yawn.svg', 'YawnExact'),
        ('clawd-happy.svg', 'HappyExact'),
    ]
    for fname, funcname in targets:
        path = os.path.join(svg_dir, fname)
        if not os.path.exists(path):
            print(f"// {fname} 不存在", file=sys.stderr)
            continue
        rects, circles = parse_svg(path)
        print(f"// ===== {fname}: {len(rects)} rects, {len(circles)} circles =====", file=sys.stderr)
        print(emit(funcname, rects, circles))
        print()
