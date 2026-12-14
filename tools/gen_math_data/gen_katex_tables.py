#!/usr/bin/env python3
"""从 KaTeX-main 源码与 TTF 字体生成 elcpp/src/math/generated/*.cpp 确定性静态常量表。"""

import glob
import json
import os
import re
import struct
import sys

KATEX_ROOT = sys.argv[1] if len(sys.argv) > 1 else os.environ.get("KATEX_ROOT", "")
if not KATEX_ROOT or not os.path.isdir(KATEX_ROOT):
    raise SystemExit(
        "请指定 KaTeX 源码根目录（或设置环境变量 KATEX_ROOT）。\n"
        "用法: python tools/gen_math_data/gen_katex_tables.py <KaTeX源码目录> [输出目录]"
    )
OUT_DIR = sys.argv[2] if len(sys.argv) > 2 else os.path.join(
    os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))),
    "src", "math", "generated"
)

os.makedirs(OUT_DIR, exist_ok=True)


def cpp_escape_utf8(s: str) -> str:
    b = s.encode("utf-8")
    out = ['"']
    for byte in b:
        if byte == 0x5C:
            out.append("\\\\")
        elif byte == 0x22:
            out.append('\\"')
        elif byte == 0x0A:
            out.append("\\n")
        elif byte == 0x0D:
            out.append("\\r")
        elif byte == 0x09:
            out.append("\\t")
        elif 0x20 <= byte <= 0x7E:
            out.append(chr(byte))
        else:
            out.append(f"\\x{byte:02x}")
    out.append('"')
    return "".join(out)


def unescape_js_string(raw: str) -> str:
    """将 JS 字符串字面量内容（不含外侧引号）解码为 Python str。"""
    out = []
    i = 0
    n = len(raw)
    while i < n:
        ch = raw[i]
        if ch != "\\":
            out.append(ch)
            i += 1
            continue
        i += 1
        if i >= n:
            break
        esc = raw[i]
        if esc == "n":
            out.append("\n"); i += 1
        elif esc == "r":
            out.append("\r"); i += 1
        elif esc == "t":
            out.append("\t"); i += 1
        elif esc == "\\":
            out.append("\\"); i += 1
        elif esc == "'":
            out.append("'"); i += 1
        elif esc == '"':
            out.append('"'); i += 1
        elif esc == "u":
            if i + 1 < n and raw[i + 1] == "{":
                end = raw.index("}", i + 2)
                cp = int(raw[i + 2:end], 16)
                out.append(chr(cp))
                i = end + 1
            else:
                cp = int(raw[i + 1:i + 5], 16)
                out.append(chr(cp))
                i += 5
        elif esc == "x":
            cp = int(raw[i + 1:i + 3], 16)
            out.append(chr(cp))
            i += 3
        else:
            out.append(esc); i += 1
    # 合并 UTF-16 代理对
    s = "".join(out)
    try:
        return s.encode("utf-16", "surrogatepass").decode("utf-16")
    except Exception:
        return s


# ---------------- 1. fontMetricsData.js ----------------

FONT_ENUM_MAP = [
    ("AMS-Regular", "AmsRegular"),
    ("Caligraphic-Regular", "CaligraphicRegular"),
    ("Fraktur-Regular", "FrakturRegular"),
    ("Main-Bold", "MainBold"),
    ("Main-BoldItalic", "MainBoldItalic"),
    ("Main-Italic", "MainItalic"),
    ("Main-Regular", "MainRegular"),
    ("Math-BoldItalic", "MathBoldItalic"),
    ("Math-Italic", "MathItalic"),
    ("SansSerif-Bold", "SansSerifBold"),
    ("SansSerif-Italic", "SansSerifItalic"),
    ("SansSerif-Regular", "SansSerifRegular"),
    ("Script-Regular", "ScriptRegular"),
    ("Size1-Regular", "Size1Regular"),
    ("Size2-Regular", "Size2Regular"),
    ("Size3-Regular", "Size3Regular"),
    ("Size4-Regular", "Size4Regular"),
    ("Typewriter-Regular", "TypewriterRegular"),
]


