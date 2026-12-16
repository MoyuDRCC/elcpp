#!/usr/bin/env python3
"""
自研轻量 Vulkan 后端 SPIR-V 1.0 离线生成器（零 glslc / Vulkan SDK 依赖）。
生成 src/gfx/vulkan/vk_shaders_spv.h，供 renderer_vk.cpp 直接加载创建管线。
"""

import os
import struct


# ---- SPIR-V 1.0 操作码与常量 ----
OP_NOP = 0
OP_SOURCE = 3
OP_NAME = 5
OP_EXT_INST_IMPORT = 11
OP_EXT_INST = 12
OP_MEMORY_MODEL = 14
OP_ENTRY_POINT = 15
OP_EXECUTION_MODE = 16
OP_CAPABILITY = 17
OP_TYPE_VOID = 19
OP_TYPE_BOOL = 20
OP_TYPE_INT = 21
OP_TYPE_FLOAT = 22
OP_TYPE_VECTOR = 23
OP_TYPE_IMAGE = 25
OP_TYPE_SAMPLED_IMAGE = 27
OP_TYPE_ARRAY = 28
OP_TYPE_STRUCT = 30
OP_TYPE_POINTER = 32
OP_TYPE_FUNCTION = 33
OP_CONSTANT = 43
OP_CONSTANT_COMPOSITE = 44
OP_FUNCTION = 54
OP_FUNCTION_END = 56
OP_VARIABLE = 59
OP_LOAD = 61
OP_STORE = 62
OP_ACCESS_CHAIN = 65
OP_DECORATE = 71
OP_MEMBER_DECORATE = 72
OP_VECTOR_SHUFFLE = 79
OP_COMPOSITE_CONSTRUCT = 80
OP_COMPOSITE_EXTRACT = 81
OP_IMAGE_SAMPLE_IMPLICIT_LOD = 87
OP_F_NEGATE = 127
OP_F_ADD = 129
OP_F_SUB = 131
OP_F_MUL = 133
OP_F_DIV = 136
OP_F_MOD = 141
OP_VECTOR_TIMES_SCALAR = 142
OP_DOT = 148
OP_LOGICAL_AND = 167
OP_SELECT = 169
OP_F_ORD_EQUAL = 180
OP_F_ORD_LESS_THAN = 184
OP_F_ORD_GREATER_THAN = 186
OP_F_ORD_LESS_THAN_EQUAL = 188
OP_F_ORD_GREATER_THAN_EQUAL = 190
OP_DPDX = 207
OP_DPDY = 208
OP_LABEL = 248
OP_BRANCH = 249
OP_BRANCH_CONDITIONAL = 250
OP_RETURN = 253

SC_UNIFORM_CONSTANT = 0
SC_INPUT = 1
SC_OUTPUT = 3
SC_FUNCTION = 7
SC_PUSH_CONSTANT = 9

EXEC_VERTEX = 0
EXEC_FRAGMENT = 4

MODE_ORIGIN_UPPER_LEFT = 7

DEC_BLOCK = 2
DEC_BUILTIN = 11
DEC_LOCATION = 30
DEC_INDEX = 32
DEC_BINDING = 33
DEC_DESCRIPTOR_SET = 34
DEC_OFFSET = 35

BUILTIN_POSITION = 0
BUILTIN_POINT_SIZE = 1
BUILTIN_CLIP_DISTANCE = 3
BUILTIN_CULL_DISTANCE = 4
BUILTIN_VERTEX_INDEX = 42

GLSL_FABS = 4
GLSL_FLOOR = 8
GLSL_SQRT = 31
GLSL_FMIN = 37
GLSL_FMAX = 40
GLSL_FCLAMP = 43
GLSL_FMIX = 46
GLSL_LENGTH = 66


def pack_str(s: str) -> list[int]:
    b = s.encode("utf-8") + b"\x00"
    while len(b) % 4 != 0:
        b += b"\x00"
    return [struct.unpack("<I", b[i : i + 4])[0] for i in range(0, len(b), 4)]


class Val:
    def __init__(self, spv, vid: int, tid: int):
        self.spv = spv
        self.id = vid
        self.tid = tid

    def _bin(self, op: int, other: "Val", tid: int | None = None) -> "Val":
        res_t = tid if tid is not None else self.tid
        return self.spv.emit_op(op, res_t, [self.id, other.id])

    def __add__(self, o): return self._bin(OP_F_ADD, o)
    def __sub__(self, o): return self._bin(OP_F_SUB, o)
    def __mul__(self, o):
        if self.tid == self.spv.t_v2 and o.tid == self.spv.t_f32:
            return self.spv.emit_op(OP_VECTOR_TIMES_SCALAR, self.spv.t_v2, [self.id, o.id])
        if self.tid == self.spv.t_v4 and o.tid == self.spv.t_f32:
            return self.spv.emit_op(OP_VECTOR_TIMES_SCALAR, self.spv.t_v4, [self.id, o.id])
        return self._bin(OP_F_MUL, o)
    def __truediv__(self, o):
        if self.tid in (self.spv.t_v2, self.spv.t_v4) and o.tid == self.spv.t_f32:
            o = self.spv.splat(self.tid, o)
        return self._bin(OP_F_DIV, o)
    def __neg__(self):
        return self.spv.emit_op(OP_F_NEGATE, self.tid, [self.id])

    def lt(self, o): return self._bin(OP_F_ORD_LESS_THAN, o, self.spv.t_bool)
    def le(self, o): return self._bin(OP_F_ORD_LESS_THAN_EQUAL, o, self.spv.t_bool)
    def gt(self, o): return self._bin(OP_F_ORD_GREATER_THAN, o, self.spv.t_bool)
    def ge(self, o): return self._bin(OP_F_ORD_GREATER_THAN_EQUAL, o, self.spv.t_bool)
    def eq(self, o): return self._bin(OP_F_ORD_EQUAL, o, self.spv.t_bool)

    def __getitem__(self, idx: int) -> "Val":
        return self.spv.emit_op(OP_COMPOSITE_EXTRACT, self.spv.t_f32, [self.id, idx])

    def swizzle(self, *indices: int) -> "Val":
        tid = self.spv.vec_type(len(indices))
        return self.spv.emit_op(OP_VECTOR_SHUFFLE, tid, [self.id, self.id] + list(indices))


