#!/usr/bin/env python3
"""Build minimal SPIR-V 1.0 shaders for the Vulkan backend (no external tools).

Opcodes / decorations / storage classes are resolved from the official
`spirv` grammar bindings in the local cargo cache, not from memory.
Outputs src/gpu_spv.h with C arrays.

Shaders:
  gfx_vs : position (pixel coords) -> NDC via push constant (sx, sy, ox, oy)
  gfx_fs : texture * vertex color (works for textured quads and solid lines
           by binding a 1x1 white texture for solid lines)
  stats_cs : per-channel waveform statistics (min, max, sum, maxSlope) in
             256-sample blocks -> used by the GPU compute analysis path.
"""
import os
import re
import struct

SPIRV_RS = None
for root in os.listdir(os.path.expanduser("~/.cargo/registry/src")):
    cand = os.path.expanduser("~/.cargo/registry/src/" + root +
                              "/spirv-0.3.0+sdk-1.3.268.0/autogen_spirv.rs")
    if os.path.exists(cand):
        SPIRV_RS = cand
        break
if not SPIRV_RS:
    raise SystemExit("spirv grammar source not found")

txt = open(SPIRV_RS).read()
def enum_map(name):
    m = re.search(r"pub enum " + name + r" \{(.*?)\n\}", txt, re.S)
    return {k: int(v) for k, v in re.findall(r"(\w+)\s*=\s*(\d+)u32", m.group(1))}

OP = enum_map("Op")
DEC = enum_map("Decoration")
SC = enum_map("StorageClass")
BI = enum_map("BuiltIn")
EM = enum_map("ExecutionModel")
EMODE = enum_map("ExecutionMode")

def u32_words(data):
    out = []
    for i in range(0, len(data), 4):
        chunk = data[i:i+4].ljust(4, b"\0")
        out.append(struct.unpack("<I", chunk)[0])
    return out

def fbits(x):
    return struct.unpack("<I", struct.pack("<f", x))[0]