def gen_font_metrics():
    path = os.path.join(KATEX_ROOT, "src", "fontMetricsData.js")
    text = open(path, "r", encoding="utf-8").read()
    start = text.index("{")
    body = text[start:].strip()
    if body.endswith(";"):
        body = body[:-1]
    # 去掉尾逗号以便 json.loads
    body = re.sub(r",(\s*[}\]])", r"\1", body)
    data = json.loads(body)

    lines = [
        "// 由 tools/gen_math_data/gen_katex_tables.py 自动生成，请勿手工修改。",
        '#include "gen_tables.h"',
        "#include <algorithm>",
        "",
        "namespace el::math::gen {",
        "namespace {",
        "",
    ]
    table_decls = []
    for katex_name, enum_name in FONT_ENUM_MAP:
        entries = sorted((int(k), v) for k, v in data[katex_name].items())
        arr_name = f"kMetrics_{enum_name}"
        lines.append(f"constexpr CharMetricEntry {arr_name}[] = {{")
        for cp, vals in entries:
            d, h, it, sk, w = vals
            lines.append(f"    {{ 0x{cp:04X}u, {d:.5f}f, {h:.5f}f, {it:.5f}f, {sk:.5f}f, {w:.5f}f }},")
        lines.append("};")
        lines.append("")
        table_decls.append((arr_name, len(entries)))

    lines.append("struct MetricTableView { const CharMetricEntry* data; size_t size; };")
    lines.append("constexpr MetricTableView kAllMetricTables[] = {")
    for arr_name, count in table_decls:
        lines.append(f"    {{ {arr_name}, {count}u }},")
    lines.append("};")
    lines.append("")
    lines.append("}  // namespace")
    lines.append("")
    lines.append("const CharMetricEntry* lookupCharMetric(MetricFontId font, char32_t cp) {")
    lines.append("    const size_t idx = static_cast<size_t>(font);")
    lines.append("    if (idx >= static_cast<size_t>(MetricFontId::Count_)) return nullptr;")
    lines.append("    const MetricTableView& t = kAllMetricTables[idx];")
    lines.append("    const auto* end = t.data + t.size;")
    lines.append("    const auto* it = std::lower_bound(t.data, end, cp,")
    lines.append("        [](const CharMetricEntry& e, char32_t v) { return e.cp < v; });")
    lines.append("    return (it != end && it->cp == cp) ? it : nullptr;")
    lines.append("}")
    lines.append("")
    lines.append("}  // namespace el::math::gen")
    out_path = os.path.join(OUT_DIR, "gen_font_metrics.cpp")
    open(out_path, "w", encoding="utf-8").write("\n".join(lines) + "\n")
    print(f"[gen] font_metrics: {sum(c for _, c in table_decls)} entries across {len(table_decls)} fonts")


# ---------------- 2. symbols.ts ----------------

GROUP_MAP = {
    "accent": "SymbolGroup::AccentToken",
    "bin": "SymbolGroup::Bin",
    "close": "SymbolGroup::Close",
    "inner": "SymbolGroup::Inner",
    "mathord": "SymbolGroup::MathOrd",
    "op": "SymbolGroup::OpToken",
    "open": "SymbolGroup::Open",
    "punct": "SymbolGroup::Punct",
    "rel": "SymbolGroup::Rel",
    "spacing": "SymbolGroup::Spacing",
    "textord": "SymbolGroup::TextOrd",
}
FONT_MAP = {"main": "SymbolFont::Main", "ams": "SymbolFont::Ams"}