class SpvBuilder:
    def __init__(self, exec_model: int):
        self.exec_model = exec_model
        self.bound = 1
        self.caps: list[list[int]] = []
        self.ext_imports: list[list[int]] = []
        self.entry_points: list[list[int]] = []
        self.exec_modes: list[list[int]] = []
        self.decos: list[list[int]] = []
        self.types: list[list[int]] = []
        self.body: list[list[int]] = []
        self.consts: dict[tuple, int] = {}
        self.ptrs: dict[tuple[int, int], int] = {}
        self.iface_vars: list[int] = []

        self.cap(1)  # Capability Shader
        self.glsl_ext = self.next_id()
        self.ext_imports.append(self.w(OP_EXT_INST_IMPORT, [self.glsl_ext] + pack_str("GLSL.std.450")))

        self.t_void = self._type(OP_TYPE_VOID, [])
        self.t_bool = self._type(OP_TYPE_BOOL, [])
        self.t_u32 = self._type(OP_TYPE_INT, [32, 0])
        self.t_i32 = self._type(OP_TYPE_INT, [32, 1])
        self.t_f32 = self._type(OP_TYPE_FLOAT, [32])
        self.t_v2 = self._type(OP_TYPE_VECTOR, [self.t_f32, 2])
        self.t_v3 = self._type(OP_TYPE_VECTOR, [self.t_f32, 3])
        self.t_v4 = self._type(OP_TYPE_VECTOR, [self.t_f32, 4])
        self.t_fn_void = self._type(OP_TYPE_FUNCTION, [self.t_void])
        self.t_img2d = self._type(OP_TYPE_IMAGE, [self.t_f32, 1, 0, 0, 0, 1, 0])
        self.t_samp2d = self._type(OP_TYPE_SAMPLED_IMAGE, [self.t_img2d])

        self.fn_id = self.next_id()

    def next_id(self) -> int:
        i = self.bound
        self.bound += 1
        return i

    @staticmethod
    def w(op: int, words: list[int]) -> list[int]:
        return [((len(words) + 1) << 16) | op] + words

    def cap(self, c: int):
        self.caps.append(self.w(OP_CAPABILITY, [c]))

    def _type(self, op: int, words: list[int]) -> int:
        tid = self.next_id()
        self.types.append(self.w(op, [tid] + words))
        return tid

    def vec_type(self, n: int) -> int:
        return {2: self.t_v2, 3: self.t_v3, 4: self.t_v4}[n]

    def ptr_type(self, sc: int, base: int) -> int:
        k = (sc, base)
        if k not in self.ptrs:
            self.ptrs[k] = self._type(OP_TYPE_POINTER, [sc, base])
        return self.ptrs[k]

    def u32(self, v: int) -> Val:
        k = ("u", v)
        if k not in self.consts:
            cid = self.next_id()
            self.types.append(self.w(OP_CONSTANT, [self.t_u32, cid, v & 0xFFFFFFFF]))
            self.consts[k] = cid
        return Val(self, self.consts[k], self.t_u32)

    def i32(self, v: int) -> Val:
        k = ("i", v)
        if k not in self.consts:
            cid = self.next_id()
            self.types.append(self.w(OP_CONSTANT, [self.t_i32, cid, struct.unpack("<I", struct.pack("<i", v))[0]]))
            self.consts[k] = cid
        return Val(self, self.consts[k], self.t_i32)

    def f32(self, v: float) -> Val:
        bits = struct.unpack("<I", struct.pack("<f", float(v)))[0]
        k = ("f", bits)
        if k not in self.consts:
            cid = self.next_id()
            self.types.append(self.w(OP_CONSTANT, [self.t_f32, cid, bits]))
            self.consts[k] = cid
        return Val(self, self.consts[k], self.t_f32)

    def v2c(self, x: float, y: float) -> Val:
        a, b = self.f32(x), self.f32(y)
        k = ("v2", a.id, b.id)
        if k not in self.consts:
            cid = self.next_id()
            self.types.append(self.w(OP_CONSTANT_COMPOSITE, [self.t_v2, cid, a.id, b.id]))
            self.consts[k] = cid
        return Val(self, self.consts[k], self.t_v2)

    def v4c(self, x: float, y: float, z: float, w_: float) -> Val:
        a, b, c, d = self.f32(x), self.f32(y), self.f32(z), self.f32(w_)
        k = ("v4", a.id, b.id, c.id, d.id)
        if k not in self.consts:
            cid = self.next_id()
            self.types.append(self.w(OP_CONSTANT_COMPOSITE, [self.t_v4, cid, a.id, b.id, c.id, d.id]))
            self.consts[k] = cid
        return Val(self, self.consts[k], self.t_v4)

    def splat(self, vec_tid: int, scalar: Val) -> Val:
        n = 2 if vec_tid == self.t_v2 else 4
        return self.emit_op(OP_COMPOSITE_CONSTRUCT, vec_tid, [scalar.id] * n)

    def v2(self, x: Val, y: Val) -> Val:
        return self.emit_op(OP_COMPOSITE_CONSTRUCT, self.t_v2, [x.id, y.id])

    def v4(self, *args: Val) -> Val:
        if len(args) == 2 and args[0].tid == self.t_v2 and args[1].tid == self.t_v2:
            return self.emit_op(OP_COMPOSITE_CONSTRUCT, self.t_v4, [args[0].id, args[1].id])
        return self.emit_op(OP_COMPOSITE_CONSTRUCT, self.t_v4, [a.id for a in args])

    def emit_op(self, op: int, tid: int, words: list[int]) -> Val:
        vid = self.next_id()
        self.body.append(self.w(op, [tid, vid] + words))
        return Val(self, vid, tid)

    def glsl(self, ext_op: int, tid: int, *args: Val) -> Val:
        return self.emit_op(OP_EXT_INST, tid, [self.glsl_ext, ext_op] + [a.id for a in args])

    def abs(self, a: Val) -> Val: return self.glsl(GLSL_FABS, a.tid, a)
    def floor(self, a: Val) -> Val: return self.glsl(GLSL_FLOOR, a.tid, a)
    def sqrt(self, a: Val) -> Val: return self.glsl(GLSL_SQRT, a.tid, a)
    def min(self, a: Val, b: Val) -> Val:
        if a.tid != b.tid and b.tid == self.t_f32:
            b = self.splat(a.tid, b)
        return self.glsl(GLSL_FMIN, a.tid, a, b)
    def max(self, a: Val, b: Val) -> Val:
        if a.tid != b.tid and b.tid == self.t_f32:
            b = self.splat(a.tid, b)
        return self.glsl(GLSL_FMAX, a.tid, a, b)
    def clamp(self, x: Val, lo: Val, hi: Val) -> Val:
        if x.tid != lo.tid and lo.tid == self.t_f32:
            lo = self.splat(x.tid, lo)
        if x.tid != hi.tid and hi.tid == self.t_f32:
            hi = self.splat(x.tid, hi)
        return self.glsl(GLSL_FCLAMP, x.tid, x, lo, hi)
    def mix(self, x: Val, y: Val, a: Val) -> Val:
        if x.tid != a.tid and a.tid == self.t_f32:
            a = self.splat(x.tid, a)
        return self.glsl(GLSL_FMIX, x.tid, x, y, a)
    def length(self, v: Val) -> Val: return self.glsl(GLSL_LENGTH, self.t_f32, v)
    def dot(self, a: Val, b: Val) -> Val: return self.emit_op(OP_DOT, self.t_f32, [a.id, b.id])
    def mod(self, x: Val, y: Val) -> Val: return self.emit_op(OP_F_MOD, x.tid, [x.id, y.id])
    def dpdx(self, x: Val) -> Val: return self.emit_op(OP_DPDX, x.tid, [x.id])
    def dpdy(self, x: Val) -> Val: return self.emit_op(OP_DPDY, x.tid, [x.id])
    def select(self, cond: Val, tval: Val, fval: Val) -> Val:
        return self.emit_op(OP_SELECT, tval.tid, [cond.id, tval.id, fval.id])
    def band(self, a: Val, b: Val) -> Val:
        return self.emit_op(OP_LOGICAL_AND, self.t_bool, [a.id, b.id])

    def in_var(self, tid: int, loc: int) -> int:
        var = self.next_id()
        self.types.append(self.w(OP_VARIABLE, [self.ptr_type(SC_INPUT, tid), var, SC_INPUT]))
        self.decos.append(self.w(DEC_DECORATE if False else OP_DECORATE, [var, DEC_LOCATION, loc]))
        self.iface_vars.append(var)
        return var

    def out_var(self, tid: int, loc: int, index: int | None = None) -> int:
        var = self.next_id()
        self.types.append(self.w(OP_VARIABLE, [self.ptr_type(SC_OUTPUT, tid), var, SC_OUTPUT]))
        self.decos.append(self.w(OP_DECORATE, [var, DEC_LOCATION, loc]))
        if index is not None:
            self.decos.append(self.w(OP_DECORATE, [var, DEC_INDEX, index]))
        self.iface_vars.append(var)
        return var

    def builtin_in(self, tid: int, builtin: int) -> int:
        var = self.next_id()
        self.types.append(self.w(OP_VARIABLE, [self.ptr_type(SC_INPUT, tid), var, SC_INPUT]))
        self.decos.append(self.w(OP_DECORATE, [var, DEC_BUILTIN, builtin]))
        self.iface_vars.append(var)
        return var

    def gl_per_vertex_out(self) -> tuple[int, Val]:
        arr_f32_1 = self._type(OP_TYPE_ARRAY, [self.t_f32, self.u32(1).id])
        pv = self._type(OP_TYPE_STRUCT, [self.t_v4, self.t_f32, arr_f32_1, arr_f32_1])
        self.decos.append(self.w(OP_MEMBER_DECORATE, [pv, 0, DEC_BUILTIN, BUILTIN_POSITION]))
        self.decos.append(self.w(OP_MEMBER_DECORATE, [pv, 1, DEC_BUILTIN, BUILTIN_POINT_SIZE]))
        self.decos.append(self.w(OP_MEMBER_DECORATE, [pv, 2, DEC_BUILTIN, BUILTIN_CLIP_DISTANCE]))
        self.decos.append(self.w(OP_MEMBER_DECORATE, [pv, 3, DEC_BUILTIN, BUILTIN_CULL_DISTANCE]))
        self.decos.append(self.w(OP_DECORATE, [pv, DEC_BLOCK]))
        var = self.next_id()
        self.types.append(self.w(OP_VARIABLE, [self.ptr_type(SC_OUTPUT, pv), var, SC_OUTPUT]))
        self.iface_vars.append(var)
        return var, self.u32(0)

    def push_struct(self, vec4_count: int) -> int:
        st = self._type(OP_TYPE_STRUCT, [self.t_v4] * vec4_count)
        for i in range(vec4_count):
            self.decos.append(self.w(OP_MEMBER_DECORATE, [st, i, DEC_OFFSET, i * 16]))
        self.decos.append(self.w(OP_DECORATE, [st, DEC_BLOCK]))
        var = self.next_id()
        self.types.append(self.w(OP_VARIABLE, [self.ptr_type(SC_PUSH_CONSTANT, st), var, SC_PUSH_CONSTANT]))
        return var

    def sampler2d(self, set_idx: int, binding: int) -> int:
        var = self.next_id()
        self.types.append(self.w(OP_VARIABLE, [self.ptr_type(SC_UNIFORM_CONSTANT, self.t_samp2d), var, SC_UNIFORM_CONSTANT]))
        self.decos.append(self.w(OP_DECORATE, [var, DEC_DESCRIPTOR_SET, set_idx]))
        self.decos.append(self.w(OP_DECORATE, [var, DEC_BINDING, binding]))
        return var

    def load(self, var: int, tid: int) -> Val:
        return self.emit_op(OP_LOAD, tid, [var])

    def load_push(self, var: int, idx: int) -> Val:
        p = self.emit_op(OP_ACCESS_CHAIN, self.ptr_type(SC_PUSH_CONSTANT, self.t_v4), [var, self.u32(idx).id])
        return self.emit_op(OP_LOAD, self.t_v4, [p.id])

    def store(self, var: int, val: Val):
        self.body.append(self.w(OP_STORE, [var, val.id]))

    def store_position(self, pv_var: int, idx0: Val, pos: Val):
        p = self.emit_op(OP_ACCESS_CHAIN, self.ptr_type(SC_OUTPUT, self.t_v4), [pv_var, idx0.id])
        self.body.append(self.w(OP_STORE, [p.id, pos.id]))

    def sample(self, samp_var: int, uv: Val) -> Val:
        img = self.load(samp_var, self.t_samp2d)
        return self.emit_op(OP_IMAGE_SAMPLE_IMPLICIT_LOD, self.t_v4, [img.id, uv.id])

    def begin_main(self):
        self.body.append(self.w(OP_FUNCTION, [self.t_void, self.fn_id, 0, self.t_fn_void]))
        self.body.append(self.w(OP_LABEL, [self.next_id()]))

    def finalize(self) -> list[int]:
        self.body.append(self.w(OP_RETURN, []))
        self.body.append(self.w(OP_FUNCTION_END, []))
        self.entry_points.append(self.w(OP_ENTRY_POINT, [self.exec_model, self.fn_id] + pack_str("main") + self.iface_vars))
        if self.exec_model == EXEC_FRAGMENT:
            self.exec_modes.append(self.w(OP_EXECUTION_MODE, [self.fn_id, MODE_ORIGIN_UPPER_LEFT]))
        mem = self.w(OP_MEMORY_MODEL, [0, 1])  # Logical GLSL450
        hdr = [0x07230203, 0x00010000, 0x00070000, self.bound, 0]
        out: list[int] = list(hdr)
        for sec in (self.caps, self.ext_imports, [mem], self.entry_points, self.exec_modes, self.decos, self.types, self.body):
            for ins in sec:
                out.extend(ins)
        return out