class Module:
    def __init__(self):
        self.next_id = 1
        self.types = []
        self.decos = []
        self.consts = []
        self.globals = []
        self.funcs = []
        self.cap = [self.ins(OP["Capability"], 1)]
        self.mem = [self.ins(OP["MemoryModel"], 0, 1)]  # Logical, GLSL450
        self.ids_cache = {}

    def new_id(self):
        i = self.next_id
        self.next_id += 1
        return i

    def ins(self, op, *operands):
        return [((len(operands) + 1) << 16) | op] + [int(x) & 0xFFFFFFFF for x in operands]

    def raw_ins(self, op, words):
        return [((len(words) + 1) << 16) | op] + list(words)

    def t_void(self):
        if "void" not in self.ids_cache:
            i = self.new_id()
            self.types.append(self.ins(OP["TypeVoid"], i))
            self.ids_cache["void"] = i
        return self.ids_cache["void"]

    def t_fn_void(self):
        if "fn_void" not in self.ids_cache:
            i = self.new_id()
            self.types.append(self.ins(OP["TypeFunction"], i, self.t_void()))
            self.ids_cache["fn_void"] = i
        return self.ids_cache["fn_void"]

    def t_float(self):
        if "float" not in self.ids_cache:
            i = self.new_id()
            self.types.append(self.ins(OP["TypeFloat"], i, 32))
            self.ids_cache["float"] = i
        return self.ids_cache["float"]

    def t_uint(self):
        if "uint" not in self.ids_cache:
            i = self.new_id()
            self.types.append(self.ins(OP["TypeInt"], i, 32, 0))
            self.ids_cache["uint"] = i
        return self.ids_cache["uint"]

    def t_bool(self):
        if "bool" not in self.ids_cache:
            i = self.new_id()
            self.types.append(self.ins(OP["TypeBool"], i))
            self.ids_cache["bool"] = i
        return self.ids_cache["bool"]

    def t_vec(self, n):
        key = f"v{n}f"
        if key not in self.ids_cache:
            i = self.new_id()
            self.types.append(self.ins(OP["TypeVector"], i, self.t_float(), n))
            self.ids_cache[key] = i
        return self.ids_cache[key]

    def t_uvec(self, n):
        key = f"v{n}u"
        if key not in self.ids_cache:
            i = self.new_id()
            self.types.append(self.ins(OP["TypeVector"], i, self.t_uint(), n))
            self.ids_cache[key] = i
        return self.ids_cache[key]

    def t_ptr(self, sc, typ):
        key = f"ptr_{sc}_{typ}"
        if key not in self.ids_cache:
            i = self.new_id()
            self.types.append(self.ins(OP["TypePointer"], i, sc, typ))
            self.ids_cache[key] = i
        return self.ids_cache[key]

    def c_u(self, v):
        key = f"cu_{v}"
        if key not in self.ids_cache:
            i = self.new_id()
            self.consts.append(self.ins(OP["Constant"], self.t_uint(), i, v & 0xFFFFFFFF))
            self.ids_cache[key] = i
        return self.ids_cache[key]

    def c_f(self, v):
        key = f"cf_{v}"
        if key not in self.ids_cache:
            i = self.new_id()
            self.consts.append(self.ins(OP["Constant"], self.t_float(), i, fbits(v)))
            self.ids_cache[key] = i
        return self.ids_cache[key]

    def decorate(self, target, deco, *extra):
        self.decos.append(self.ins(OP["Decorate"], target, deco, *extra))

    def member_decorate(self, st, idx, deco, *extra):
        self.decos.append(self.ins(OP["MemberDecorate"], st, idx, deco, *extra))

    def variable(self, sc, typ, init=None):
        i = self.new_id()
        p = self.t_ptr(sc, typ)
        args = [p, i, sc] + ([init] if init is not None else [])
        if sc == SC['Function']:
            self.consts.append(self.ins(OP["Variable"], *args))
        else:
            self.globals.append(self.ins(OP["Variable"], *args))
        return i

    def emit(self, ep_model, ep_name, body, interface_ids, extra_before_types=None):
        fn_ty = self.t_fn_void()
        fn_id = self.new_id()
        lbl_id = self.new_id()
        f = [self.ins(OP["Function"], self.t_void(), fn_id, 0, fn_ty),
             self.ins(OP["Label"], lbl_id)]
        f.extend(body)
        f.append(self.ins(OP["Return"]))
        f.append(self.ins(OP["FunctionEnd"]))
        self.funcs.append(f)

        name_words = u32_words(ep_name.encode("utf-8") + b"\0")
        entry_words = [self.ins(OP["EntryPoint"], ep_model, fn_id)[2], fn_id]
        # Build manually to append name words then interface ids
        payload = [ep_model, fn_id] + name_words + interface_ids
        ep = self.raw_ins(OP["EntryPoint"], payload)
        exec_mode = []
        if ep_model == EM["Fragment"]:
            exec_mode.append(self.ins(OP["ExecutionMode"], fn_id, EMODE["OriginUpperLeft"]))
        if ep_model == EM["GLCompute"]:
            exec_mode.append(self.raw_ins(OP["ExecutionMode"], [fn_id, EMODE["LocalSize"], 1, 1, 1]))
        out = [0x07230203, 0x00010000, 0x00080001, self.next_id, 0]
        sections = [self.cap, self.mem, [ep], exec_mode, self.decos, self.types, self.consts, self.globals] + self.funcs
        for sec in sections:
            for instr in sec:
                out.extend(instr)
        return out


