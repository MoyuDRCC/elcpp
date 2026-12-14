#!/usr/bin/env python3
"""从双色图标 JSON 目录批量导入并生成 C++ 静态数据表。

用法：
  python tools/icons/import_duotone.py <icons-duotone-dir>
  # 或设置环境变量 EL_DUOTONE_ICONS_DIR
输出到 src/gfx/icons/duotone_icons_data.cpp
"""
import glob
import json
import math
import os
import re
import sys

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
REPO_ROOT = os.path.normpath(os.path.join(SCRIPT_DIR, "..", ".."))
OUT_CPP = os.path.join(REPO_ROOT, "src", "gfx", "icons", "duotone_icons_data.cpp")

TOKEN_RE = re.compile(r"([MLHVCAQZmlhvcaqz])|([-+]?(?:\d*\.\d+|\d+\.?)(?:[eE][-+]?\d+)?)")

# 8 大展示分类（与演示台分栏对应）
CATEGORY_GROUPS = [
    ("arrows", 0), ("travel", 0), ("transport", 0),             # 0: 方向与出行
    ("interface", 1), ("layout", 1), ("shapes", 1), ("text", 1),  # 1: 界面与排版
    ("files", 2), ("tools", 2), ("time", 2),                    # 2: 文件与工具
    ("development", 3), ("charts", 3), ("science", 3),          # 3: 开发与图表
    ("devices", 4), ("media", 4),                               # 4: 设备与媒体
    ("communication", 5), ("people", 5), ("security", 5),       # 5: 通讯与安全
    ("commerce", 6), ("home", 6), ("education", 6), ("health", 6),  # 6: 商业与生活
    ("nature", 7), ("weather", 7), ("food", 7), ("sports", 7),  # 7: 自然与饮食
]
CATEGORY_MAP = dict(CATEGORY_GROUPS)


def resolve_category(name, raw_cat, layered_dir):
    cat = raw_cat or ""
    if not cat and os.path.isdir(layered_dir):
        candidates = [name]
        for suf in ("-plus", "-minus", "-check", "-x", "-off", "-sparkle"):
            if name.endswith(suf):
                candidates.append(name[: -len(suf)])
        for cand in candidates:
            js_path = os.path.join(layered_dir, f"{cand}.js")
            if os.path.exists(js_path):
                txt = open(js_path, encoding="utf-8").read()
                m = re.search(r"category:\s*['\"]([^'\"]+)['\"]", txt)
                if m:
                    cat = m.group(1)
                    break
    if not cat and name.startswith("square-arrow-"):
        cat = "arrows"
    return CATEGORY_MAP.get(cat, 1)