def gen_symbols():
    path = os.path.join(KATEX_ROOT, "src", "symbols.ts")
    text = open(path, "r", encoding="utf-8").read()
    math_syms = {}
    text_syms = {}

    def add_sym(mode, font, group, replace_str, name, accept_unicode=False):
        target = math_syms if mode == "math" else text_syms
        rep_cp = ord(replace_str[0]) if replace_str else 0
        target[name] = (FONT_MAP[font], GROUP_MAP[group], rep_cp)
        if accept_unicode and replace_str:
            target[replace_str] = target[name]

    # 匹配 defineSymbol(mode, font, group, replace, name[, true])
    str_pat = r'(?:"((?:[^"\\]|\\.)*)"|\'((?:[^\'\\]|\\.)*)\'|null)'
    pat = re.compile(
        r"defineSymbol\(\s*(math|text)\s*,\s*(main|ams)\s*,\s*(\w+)\s*,\s*"
        + str_pat + r"\s*,\s*" + str_pat + r"(?:\s*,\s*(true|false))?\s*\)"
    )
    for m in pat.finditer(text):
        mode, font, group = m.group(1), m.group(2), m.group(3)
        rep_raw = m.group(4) if m.group(4) is not None else (m.group(5) if m.group(5) is not None else None)
        name_raw = m.group(6) if m.group(6) is not None else m.group(7)
        if name_raw is None:
            continue
        rep_str = unescape_js_string(rep_raw) if rep_raw is not None else ""
        name_str = unescape_js_string(name_raw)
        accept = m.group(8) == "true"
        add_sym(mode, font, group, rep_str, name_str, accept)

    # 复现 symbols.ts 末尾循环定义的 ASCII / Unicode 数学字母与数字
    for ch in '0123456789/@."':
        add_sym("math", "main", "textord", ch, ch)
    for ch in '0123456789!@*()-=+\";:?/.,':
        add_sym("text", "main", "textord", ch, ch)
    letters = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz"
    for ch in letters:
        add_sym("math", "main", "mathord", ch, ch)
        add_sym("text", "main", "textord", ch, ch)

    # Unicode Mathematical Alphanumeric Symbols (U+1D400..U+1D7FF)
    bases = [0x1D400, 0x1D434, 0x1D468, 0x1D504, 0x1D56C, 0x1D5A0, 0x1D5D4, 0x1D608, 0x1D670]
    for i, ch in enumerate(letters):
        for b in bases:
            wc = chr(b + i)
            add_sym("math", "main", "mathord", ch, wc)
            add_sym("text", "main", "textord", ch, wc)
        if i < 26:
            for b in (0x1D538, 0x1D49C):
                wc = chr(b + i)
                add_sym("math", "main", "mathord", ch, wc)
                add_sym("text", "main", "textord", ch, wc)
    add_sym("math", "main", "mathord", "k", chr(0x1D55C))
    add_sym("text", "main", "textord", "k", chr(0x1D55C))

    for i in range(10):
        ch = str(i)
        for b in (0x1D7CE, 0x1D7E2, 0x1D7EC, 0x1D7F6):
            wc = chr(b + i)
            add_sym("math", "main", "mathord", ch, wc)
            add_sym("text", "main", "textord", ch, wc)

    for ch in "\u00d0\u00de\u00fe":
        add_sym("math", "main", "mathord", ch, ch)
        add_sym("text", "main", "textord", ch, ch)

    def emit_table(var_name, mapping):
        items = sorted(mapping.items(), key=lambda kv: kv[0].encode("utf-8"))
        res = [f"constexpr SymbolEntry {var_name}[] = {{"]
        for k, (f, g, rep) in items:
            res.append(f"    {{ {cpp_escape_utf8(k)}, {f}, {g}, 0x{rep:04X}u }},")
        res.append("};")
        return res, len(items)

    math_lines, math_cnt = emit_table("kMathSymbols", math_syms)
    text_lines, text_cnt = emit_table("kTextSymbols", text_syms)

    lines = [
        "// 由 tools/gen_math_data/gen_katex_tables.py 自动生成，请勿手工修改。",
        '#include "gen_tables.h"',
        "#include <algorithm>",
        "",
        "namespace el::math::gen {",
        "namespace {",
        "",
        *math_lines,
        "",
        *text_lines,
        "",
        "const SymbolEntry* findIn(const SymbolEntry* data, size_t n, std::string_view key) {",
        "    const auto* end = data + n;",
        "    const auto* it = std::lower_bound(data, end, key,",
        "        [](const SymbolEntry& e, std::string_view k) { return e.key < k; });",
        "    return (it != end && it->key == key) ? it : nullptr;",
        "}",
        "",
        "}  // namespace",
        "",
        f"const SymbolEntry* lookupMathSymbol(std::string_view key) {{ return findIn(kMathSymbols, {math_cnt}u, key); }}",
        f"const SymbolEntry* lookupTextSymbol(std::string_view key) {{ return findIn(kTextSymbols, {text_cnt}u, key); }}",
        "",
        "}  // namespace el::math::gen",
    ]
    out_path = os.path.join(OUT_DIR, "gen_symbols.cpp")
    open(out_path, "w", encoding="utf-8").write("\n".join(lines) + "\n")
    print(f"[gen] symbols: math={math_cnt}, text={text_cnt}")