def build_vs():
    m = Module()
    t_v2, t_v4, t_u = m.t_vec(2), m.t_vec(4), m.t_uint()
    t_v4ptr_out = None
    aPos = m.variable(SC["Input"], t_v2); m.decorate(aPos, DEC["Location"], 0)
    aUV = m.variable(SC["Input"], t_v2); m.decorate(aUV, DEC["Location"], 1)
    aCol = m.variable(SC["Input"], t_v4); m.decorate(aCol, DEC["Location"], 2)
    vUV = m.variable(SC["Output"], t_v2); m.decorate(vUV, DEC["Location"], 0)
    vCol = m.variable(SC["Output"], t_v4); m.decorate(vCol, DEC["Location"], 1)
    glPos = m.variable(SC["Output"], t_v4); m.decorate(glPos, DEC["BuiltIn"], BI["Position"])

    pc_st = m.new_id()
    m.types.append(m.ins(OP["TypeStruct"], pc_st, t_v4))
    m.decorate(pc_st, DEC["Block"])
    m.member_decorate(pc_st, 0, DEC["Offset"], 0)
    pc_var = m.new_id()
    m.globals.append(m.ins(OP["Variable"], m.t_ptr(SC["PushConstant"], pc_st), pc_var, SC["PushConstant"]))

    p_v4_pc = m.t_ptr(SC["PushConstant"], t_v4)
    p_f = m.t_ptr(SC["Input"], t_v2)

    b = []
    def tmp(): return m.new_id()
    p0 = m.c_u(0); p1 = m.c_u(1); p2 = m.c_u(2); p3 = m.c_u(3)
    pc_p = tmp(); b.append(m.ins(OP["AccessChain"], p_v4_pc, pc_p, pc_var, p0))
    pc_v = tmp(); b.append(m.ins(OP["Load"], t_v4, pc_v, pc_p))
    scale = tmp(); b.append(m.ins(OP["VectorShuffle"], m.t_vec(2), scale, pc_v, pc_v, 0, 1))
    offs = tmp(); b.append(m.ins(OP["VectorShuffle"], m.t_vec(2), offs, pc_v, pc_v, 2, 3))
    pos = tmp(); b.append(m.ins(OP["Load"], m.t_vec(2), pos, aPos))
    mul = tmp(); b.append(m.ins(OP["FMul"], m.t_vec(2), mul, pos, scale))
    ndc = tmp(); b.append(m.ins(OP["FAdd"], m.t_vec(2), ndc, mul, offs))
    nx = tmp(); b.append(m.ins(OP["CompositeExtract"], m.t_float(), nx, ndc, 0))
    ny = tmp(); b.append(m.ins(OP["CompositeExtract"], m.t_float(), ny, ndc, 1))
    c0, c1 = m.c_f(0.0), m.c_f(1.0)
    glp = tmp(); b.append(m.ins(OP["CompositeConstruct"], m.t_vec(4), glp, nx, ny, c0, c1))
    b.append(m.ins(OP["Store"], glPos, glp))
    uv = tmp(); b.append(m.ins(OP["Load"], m.t_vec(2), uv, aUV))
    b.append(m.ins(OP["Store"], vUV, uv))
    col = tmp(); b.append(m.ins(OP["Load"], m.t_vec(4), col, aCol))
    b.append(m.ins(OP["Store"], vCol, col))
    return m.emit(EM["Vertex"], "main", b, [aPos, aUV, aCol, vUV, vCol, glPos])


def build_fs():
    m = Module()
    t_v2, t_v4 = m.t_vec(2), m.t_vec(4)
    img = m.new_id()
    m.types.append(m.raw_ins(OP["TypeImage"], [img, m.t_float(), 1, 0, 0, 0, 1, 0]))
    simg = m.new_id()
    m.types.append(m.ins(OP["TypeSampledImage"], simg, img))
    tex = m.new_id()
    m.globals.append(m.ins(OP["Variable"], m.t_ptr(SC["UniformConstant"], simg), tex, SC["UniformConstant"]))
    m.decorate(tex, DEC["DescriptorSet"], 0)
    m.decorate(tex, DEC["Binding"], 0)
    vUV = m.variable(SC["Input"], t_v2); m.decorate(vUV, DEC["Location"], 0)
    vCol = m.variable(SC["Input"], t_v4); m.decorate(vCol, DEC["Location"], 1)
    outC = m.variable(SC["Output"], t_v4); m.decorate(outC, DEC["Location"], 0)

    b = []
    def tmp(): return m.new_id()
    uv = tmp(); b.append(m.ins(OP["Load"], t_v2, uv, vUV))
    col = tmp(); b.append(m.ins(OP["Load"], t_v4, col, vCol))
    s = tmp(); b.append(m.ins(OP["Load"], simg, s, tex))
    samp = tmp(); b.append(m.ins(OP["ImageSampleImplicitLod"], t_v4, samp, s, uv))
    res = tmp(); b.append(m.ins(OP["FMul"], t_v4, res, samp, col))
    b.append(m.ins(OP["Store"], outC, res))
    return m.emit(EM["Fragment"], "main", b, [vUV, vCol, outC])