# ---- 共用 SDF 数学片段 ----

def eval_round_box_sdf(s: SpvBuilder, p: Val, half_size: Val, radii_tl_tr_br_bl: Val) -> Val:
    """精确四角圆角矩形有向距离函数（局部坐标系，中心在原点）"""
    # Select corner radius: x > 0 -> (br, tr), else (bl, tl)
    r_tl, r_tr, r_br, r_bl = radii_tl_tr_br_bl[0], radii_tl_tr_br_bl[1], radii_tl_tr_br_bl[2], radii_tl_tr_br_bl[3]
    z = s.f32(0.0)
    right = p[0].gt(z)
    bottom = p[1].gt(z)
    r_top = s.select(right, r_tr, r_tl)
    r_bot = s.select(right, r_br, r_bl)
    r_raw = s.select(bottom, r_bot, r_top)
    max_r = s.min(half_size[0], half_size[1])
    r = s.clamp(r_raw, z, s.max(max_r, z))
    q = s.abs(p) - half_size + s.splat(s.t_v2, r)
    outside = s.length(s.max(q, s.v2c(0.0, 0.0)))
    inside = s.min(s.max(q[0], q[1]), z)
    return outside + inside - r


def eval_linear_gradient(s: SpvBuilder, pos: Val, gpts: Val, gstops: Val, stop_count: Val,
                         c0: Val, c1: Val, c2: Val, c3: Val) -> Val:
    z = s.f32(0.0)
    one = s.f32(1.0)
    eps = s.f32(1e-5)
    gs = gpts.swizzle(0, 1)
    ge = gpts.swizzle(2, 3)
    dirv = ge - gs
    len2 = s.dot(dirv, dirv)
    raw_t = s.dot(pos - gs, dirv) / s.max(len2, eps)
    t = s.select(len2.gt(eps), s.clamp(raw_t, z, one), z)

    p0, p1, p2, p3 = gstops[0], gstops[1], gstops[2], gstops[3]
    f01 = s.clamp((t - p0) / s.max(p1 - p0, eps), z, one)
    f12 = s.clamp((t - p1) / s.max(p2 - p1, eps), z, one)
    f23 = s.clamp((t - p2) / s.max(p3 - p2, eps), z, one)

    grad_c = s.mix(c0, c1, f01)
    use12 = s.band(stop_count.ge(s.f32(3.0)), t.gt(p1))
    grad_c = s.select(use12, s.mix(c1, c2, f12), grad_c)
    use23 = s.band(stop_count.ge(s.f32(4.0)), t.gt(p2))
    grad_c = s.select(use23, s.mix(c2, c3, f23), grad_c)
    return s.select(stop_count.ge(s.f32(2.0)), grad_c, c0)