def arc_to_cubics(x1, y1, rx, ry, phi_deg, large_arc, sweep, x2, y2):
    """W3C SVG 椭圆弧转三次贝塞尔段（每段 <= 90°）。"""
    if (x1 == x2 and y1 == y2) or rx == 0.0 or ry == 0.0:
        return [("L", [(x2, y2)])]
    rx = abs(rx)
    ry = abs(ry)
    phi = math.radians(phi_deg % 360.0)
    cos_phi = math.cos(phi)
    sin_phi = math.sin(phi)

    dx2 = (x1 - x2) * 0.5
    dy2 = (y1 - y2) * 0.5
    x1p = cos_phi * dx2 + sin_phi * dy2
    y1p = -sin_phi * dx2 + cos_phi * dy2

    lam = (x1p * x1p) / (rx * rx) + (y1p * y1p) / (ry * ry)
    if lam > 1.0:
        s = math.sqrt(lam)
        rx *= s
        ry *= s

    rx2 = rx * rx
    ry2 = ry * ry
    x1p2 = x1p * x1p
    y1p2 = y1p * y1p

    num = max(0.0, rx2 * ry2 - rx2 * y1p2 - ry2 * x1p2)
    den = rx2 * y1p2 + ry2 * x1p2
    factor = math.sqrt(num / den) if den > 1e-12 else 0.0
    if large_arc == sweep:
        factor = -factor

    cxp = factor * (rx * y1p) / ry
    cyp = factor * (-ry * x1p) / rx

    cx = cos_phi * cxp - sin_phi * cyp + (x1 + x2) * 0.5
    cy = sin_phi * cxp + cos_phi * cyp + (y1 + y2) * 0.5

    def vec_angle(ux, uy, vx, vy):
        dot = ux * vx + uy * vy
        mag = math.hypot(ux, uy) * math.hypot(vx, vy)
        c = max(-1.0, min(1.0, dot / mag)) if mag > 1e-12 else 1.0
        ang = math.acos(c)
        return -ang if (ux * vy - uy * vx) < 0 else ang

    vx1 = (x1p - cxp) / rx
    vy1 = (y1p - cyp) / ry
    vx2 = (-x1p - cxp) / rx
    vy2 = (-y1p - cyp) / ry

    theta1 = vec_angle(1.0, 0.0, vx1, vy1)
    dtheta = vec_angle(vx1, vy1, vx2, vy2)
    if not sweep and dtheta > 0:
        dtheta -= 2.0 * math.pi
    elif sweep and dtheta < 0:
        dtheta += 2.0 * math.pi

    segs = max(1, int(math.ceil(abs(dtheta) / (math.pi * 0.5))))
    delta = dtheta / segs
    alpha = 4.0 / 3.0 * math.tan(delta * 0.25)

    out = []
    for i in range(segs):
        t0 = theta1 + i * delta
        t1 = t0 + delta
        cos0, sin0 = math.cos(t0), math.sin(t0)
        cos1, sin1 = math.cos(t1), math.sin(t1)

        ep1x = cos0 - alpha * sin0
        ep1y = sin0 + alpha * cos0
        ep2x = cos1 + alpha * sin1
        ep2y = sin1 - alpha * cos1

        def map_pt(px, py):
            return (
                cx + cos_phi * (rx * px) - sin_phi * (ry * py),
                cy + sin_phi * (rx * px) + cos_phi * (ry * py),
            )

        c1 = map_pt(ep1x, ep1y)
        c2 = map_pt(ep2x, ep2y)
        end = (x2, y2) if i == segs - 1 else map_pt(cos1, sin1)
        out.append(("C", [c1, c2, end]))
    return out