# ---------------- 3. macros.ts ----------------

def parse_js_string_concat(src: str, pos: int):
    """从 pos 开始解析可能带 + 拼接的 JS 字符串字面量，返回 (value, next_pos) 或 None。"""
    n = len(src)
    parts = []
    while True:
        while pos < n and src[pos] in " \t\r\n":
            pos += 1
        # 跳过行注释
        if pos + 1 < n and src[pos:pos+2] == "//":
            nl = src.find("\n", pos)
            pos = n if nl < 0 else nl + 1
            continue
        if pos >= n or src[pos] not in ('"', "'"):
            return None
        quote = src[pos]
        pos += 1
        start = pos
        while pos < n:
            if src[pos] == "\\":
                pos += 2
            elif src[pos] == quote:
                break
            else:
                pos += 1
        if pos >= n:
            return None
        parts.append(unescape_js_string(src[start:pos]))
        pos += 1
        saved = pos
        while pos < n and src[pos] in " \t\r\n":
            pos += 1
        if pos < n and src[pos] == "+":
            pos += 1
            continue
        return "".join(parts), saved


def gen_macros():
    path = os.path.join(KATEX_ROOT, "src", "macros.ts")
    text = open(path, "r", encoding="utf-8").read()
    macros = {}
    idx = 0
    while True:
        m = re.search(r"\bdefineMacro\s*\(", text[idx:])
        if not m:
            break
        p = idx + m.end()
        first = parse_js_string_concat(text, p)
        if not first:
            idx = p
            continue
        name, p = first
        while p < len(text) and text[p] in " \t\r\n":
            p += 1
        if p >= len(text) or text[p] != ",":
            idx = p
            continue
        p += 1
        second = parse_js_string_concat(text, p)
        if second:
            expansion, p = second
            macros[name] = expansion
        idx = p

    items = sorted(macros.items(), key=lambda kv: kv[0].encode("utf-8"))
    lines = [
        "// 由 tools/gen_math_data/gen_katex_tables.py 自动生成，请勿手工修改。",
        '#include "gen_tables.h"',
        "#include <algorithm>",
        "",
        "namespace el::math::gen {",
        "namespace {",
        "",
        "constexpr MacroEntry kStaticMacros[] = {",
    ]
    for k, v in items:
        lines.append(f"    {{ {cpp_escape_utf8(k)}, {cpp_escape_utf8(v)} }},")
    lines.extend([
        "};",
        "",
        "}  // namespace",
        "",
        "const MacroEntry* lookupStaticMacro(std::string_view name) {",
        f"    const auto* end = kStaticMacros + {len(items)}u;",
        "    const auto* it = std::lower_bound(kStaticMacros, end, name,",
        "        [](const MacroEntry& e, std::string_view k) { return e.name < k; });",
        "    return (it != end && it->name == name) ? it : nullptr;",
        "}",
        "",
        "}  // namespace el::math::gen",
    ])
    out_path = os.path.join(OUT_DIR, "gen_macros.cpp")
    open(out_path, "w", encoding="utf-8").write("\n".join(lines) + "\n")
    print(f"[gen] macros: {len(items)} static macros")


# ---------------- 4. svgGeometry.ts ----------------