def eval_pixel_step(s: SpvBuilder, coord: Val) -> Val:
    """计算 1 个设备像素在给定 2D 坐标空间下的步长（兼容任意 DPI 与旋转缩放）"""
    dx = s.dpdx(coord)
    dy = s.dpdy(coord)
    sx = s.length(s.v2(dx[0], dy[0]))
    sy = s.length(s.v2(dx[1], dy[1]))
    avg = (sx + sy) * s.f32(0.5)
    return s.max(avg, s.f32(1e-5))


def eval_clip_coverage(s: SpvBuilder, world_pos: Val, clip_rect: Val, clip_radii: Val, px_world: Val) -> Val:
    z = s.f32(0.0)
    one = s.f32(1.0)
    cw, ch = clip_rect[2], clip_rect[3]
    has_clip = s.band(cw.gt(z), ch.gt(z))
    half_c = s.v2(cw * s.f32(0.5), ch * s.f32(0.5))
    cen_c = clip_rect.swizzle(0, 1) + half_c
    sd_clip = eval_round_box_sdf(s, world_pos - cen_c, half_c, clip_radii)
    cov_clip = s.clamp(s.f32(0.5) - sd_clip / px_world, z, one)
    return s.select(has_clip, cov_clip, one)


# ---- Shader 1: Uber SDF / Quad Vertex Shader ----
# Instance Inputs (locations 0..13):
#   0: aBounds    (x, y, w, h)            (line: x0, y0, x1, y1)
#   1: aXform0    (m11, m12, m21, m22)
#   2: aXform1    (dx, dy, kind, strokeW)
#   3: aRadii     (tl, tr, br, bl)
#   4..7: aColor0..3 (premul RGBA)
#   8: aGradPts   (sx, sy, ex, ey)
#   9: aGradStops (p0, p1, p2, p3)
#  10: aUvRect    (u0, v0, u1, v1)
#  11: aClipRect  (x, y, w, h)
#  12: aClipRadii (tl, tr, br, bl)
#  13: aExtra     (dashLen, gapLen, stopCount, dpiScale)
#
# Vertex Outputs (locations 0..13):
#   0: vLocalPosAndUv (lx, ly, u, v)
#   1: vWorldPosKind  (wx, wy, kind, strokeW)
#   2: vBounds        (x, y, w, h) (line: x0, y0, x1, y1)
#   3: vRadii         (tl, tr, br, bl)
#   4..7: vColor0..3
#   8: vGradPts
#   9: vGradStops
#  10: vClipRect
#  11: vClipRadii
#  12: vExtra