def parse_svg_path(d):
    """解析 SVG path d 字符串为 [('M'|'L'|'C'|'Z', [(x,y)...]), ...]。"""
    tokens = []
    for m in TOKEN_RE.finditer(d):
        if m.group(1):
            tokens.append(m.group(1))
        else:
            tokens.append(float(m.group(2)))

    cmds = []
    idx = 0
    n = len(tokens)
    cur_cmd = None
    cx, cy = 0.0, 0.0
    sx, sy = 0.0, 0.0

    def is_num(pos):
        return pos < n and isinstance(tokens[pos], float)

    while idx < n:
        if isinstance(tokens[idx], str):
            cur_cmd = tokens[idx]
            idx += 1
        elif cur_cmd is None:
            raise ValueError(f"Missing path command in: {d}")

        if cur_cmd in ("Z", "z"):
            cmds.append(("Z", []))
            cx, cy = sx, sy
            cur_cmd = None
            continue

        if cur_cmd in ("M", "m"):
            first = True
            while is_num(idx):
                x, y = tokens[idx], tokens[idx + 1]
                idx += 2
                if cur_cmd == "m":
                    x += cx
                    y += cy
                if first:
                    cmds.append(("M", [(x, y)]))
                    sx, sy = x, y
                    first = False
                else:
                    cmds.append(("L", [(x, y)]))
                cx, cy = x, y
            cur_cmd = "l" if cur_cmd == "m" else "L"
        elif cur_cmd in ("L", "l"):
            while is_num(idx):
                x, y = tokens[idx], tokens[idx + 1]
                idx += 2
                if cur_cmd == "l":
                    x += cx
                    y += cy
                cmds.append(("L", [(x, y)]))
                cx, cy = x, y
        elif cur_cmd in ("H", "h"):
            while is_num(idx):
                x = tokens[idx]
                idx += 1
                if cur_cmd == "h":
                    x += cx
                cmds.append(("L", [(x, cy)]))
                cx = x
        elif cur_cmd in ("V", "v"):
            while is_num(idx):
                y = tokens[idx]
                idx += 1
                if cur_cmd == "v":
                    y += cy
                cmds.append(("L", [(cx, y)]))
                cy = y
        elif cur_cmd in ("C", "c"):
            while is_num(idx):
                x1, y1, x2, y2, x, y = tokens[idx : idx + 6]
                idx += 6
                if cur_cmd == "c":
                    x1 += cx
                    y1 += cy
                    x2 += cx
                    y2 += cy
                    x += cx
                    y += cy
                cmds.append(("C", [(x1, y1), (x2, y2), (x, y)]))
                cx, cy = x, y
        elif cur_cmd in ("Q", "q"):
            while is_num(idx):
                qx, qy, x, y = tokens[idx : idx + 4]
                idx += 4
                if cur_cmd == "q":
                    qx += cx
                    qy += cy
                    x += cx
                    y += cy
                c1 = (cx + 2.0 / 3.0 * (qx - cx), cy + 2.0 / 3.0 * (qy - cy))
                c2 = (x + 2.0 / 3.0 * (qx - x), y + 2.0 / 3.0 * (qy - y))
                cmds.append(("C", [c1, c2, (x, y)]))
                cx, cy = x, y
        elif cur_cmd in ("A", "a"):
            while is_num(idx):
                rx, ry, phi, large, sweep, x, y = tokens[idx : idx + 7]
                idx += 7
                if cur_cmd == "a":
                    x += cx
                    y += cy
                cmds.extend(arc_to_cubics(cx, cy, rx, ry, phi, int(large) != 0, int(sweep) != 0, x, y))
                cx, cy = x, y
        else:
            raise ValueError(f"Unsupported SVG command {cur_cmd} in: {d}")

    return cmds


def fmt_float(v):
    if abs(v) < 1e-6:
        return "0.f"
    s = f"{v:.5f}".rstrip("0").rstrip(".")
    if "." not in s:
        s += ".0"
    return s + "f"


def fmt_track(val):
    if val is None:
        return "{ {}, 0 }"
    arr = val if isinstance(val, list) else [val]
    if len(arr) > 7:
        raise ValueError(f"Track length {len(arr)} > 7")
    padded = [fmt_float(float(x)) for x in arr]
    return "{ { " + ", ".join(padded) + " }, " + str(len(arr)) + " }"


def compute_duration_ms(data):
    if "ms" in data and data["ms"] is not None:
        return int(data["ms"])
    max_steps = 1
    for mv in data.get("moves", {}).values():
        for k in ("x", "y", "r", "s", "sx", "sy", "a", "w"):
            v = mv.get(k)
            if isinstance(v, list):
                max_steps = max(max_steps, len(v))
    return 480 + 110 * (max_steps - 1)