def gen_svg_paths():
    path = os.path.join(KATEX_ROOT, "src", "svgGeometry.ts")
    text = open(path, "r", encoding="utf-8").read()
    m = re.search(r"export const path\s*:\s*Record<string,\s*string>\s*=\s*\{", text)
    assert m, "Cannot find export const path in svgGeometry.ts"
    end = text.index("\n};", m.end())
    block = text[m.end():end]

    entries = {}
    for pm in re.finditer(r"(\w+)\s*:\s*`([^`]*)`", block):
        name = pm.group(1)
        d = re.sub(r"\s+", " ", pm.group(2)).strip()
        entries[name] = d

    items = sorted(entries.items(), key=lambda kv: kv[0].encode("utf-8"))
    lines = [
        "// 由 tools/gen_math_data/gen_katex_tables.py 自动生成，请勿手工修改。",
        '#include "gen_tables.h"',
        "#include <algorithm>",
        "",
        "namespace el::math::gen {",
        "namespace {",
        "",
        "constexpr SvgPathEntry kStaticSvgPaths[] = {",
    ]
    for k, v in items:
        lines.append(f"    {{ {cpp_escape_utf8(k)}, {cpp_escape_utf8(v)} }},")
    lines.extend([
        "};",
        "",
        "}  // namespace",
        "",
        "std::string_view lookupStaticSvgPath(std::string_view name) {",
        f"    const auto* end = kStaticSvgPaths + {len(items)}u;",
        "    const auto* it = std::lower_bound(kStaticSvgPaths, end, name,",
        "        [](const SvgPathEntry& e, std::string_view k) { return e.name < k; });",
        "    return (it != end && it->name == name) ? it->d : std::string_view{};",
        "}",
        "",
        "}  // namespace el::math::gen",
    ])
    out_path = os.path.join(OUT_DIR, "gen_svg_paths.cpp")
    open(out_path, "w", encoding="utf-8").write("\n".join(lines) + "\n")
    print(f"[gen] svg_paths: {len(items)} static paths")


# ---------------- 5. fonts/*.ttf ----------------

def read_ttf_family(data: bytes) -> str:
    num = struct.unpack(">H", data[4:6])[0]
    for i in range(num):
        tag, _, off, _ = struct.unpack(">4sIII", data[12 + i * 16:28 + i * 16])
        if tag == b"name":
            _, cnt, str_off = struct.unpack(">HHH", data[off:off + 6])
            for j in range(cnt):
                pid, eid, lid, nid, nlen, noff = struct.unpack(">HHHHHH", data[off + 6 + j * 12:off + 18 + j * 12])
                if nid == 1 and pid in (3, 1):
                    raw = data[off + str_off + noff:off + str_off + noff + nlen]
                    return raw.decode("utf-16-be" if pid == 3 else "latin1", "ignore")
    return ""


def gen_fonts():
    ttf_files = sorted(glob.glob(os.path.join(KATEX_ROOT, "fonts", "*.ttf")))
    lines = [
        "// 由 tools/gen_math_data/gen_katex_tables.py 自动生成，请勿手工修改。",
        "// 内嵌 KaTeX 20 套专用数学字体（SIL OFL 1.1），总计约 514 KB，首次使用公式时懒注册。",
        '#include "gen_tables.h"',
        "#include <mutex>",
        "",
        "namespace el::math::gen {",
        "namespace {",
        "",
    ]
    descs = []
    total_bytes = 0
    for fpath in ttf_files:
        base = os.path.splitext(os.path.basename(fpath))[0]
        var = "kFont_" + re.sub(r"[^A-Za-z0-9]", "_", base)
        raw = open(fpath, "rb").read()
        fam = read_ttf_family(raw)
        total_bytes += len(raw)
        lines.append(f"alignas(8) constexpr uint8_t {var}[] = {{")
        for off in range(0, len(raw), 24):
            chunk = raw[off:off + 24]
            lines.append("    " + ",".join(str(b) for b in chunk) + ",")
        lines.append("};")
        lines.append("")
        descs.append((base, fam, var, len(raw)))

    lines.append("constexpr el::MemoryFontDesc kKatexFontDescs[] = {")
    for base, fam, var, sz in descs:
        lines.append(f'    {{ "{base}", L"{fam}", {var}, {sz}u }},')
    lines.append("};")
    lines.append("")
    lines.append("}  // namespace")
    lines.append("")
    lines.append("void ensureKatexFontsRegistered() {")
    lines.append("    static std::once_flag once;")
    lines.append("    std::call_once(once, [] {")
    lines.append(f"        el::registerMemoryFonts(kKatexFontDescs, {len(descs)}u);")
    lines.append("    });")
    lines.append("}")
    lines.append("")
    lines.append("}  // namespace el::math::gen")
    out_path = os.path.join(OUT_DIR, "gen_katex_fonts.cpp")
    open(out_path, "w", encoding="utf-8").write("\n".join(lines) + "\n")
    print(f"[gen] fonts: {len(descs)} TTF files, {total_bytes} bytes")


if __name__ == "__main__":
    gen_font_metrics()
    gen_symbols()
    gen_macros()
    gen_svg_paths()
    gen_fonts()