def build_sdf_quad_vert() -> list[int]:
    s = SpvBuilder(EXEC_VERTEX)
    push = s.push_struct(1)
    pv, idx0 = s.gl_per_vertex_out()
    vidx_var = s.builtin_in(s.t_i32, BUILTIN_VERTEX_INDEX)

    in_vars = [s.in_var(s.t_v4, i) for i in range(14)]
    out_vars = [s.out_var(s.t_v4, i) for i in range(13)]

    s.begin_main()
    p0 = s.load_push(push, 0)
    ins = [s.load(v, s.t_v4) for v in in_vars]
    a_bounds, a_xf0, a_xf1, a_radii = ins[0], ins[1], ins[2], ins[3]
    a_uv, a_extra = ins[10], ins[13]

    vidx = s.load(vidx_var, s.t_i32)
    # gl_VertexIndex 0..3 -> TriangleStrip corners (0,0), (1,0), (0,1), (1,1)
    # Float trick using Mod / Floor on bit? Even simpler: check i32 via float conversion? No, use bitwise!
    # Actually emit OpBitwiseAnd + OpConvertSToF? Let's keep integer ops minimal: add BitwiseAnd/ConvertSToF inline:
    t_i32 = s.t_i32
    cid_1 = s.i32(1)
    bx = s.emit_op(199, t_i32, [vidx.id, cid_1.id])  # OpBitwiseAnd
    by = s.emit_op(195, t_i32, [vidx.id, cid_1.id])  # OpShiftRightLogical
    by = s.emit_op(199, t_i32, [by.id, cid_1.id])
    cx = s.emit_op(111, s.t_f32, [bx.id])  # OpConvertSToF
    cy = s.emit_op(111, s.t_f32, [by.id])

    kind = a_xf1[2]
    stroke_w = a_xf1[3]
    dpi = s.max(a_extra[3], s.f32(1.0))
    # SDF 图元外扩 1.5px（保障旋转/抗锯齿边不裁切）；直线与 StrokeRect 额外补足半线宽，避免高 DPI 宽描边外缘被裁切
    aa_pad = s.f32(1.5) / dpi
    is_stroke = s.band(kind.ge(s.f32(0.5)), kind.lt(s.f32(1.5)))
    is_line = kind.ge(s.f32(5.5))
    is_tex = s.band(kind.ge(s.f32(2.5)), kind.lt(s.f32(5.5)))

    line_x0 = s.min(a_bounds[0], a_bounds[2])
    line_y0 = s.min(a_bounds[1], a_bounds[3])
    line_x1 = s.max(a_bounds[0], a_bounds[2])
    line_y1 = s.max(a_bounds[1], a_bounds[3])
    stroke_pad = stroke_w * s.f32(0.5) + aa_pad

    box_x0 = s.select(is_line, line_x0, a_bounds[0])
    box_y0 = s.select(is_line, line_y0, a_bounds[1])
    box_w = s.select(is_line, line_x1 - line_x0, a_bounds[2])
    box_h = s.select(is_line, line_y1 - line_y0, a_bounds[3])

    non_line_pad = s.select(is_stroke, stroke_pad, s.select(is_tex, s.f32(0.0), aa_pad))
    pad = s.select(is_line, stroke_pad, non_line_pad)
    lx = box_x0 - pad + cx * (box_w + pad * s.f32(2.0))
    ly = box_y0 - pad + cy * (box_h + pad * s.f32(2.0))

    u = s.mix(a_uv[0], a_uv[2], cx)
    v = s.mix(a_uv[1], a_uv[3], cy)

    # world = local * mat3x2
    m11, m12, m21, m22 = a_xf0[0], a_xf0[1], a_xf0[2], a_xf0[3]
    dx, dy = a_xf1[0], a_xf1[1]
    wx = lx * m11 + ly * m21 + dx
    wy = lx * m12 + ly * m22 + dy

    ndc_x = wx * p0[0] - s.f32(1.0)
    ndc_y = wy * p0[1] - s.f32(1.0)
    s.store_position(pv, idx0, s.v4(ndc_x, ndc_y, s.f32(0.0), s.f32(1.0)))

    s.store(out_vars[0], s.v4(lx, ly, u, v))
    s.store(out_vars[1], s.v4(wx, wy, kind, stroke_w))
    s.store(out_vars[2], a_bounds)
    s.store(out_vars[3], a_radii)
    s.store(out_vars[4], ins[4])
    s.store(out_vars[5], ins[5])
    s.store(out_vars[6], ins[6])
    s.store(out_vars[7], ins[7])
    s.store(out_vars[8], ins[8])
    s.store(out_vars[9], ins[9])
    s.store(out_vars[10], ins[11])
    s.store(out_vars[11], ins[12])
    s.store(out_vars[12], a_extra)
    return s.finalize()