def main():
    src_dir = sys.argv[1] if len(sys.argv) > 1 else os.environ.get("EL_DUOTONE_ICONS_DIR", "")
    if not src_dir or not os.path.isdir(src_dir):
        raise SystemExit(
            "请指定双色图标 JSON 目录（或设置环境变量 EL_DUOTONE_ICONS_DIR）。\n"
            "用法: python tools/icons/import_duotone.py <icons-duotone-dir>"
        )
    layered_dir = os.path.join(os.path.dirname(os.path.abspath(src_dir)), "icons")
    files = sorted(glob.glob(os.path.join(src_dir, "*.json")))
    if not files:
        raise SystemExit(f"No JSON files found in {src_dir}")

    all_cmds = []
    all_cuts = []
    all_layers = []
    all_moves = []
    all_icons = []

    def push_cmds(d_str):
        parsed = parse_svg_path(d_str)
        offset = len(all_cmds)
        all_cmds.extend(parsed)
        return offset, len(parsed)

    icons_data = [json.load(open(f, encoding="utf-8")) for f in files]
    icons_data.sort(key=lambda item: item["name"])

    for d in icons_data:
        name = d["name"]
        scale = 13.0 / 12.0 if d.get("key") == "square" else 1.0
        cat_id = resolve_category(name, d.get("category", ""), layered_dir)
        layer_offset = len(all_layers)

        part_map = {}
        n_to_idx = {}

        for idx, layer in enumerate(d["layers"]):
            n_val = str(layer.get("n", idx))
            n_to_idx[n_val] = idx
            part_str = layer.get("part", f"#{idx}")
            if part_str not in part_map:
                part_map[part_str] = len(part_map)
            part_id = part_map[part_str]

            cmd_off, cmd_cnt = push_cmds(layer["d"])
            clip_off, clip_cnt = (0, 0)
            if layer.get("clip"):
                clip_off, clip_cnt = push_cmds(layer["clip"])

            cut_off = len(all_cuts)
            cuts = layer.get("cut", [])
            for c in cuts:
                c_off, c_cnt = push_cmds(c["d"])
                all_cuts.append((c_off, c_cnt, float(c.get("sw", 0.0))))

            motion_only = bool(re.match(r"^[ca]\d+$", n_val))
            tone = 1 if layer.get("tone", "a") == "b" else 0
            sw = float(layer.get("sw", 0.0))
            gap = float(layer.get("gap", 0.0))
            tag_num = -1 if motion_only else int(n_val) if n_val.isdigit() else idx

            all_layers.append((
                cmd_off, cmd_cnt,
                clip_off, clip_cnt,
                cut_off, len(cuts),
                sw, gap, tone, part_id, motion_only, tag_num,
            ))

        move_offset = len(all_moves)
        moves_dict = d.get("moves", {})
        for target_key, mv in moves_dict.items():
            if target_key == "all":
                target_idx = -1
            elif target_key in n_to_idx:
                target_idx = n_to_idx[target_key]
            else:
                continue

            ox, oy = mv.get("o", [8.0, 8.0])
            rest = mv.get("rest", {})
            flags = 0
            rest_a = 1.0
            rest_w = 1.0
            rest_y = 0.0
            if "a" in rest:
                flags |= 1
                rest_a = float(rest["a"])
            if "w" in rest:
                flags |= 2
                rest_w = float(rest["w"])
            if "y" in rest:
                flags |= 4
                rest_y = float(rest["y"])

            all_moves.append((
                target_idx, float(ox), float(oy), flags,
                rest_a, rest_w, rest_y,
                mv.get("x"), mv.get("y"), mv.get("r"),
                mv.get("s"), mv.get("sx"), mv.get("sy"),
                mv.get("a"), mv.get("w"),
            ))

        all_icons.append((
            name, scale,
            layer_offset, len(d["layers"]),
            move_offset, len(all_moves) - move_offset,
            compute_duration_ms(d), cat_id,
        ))

    os.makedirs(os.path.dirname(OUT_CPP), exist_ok=True)
    with open(OUT_CPP, "w", encoding="utf-8", newline="\n") as out:
        out.write("// 自动生成文件：由 tools/icons/import_duotone.py 生成，请勿手改。\n")
        out.write('#include "duotone_icons.h"\n\n')
        out.write("namespace el::detail {\n\n")

        out.write(f"// 共 {len(all_cmds)} 条路径指令\n")
        out.write("const DuotoneCmd kDuotoneCmds[] = {\n")
        kind_map = {
            "M": "Path::Kind::MoveTo",
            "L": "Path::Kind::LineTo",
            "C": "Path::Kind::CubicTo",
            "Z": "Path::Kind::Close",
        }
        for k, pts in all_cmds:
            if k == "Z":
                out.write("    { Path::Kind::Close, { {}, {}, {} } },\n")
            elif k in ("M", "L"):
                p0 = f"{{ {fmt_float(pts[0][0])}, {fmt_float(pts[0][1])} }}"
                out.write(f"    {{ {kind_map[k]}, {{ {p0}, {{}}, {{}} }} }},\n")
            else:
                p0 = f"{{ {fmt_float(pts[0][0])}, {fmt_float(pts[0][1])} }}"
                p1 = f"{{ {fmt_float(pts[1][0])}, {fmt_float(pts[1][1])} }}"
                p2 = f"{{ {fmt_float(pts[2][0])}, {fmt_float(pts[2][1])} }}"
                out.write(f"    {{ Path::Kind::CubicTo, {{ {p0}, {p1}, {p2} }} }},\n")
        out.write("};\n\n")

        out.write(f"// 共 {len(all_cuts)} 个镂空段\n")
        out.write("const DuotoneCut kDuotoneCuts[] = {\n")
        if all_cuts:
            for c_off, c_cnt, c_sw in all_cuts:
                out.write(f"    {{ {c_off}u, {c_cnt}u, {fmt_float(c_sw)} }},\n")
        else:
            out.write("    { 0u, 0u, 0.f },\n")
        out.write("};\n\n")

        out.write(f"// 共 {len(all_layers)} 个图层\n")
        out.write("const DuotoneLayer kDuotoneLayers[] = {\n")
        for (cmd_off, cmd_cnt, clip_off, clip_cnt, cut_off, cut_cnt,
             sw, gap, tone, part_id, motion_only, tag_num) in all_layers:
            mo = "true" if motion_only else "false"
            out.write(
                f"    {{ {cmd_off}u, {cmd_cnt}u, {clip_off}u, {clip_cnt}u, {cut_off}u, {cut_cnt}u, "
                f"{fmt_float(sw)}, {fmt_float(gap)}, {tone}u, {part_id}u, {mo}, {tag_num} }},\n"
            )
        out.write("};\n\n")

        out.write(f"// 共 {len(all_moves)} 条悬停动效轨\n")
        out.write("const DuotoneMove kDuotoneMoves[] = {\n")
        for (tidx, ox, oy, flags, ra, rw, ry,
             mx, my, mr, ms, msx, msy, ma, mw) in all_moves:
            out.write(
                f"    {{ {tidx}, {fmt_float(ox)}, {fmt_float(oy)}, {flags}u, "
                f"{fmt_float(ra)}, {fmt_float(rw)}, {fmt_float(ry)}, "
                f"{fmt_track(mx)}, {fmt_track(my)}, {fmt_track(mr)}, "
                f"{fmt_track(ms)}, {fmt_track(msx)}, {fmt_track(msy)}, "
                f"{fmt_track(ma)}, {fmt_track(mw)} }},\n"
            )
        out.write("};\n\n")

        out.write(f"// 共 {len(all_icons)} 枚双色面性图标（按名称字典序排序）\n")
        out.write("const DuotoneIconDef kDuotoneIcons[] = {\n")
        for name, scale, loff, lcnt, moff, mcnt, dur, cat_id in all_icons:
            out.write(
                f'    {{ L"{name}", {fmt_float(scale)}, {loff}u, {lcnt}u, {moff}u, {mcnt}u, {dur}u, {cat_id}u }},\n'
            )
        out.write("};\n\n")
        out.write("const std::size_t kDuotoneIconCount = sizeof(kDuotoneIcons) / sizeof(kDuotoneIcons[0]);\n\n")
        out.write("}  // namespace el::detail\n")

    print(
        f"Generated {OUT_CPP}: {len(all_icons)} icons, {len(all_layers)} layers, "
        f"{len(all_cmds)} cmds, {len(all_cuts)} cuts, {len(all_moves)} moves"
    )


if __name__ == "__main__":
    main()