def build_stats_cs():
    """Straight-line (fully unrolled, branch-free) waveform statistics.

    Each workgroup (x = block index, y = channel index, 1 thread) processes
    CHUNK samples and writes one vec4(min, max, sum, maxSlope) to the output
    storage buffer.  Out-of-range samples are replaced with neutral sentinel
    values via OpSelect so no control flow instructions are needed at all.
    """
    CHUNK = 32
    m = Module()
    t_u, t_f, t_b = m.t_uint(), m.t_float(), m.t_bool()
    t_v4 = m.t_vec(4)

    arr_f = m.new_id()
    m.types.append(m.ins(OP["TypeRuntimeArray"], arr_f, t_f))
    m.decorate(arr_f, DEC["ArrayStride"], 4)
    st_in = m.new_id()
    m.types.append(m.ins(OP["TypeStruct"], st_in, arr_f))
    m.decorate(st_in, DEC["BufferBlock"])
    m.member_decorate(st_in, 0, DEC["Offset"], 0)
    in_var = m.variable(SC["Uniform"], st_in)
    m.decorate(in_var, DEC["DescriptorSet"], 0)
    m.decorate(in_var, DEC["Binding"], 0)

    arr_v4 = m.new_id()
    m.types.append(m.ins(OP["TypeRuntimeArray"], arr_v4, t_v4))
    m.decorate(arr_v4, DEC["ArrayStride"], 16)
    st_out = m.new_id()
    m.types.append(m.ins(OP["TypeStruct"], st_out, arr_v4))
    m.decorate(st_out, DEC["BufferBlock"])
    m.member_decorate(st_out, 0, DEC["Offset"], 0)
    out_var = m.variable(SC["Uniform"], st_out)
    m.decorate(out_var, DEC["DescriptorSet"], 0)
    m.decorate(out_var, DEC["Binding"], 1)

    pc_t = m.new_id()
    m.types.append(m.ins(OP["TypeStruct"], pc_t, t_u, t_u, t_u, t_u))
    m.decorate(pc_t, DEC["Block"])
    for idx in range(4):
        m.member_decorate(pc_t, idx, DEC["Offset"], idx * 4)
    pc_var = m.new_id()
    m.globals.append(m.ins(OP["Variable"], m.t_ptr(SC["PushConstant"], pc_t), pc_var, SC["PushConstant"]))

    wg_var = m.new_id()
    m.globals.append(m.ins(OP["Variable"], m.t_ptr(SC["Input"], m.t_uvec(3)), wg_var, SC["Input"]))
    m.decorate(wg_var, DEC["BuiltIn"], BI["WorkgroupId"])

    b = []
    def tmp(): return m.new_id()
    p_pc_u = m.t_ptr(SC["PushConstant"], t_u)
    p_u_fl = m.t_ptr(SC["Uniform"], t_f)
    p_u_v4 = m.t_ptr(SC["Uniform"], t_v4)
    c0 = m.c_u(0)
    cchunk = m.c_u(CHUNK)

    def pc_get(idx):
        a = tmp(); b.append(m.ins(OP["AccessChain"], p_pc_u, a, pc_var, m.c_u(idx)))
        v = tmp(); b.append(m.ins(OP["Load"], t_u, v, a))
        return v

    n_val = pc_get(0)
    stride_val = pc_get(1)
    nb_val = pc_get(2)
    wg = tmp(); b.append(m.ins(OP["Load"], m.t_uvec(3), wg, wg_var))
    bx = tmp(); b.append(m.ins(OP["CompositeExtract"], t_u, bx, wg, 0))
    ch = tmp(); b.append(m.ins(OP["CompositeExtract"], t_u, ch, wg, 1))
    start = tmp(); b.append(m.ins(OP["IMul"], t_u, start, bx, cchunk))
    choff = tmp(); b.append(m.ins(OP["IMul"], t_u, choff, ch, stride_val))

    HUGE = m.c_f(1.0e30)
    NHUGE = m.c_f(-1.0e30)
    mn_v = HUGE; mx_v = NHUGE; sum_v = m.c_f(0.0); ms_v = m.c_f(0.0)
    prev_v = m.c_f(0.0)

    for i in range(CHUNK):
        idx = tmp(); b.append(m.ins(OP["IAdd"], t_u, idx, start, m.c_u(i)))
        valid = tmp(); b.append(m.ins(OP["ULessThan"], t_b, valid, idx, n_val))
        real_off = tmp(); b.append(m.ins(OP["IAdd"], t_u, real_off, choff, idx))
        safe_off = tmp(); b.append(m.ins(OP["Select"], t_u, safe_off, valid, real_off, choff))
        p_off = tmp(); b.append(m.ins(OP["AccessChain"], p_u_fl, p_off, in_var, c0, safe_off))
        raw_v = tmp(); b.append(m.ins(OP["Load"], t_f, raw_v, p_off))
        # Neutral values for invalid slots:
        #  mn candidate = +HUGE, mx candidate = -HUGE, sum addend = 0, slope = 0
        old_mn, old_mx, old_sum, old_ms, old_prev = mn_v, mx_v, sum_v, ms_v, prev_v
        cand_mn = tmp(); b.append(m.ins(OP["Select"], t_f, cand_mn, valid, raw_v, HUGE))
        cand_mx = tmp(); b.append(m.ins(OP["Select"], t_f, cand_mx, valid, raw_v, NHUGE))
        cmn = tmp(); b.append(m.ins(OP["FOrdLessThan"], t_b, cmn, cand_mn, old_mn))
        mn_v = tmp(); b.append(m.ins(OP["Select"], t_f, mn_v, cmn, cand_mn, old_mn))
        cmx = tmp(); b.append(m.ins(OP["FOrdGreaterThan"], t_b, cmx, cand_mx, old_mx))
        mx_v = tmp(); b.append(m.ins(OP["Select"], t_f, mx_v, cmx, cand_mx, old_mx))
        cand_sum = tmp(); b.append(m.ins(OP["Select"], t_f, cand_sum, valid, raw_v, m.c_f(0.0)))
        sum_v = tmp(); b.append(m.ins(OP["FAdd"], t_f, sum_v, old_sum, cand_sum))
        d = tmp(); b.append(m.ins(OP["FSub"], t_f, d, raw_v, old_prev))
        if i > 0:
            cand_ms = tmp(); b.append(m.ins(OP["Select"], t_f, cand_ms, valid, d, NHUGE))
            cms = tmp(); b.append(m.ins(OP["FOrdGreaterThan"], t_b, cms, cand_ms, old_ms))
            ms_v = tmp(); b.append(m.ins(OP["Select"], t_f, ms_v, cms, cand_ms, old_ms))
        nv_prev = tmp(); b.append(m.ins(OP["Select"], t_f, nv_prev, valid, raw_v, old_prev))
        prev_v = nv_prev

    res4 = tmp(); b.append(m.ins(OP["CompositeConstruct"], t_v4, res4, mn_v, mx_v, sum_v, ms_v))
    t1 = tmp(); b.append(m.ins(OP["IMul"], t_u, t1, ch, nb_val))
    oidx = tmp(); b.append(m.ins(OP["IAdd"], t_u, oidx, t1, bx))
    po_out = tmp(); b.append(m.ins(OP["AccessChain"], p_u_v4, po_out, out_var, c0, oidx))
    b.append(m.ins(OP["Store"], po_out, res4))
    return m.emit(EM["GLCompute"], "main", b, [wg_var])


def main():
    vs = build_vs()
    fs = build_fs()
    cs = build_stats_cs()
    lines = ["// Generated by tools/gen_spv.py - SPIR-V 1.0 shader binaries.",
             "#pragma once", "#include <stdint.h>"]
    for name, arr in [("kVsSpv", vs), ("kFsSpv", fs), ("kStatsCsSpv", cs)]:
        vals = ", ".join(f"0x{x:08x}u" for x in arr)
        lines.append(f"static const uint32_t {name}[] = {{ {vals} }};")
        lines.append(f"static const uint32_t {name}Words = {len(arr)}u;")
    dst = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "src", "gpu_spv.h")
    open(dst, "w").write("\n".join(lines) + "\n")
    print("wrote", dst, "sizes(words):", len(vs), len(fs), len(cs))

if __name__ == "__main__":
    main()