def build_sdf_quad_frag(dual_src_cleartype: bool = False) -> list[int]:
    s = SpvBuilder(EXEC_FRAGMENT)
    samp = s.sampler2d(0, 0)
    in_vars = [s.in_var(s.t_v4, i) for i in range(13)]
    out_col0 = s.out_var(s.t_v4, 0, 0 if dual_src_cleartype else None)
    out_col1 = s.out_var(s.t_v4, 0, 1) if dual_src_cleartype else None

    s.begin_main()
    vin = [s.load(v, s.t_v4) for v in in_vars]
    local_uv, world_kw, bounds, radii = vin[0], vin[1], vin[2], vin[3]
    c0, c1, c2, c3 = vin[4], vin[5], vin[6], vin[7]
    gpts, gstops, clip_rect, clip_radii, extra = vin[8], vin[9], vin[10], vin[11], vin[12]

    local_pos = local_uv.swizzle(0, 1)
    uv = local_uv.swizzle(2, 3)
    world_pos = world_kw.swizzle(0, 1)
    kind = world_kw[2]
    stroke_w = world_kw[3]

    # 一致控制流先采样（供 dFdx/dFdy 与纹理工作在安全一致控制流下）
    texel = s.sample(samp, uv)
    px_local = eval_pixel_step(s, local_pos)
    px_world = eval_pixel_step(s, world_pos)
    clip_cov = eval_clip_coverage(s, world_pos, clip_rect, clip_radii, px_world)

    if dual_src_cleartype:
        # ClearType 双源混合：c0 为预乘 RGB+A，texel.rgb 为 DWrite 3x1 亚像素覆盖率
        m_r, m_g, m_b = texel[0] * clip_cov, texel[1] * clip_cov, texel[2] * clip_cov
        max_m = s.max(m_r, s.max(m_g, m_b))
        out0 = s.v4(c0[0] * m_r, c0[1] * m_g, c0[2] * m_b, c0[3] * max_m)
        out1 = s.v4(m_r * c0[3], m_g * c0[3], m_b * c0[3], c0[3] * max_m)
        s.store(out_col0, out0)
        s.store(out_col1, out1)
        return s.finalize()

    z = s.f32(0.0)
    half = s.f32(0.5)
    one = s.f32(1.0)
    eps = s.f32(1e-5)

    # Box / RoundRect / Ellipse 距离场
    half_size = s.v2(bounds[2] * half, bounds[3] * half)
    center = bounds.swizzle(0, 1) + half_size
    p = local_pos - center

    sd_box = eval_round_box_sdf(s, p, half_size, radii)
    sd_stroke = s.abs(sd_box) - stroke_w * half

    # 椭圆 SDF（一阶梯度归一化）
    rx = s.max(half_size[0], eps)
    ry = s.max(half_size[1], eps)
    u_el = s.v2(p[0] / rx, p[1] / ry)
    l_el = s.length(u_el)
    g_el = s.length(s.v2(p[0] / (rx * rx), p[1] / (ry * ry)))
    sd_ellipse_raw = (l_el - one) * l_el / s.max(g_el, eps)
    sd_ellipse = s.select(l_el.gt(eps), sd_ellipse_raw, -s.min(rx, ry))

    # 线段（含虚线）胶囊体 SDF：bounds = (x0, y0, x1, y1)
    la = bounds.swizzle(0, 1)
    lb = bounds.swizzle(2, 3)
    pa = local_pos - la
    ba = lb - la
    ba_len2 = s.dot(ba, ba)
    h_seg = s.clamp(s.dot(pa, ba) / s.max(ba_len2, eps), z, one)
    sd_line = s.length(pa - ba * h_seg) - stroke_w * half

    dash_len = extra[0]
    gap_len = extra[1]
    period = dash_len + gap_len
    has_dash = s.band(dash_len.gt(z), gap_len.gt(z))
    seg_len = s.sqrt(s.max(ba_len2, z))
    dist_along = h_seg * seg_len
    phase_d = s.mod(dist_along, s.max(period, eps))
    # 对称虚线距离：跨周期边界连续，保证每段虚线首尾两端均抗锯齿
    dash_half = dash_len * half
    d_dash = s.min(s.abs(phase_d - dash_half), s.abs(phase_d - period - dash_half)) - dash_half
    cov_line_base = s.clamp(half - sd_line / px_local, z, one)
    cov_dash = s.clamp(half - d_dash / px_local, z, one)
    cov_line = s.select(has_dash, s.min(cov_line_base, cov_dash), cov_line_base)

    # 选择当前图元类型对应的覆盖率
    cov_fill = s.clamp(half - sd_box / px_local, z, one)
    cov_stroke = s.clamp(half - sd_stroke / px_local, z, one)
    cov_ellipse = s.clamp(half - sd_ellipse / px_local, z, one)

    is_stroke = s.band(kind.ge(s.f32(0.5)), kind.lt(s.f32(1.5)))
    is_ellipse = s.band(kind.ge(s.f32(1.5)), kind.lt(s.f32(2.5)))
    is_tex = s.band(kind.ge(s.f32(2.5)), kind.lt(s.f32(3.5)))
    is_mask = s.band(kind.ge(s.f32(3.5)), kind.lt(s.f32(5.5)))
    is_line = kind.ge(s.f32(5.5))

    cov = cov_fill
    cov = s.select(is_stroke, cov_stroke, cov)
    cov = s.select(is_ellipse, cov_ellipse, cov)
    cov = s.select(is_line, cov_line, cov)
    cov = s.select(is_tex, one, cov)
    cov = s.select(is_mask, texel[0], cov)

    base_col = eval_linear_gradient(s, local_pos, gpts, gstops, extra[2], c0, c1, c2, c3)
    # is_tex：纹理本身已经是预乘 BGRA/RGBA，与 tint (c0: 1,1,1,opacity) 相乘
    tex_col = s.v4(texel[0] * c0[0], texel[1] * c0[1], texel[2] * c0[2], texel[3] * c0[3])
    out_c = s.select(is_tex, tex_col, base_col * cov)
    out_c = out_c * clip_cov
    s.store(out_col0, out_c)
    return s.finalize()


# ---- Shader 2: Path Stencil Vertex Shader (writes low 6 bits of stencil) ----
# Push constants (2 vec4s = 32 bytes):
#   p0: (invHalfW, invHalfH, 0, 0)
#   p1: (m11, m12, m21, m22)
#   p2: (dx, dy, 0, 0)
# Vertex Input:
#   loc 0: aPos (vec2)
def build_path_stencil_vert() -> list[int]:
    s = SpvBuilder(EXEC_VERTEX)
    push = s.push_struct(3)
    pv, idx0 = s.gl_per_vertex_out()
    in_pos = s.in_var(s.t_v2, 0)
    s.begin_main()
    p0 = s.load_push(push, 0)
    p1 = s.load_push(push, 1)
    p2 = s.load_push(push, 2)
    pos = s.load(in_pos, s.t_v2)
    wx = pos[0] * p1[0] + pos[1] * p1[2] + p2[0]
    wy = pos[0] * p1[1] + pos[1] * p1[3] + p2[1]
    ndc_x = wx * p0[0] - s.f32(1.0)
    ndc_y = wy * p0[1] - s.f32(1.0)
    s.store_position(pv, idx0, s.v4(ndc_x, ndc_y, s.f32(0.0), s.f32(1.0)))
    return s.finalize()


# ---- Shader 3: Empty Fragment Shader for Stencil-Only Passes ----
def build_empty_frag() -> list[int]:
    s = SpvBuilder(EXEC_FRAGMENT)
    s.begin_main()
    return s.finalize()


# ---- Shader 4: Path Direct Fill / Cover Shading ----
# Supports:
#   - Cover quad mode (p0.z < 0.5) using per-vertex aPos (from aBounds or vertex pos!)
# Actually wait: reusing SdfInstance (Shader 1 kind=0 with aBounds=bbox and zero AA expansion, OR PathCoverVert taking vec2 vertex pos + PushBlock!):
# Look: for PathCover AND direct stroke triangles AND Duotone CLEAR, a vertex-stream (loc 0 vec2 pos) + PushBlock (8 vec4s = 128B):
#   p0: (invHalfW, invHalfH, stopCount, isClearZero)
#   p1: (m11, m12, m21, m22)
#   p2: (dx, dy, gradSX, gradSY)
#   p3: (gradEX, gradEY, p0, p1)
#   p4: (p2, p3, clipRect.x, clipRect.y) -> wait: pass 4 colors? Let's just use 2-stop or vertex color? Wait: 4 stops need 4 vec4s!
# Even cleaner: put PathGradient / Color in a 1-instance or per-vertex? Or wait: 16 vec4s = 256B PushConstants? Wait AMD min spec is 128B!
# Using the EXACT SAME SdfInstance for PathCover Quad (already supports 4-stop linear gradient + roundRect clip!) AND only PushBlock (p0..p4: 80 bytes) for Solid Path / Direct Stroke / Duotone Clear:
# Wait: for PathCover Quad (just a 2D bbox!), SdfInstance with kind=0, radii=0 already renders solid or 4-stop linearGradient inside the Stencil-masked region!! WAIT — check if aa_pad affects Cover Quad: NO, expanding bbox by 1.5px only covers MORE area inside Stencil! And pixel coverage inside Cover Quad is 1.0 everywhere inside bbox!
# Wait: look how CLEAN that is! For `fillPath` / `fillPathGradient` Pass B (Cover): we literally reuse `sdf_quad.vert` + `sdf_quad.frag` with `PathCover` pipeline (Stencil NOT_EQUAL 0, ZERO)! ZERO extra gradient shader needed!
# And for Stroked triangles (`strokePath`, `strokePathDashed`, Duotone triangles & CLEAR) -> `path_solid.frag` only needs ONE color `p4` + `clipRect` `p5` + `clipRadii` `p6` (total 7 vec4s = 112 bytes <= 128B guaranteed)!!
def build_path_solid_vert() -> list[int]:
    s = SpvBuilder(EXEC_VERTEX)
    push = s.push_struct(6)
    pv, idx0 = s.gl_per_vertex_out()
    in_pos = s.in_var(s.t_v2, 0)
    out_world = s.out_var(s.t_v2, 0)
    out_col = s.out_var(s.t_v4, 1)
    out_crect = s.out_var(s.t_v4, 2)
    out_crad = s.out_var(s.t_v4, 3)

    s.begin_main()
    p0 = s.load_push(push, 0)
    p1 = s.load_push(push, 1)
    p2 = s.load_push(push, 2)
    col = s.load_push(push, 3)
    crect = s.load_push(push, 4)
    crad = s.load_push(push, 5)
    pos = s.load(in_pos, s.t_v2)

    wx = pos[0] * p1[0] + pos[1] * p1[2] + p2[0]
    wy = pos[0] * p1[1] + pos[1] * p1[3] + p2[1]
    ndc_x = wx * p0[0] - s.f32(1.0)
    ndc_y = wy * p0[1] - s.f32(1.0)
    s.store_position(pv, idx0, s.v4(ndc_x, ndc_y, s.f32(0.0), s.f32(1.0)))
    s.store(out_world, s.v2(wx, wy))
    s.store(out_col, col)
    s.store(out_crect, crect)
    s.store(out_crad, crad)
    return s.finalize()


def build_path_solid_frag() -> list[int]:
    s = SpvBuilder(EXEC_FRAGMENT)
    in_world = s.in_var(s.t_v2, 0)
    in_col = s.in_var(s.t_v4, 1)
    in_crect = s.in_var(s.t_v4, 2)
    in_crad = s.in_var(s.t_v4, 3)
    out_col = s.out_var(s.t_v4, 0)

    s.begin_main()
    wpos = s.load(in_world, s.t_v2)
    col = s.load(in_col, s.t_v4)
    crect = s.load(in_crect, s.t_v4)
    crad = s.load(in_crad, s.t_v4)
    px_w = eval_pixel_step(s, wpos)
    ccov = eval_clip_coverage(s, wpos, crect, crad, px_w)
    s.store(out_col, col * ccov)
    return s.finalize()


def emit_header(out_path: str):
    shaders = {
        "kSdfQuadVertSpv": build_sdf_quad_vert(),
        "kSdfQuadFragSpv": build_sdf_quad_frag(False),
        "kGlyphClearFragSpv": build_sdf_quad_frag(True),
        "kPathStencilVertSpv": build_path_stencil_vert(),
        "kEmptyFragSpv": build_empty_frag(),
        "kPathSolidVertSpv": build_path_solid_vert(),
        "kPathSolidFragSpv": build_path_solid_frag(),
    }
    os.makedirs(os.path.dirname(out_path), exist_ok=True)
    with open(out_path, "w", encoding="utf-8") as f:
        f.write("// 自动生成：由 src/gfx/vulkan/shaders/gen_spv.py 离线生成 SPIR-V 1.0 字节码，切勿手工修改。\n")
        f.write("#pragma once\n\n")
        f.write("#include <cstdint>\n\n")
        f.write("namespace el::vk {\n\n")
        for name, words in shaders.items():
            f.write(f"inline constexpr uint32_t {name}[] = {{\n")
            for i in range(0, len(words), 12):
                chunk = ", ".join(f"0x{w:08X}u" for w in words[i : i + 12])
                f.write(f"    {chunk},\n")
            f.write("};\n\n")
        f.write("}  // namespace el::vk\n")
    print(f"Generated {out_path}: " + ", ".join(f"{k}={len(v)*4}B" for k, v in shaders.items()))


if __name__ == "__main__":
    here = os.path.dirname(os.path.abspath(__file__))
    emit_header(os.path.normpath(os.path.join(here, "..", "vk_shaders_spv.h")))
