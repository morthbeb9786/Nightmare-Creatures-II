// lift: turns SH-4 machine code into C++ statements (one function at a time).
// Written from the public SH-4 instruction set. It contains no game code.

use crate::sh4::{self, Flow};
use std::collections::{BTreeMap, BTreeSet, HashSet};

pub struct Image {
    pub base: u32,
    pub mem: Vec<u8>,
}

impl Image {
    pub fn w(&self, a: u32) -> u16 {
        let o = (a.wrapping_sub(self.base)) as usize;
        if o + 2 > self.mem.len() { return 0; }
        u16::from_le_bytes([self.mem[o], self.mem[o + 1]])
    }
    pub fn l(&self, a: u32) -> u32 {
        let o = (a.wrapping_sub(self.base)) as usize;
        if o + 4 > self.mem.len() { return 0; }
        u32::from_le_bytes([self.mem[o], self.mem[o + 1], self.mem[o + 2], self.mem[o + 3]])
    }
}

/// How an indirect jump was resolved.
#[derive(Clone, Debug)]
pub enum Jump {
    /// jump to a fixed address (found from a literal load)
    Fixed(u32),
    /// a switch: the target is computed, one of these
    Switch(Vec<u32>),
    /// not resolved: the target is only known at run time
    Dynamic,
}

#[derive(Default, Debug, Clone)]
pub struct Stats {
    pub insns: usize,
    pub unknown: usize,
    pub mode_conflicts: usize,
    pub mode_unknown: usize,
    pub switches: usize,
    pub dynamic_jumps: usize,
    pub trapa: usize,
}

pub struct Lifted {
    pub lits: BTreeSet<u32>,    // values loaded by PC relative long loads in reached code
    pub extent: u32,            // end of the last reached instruction
    pub code: String,
    pub calls: BTreeSet<u32>,   // fixed call / jump targets outside the function
    pub stats: Stats,
}

fn rr(n: u16) -> String { format!("c.r[{}]", n) }

/// Look back for the constant that was loaded into `reg` just before `at` (a PC relative load or
/// `mov #imm`). Gives up if anything else could have changed the register in between.
fn find_literal(img: &Image, at: u32, reg: u16, start: u32) -> Option<u32> {
    let mut p = at;
    for _ in 0..12 {
        if p < start + 2 { return None; }
        p -= 2;
        let w = img.w(p);
        let n = (w >> 8) & 15;
        let d = w & 15;
        let top = w >> 12;
        if reg == 0 {
            // implicit writers of r0
            if top == 0xc && !matches!(n, 0 | 1 | 2 | 8 | 0xc) { return None; }
            if top == 0x8 && matches!(n, 4 | 5) { return None; }
        }
        match sh4::decode(w, p).flow {
            Flow::Return | Flow::Branch { .. } | Flow::Call { .. } | Flow::IndirectJump { .. } | Flow::CondBranch { .. } => return None,
            _ => {}
        }
        if n == reg && top != 0xc && top != 0x8 {
            let store_only = top == 1 || (top == 2 && matches!(d, 0 | 1 | 2 | 7 | 8));
            if store_only { continue; }
            match top {
                0xd => return Some(img.l(((p + 4) & !3) + (w & 0xff) as u32 * 4)),
                0x9 => return Some(img.w(p + 4 + (w & 0xff) as u32 * 2) as i16 as i32 as u32),
                0xe => return Some((w & 0xff) as u8 as i8 as i32 as u32),
                _ => return None,
            }
        }
    }
    None
}

pub fn resolve_jump(img: &Image, at: u32, reg: u16, relative: bool, start: u32, end: u32) -> Jump {
    let inside = |t: u32| t >= start && t < end && t % 2 == 0;
    if !relative {
        // switch through a table of absolute addresses: mova ; mov.l @(r0,rX),r0 ; jmp @r0
        if reg == 0 {
            let w1 = img.w(at - 2);
            let w2 = img.w(at - 4);
            if (w1 & 0xf00f) == 0x000e && (w1 >> 8) & 15 == 0 && (w2 & 0xff00) == 0xc700 {
                let base = (((at - 4) + 4) & !3) + (w2 & 0xff) as u32 * 4;
                let mut ts = vec![];
                loop {
                    let t = img.l(base + 4 * ts.len() as u32);
                    if inside(t) && ts.len() < 1024 { ts.push(t); } else { break; }
                }
                if !ts.is_empty() { return Jump::Switch(ts); }
            }
        }
        if let Some(t) = find_literal(img, at, reg, start) { return Jump::Fixed(t); }
        Jump::Dynamic
    } else {
        // braf: mova ; mov.b / mov.w @(r0,rX),r0 ; braf r0   (a table of byte or word offsets from the braf + 4)
        if reg == 0 {
            let w1 = img.w(at - 2);
            let w2 = img.w(at - 4);
            let kind = w1 & 0xf00f;
            if (kind == 0x000c || kind == 0x000d) && (w1 >> 8) & 15 == 0 && (w2 & 0xff00) == 0xc700 {
                let wide = kind == 0x000d;
                let base = (((at - 4) + 4) & !3) + (w2 & 0xff) as u32 * 4;
                // the number of entries comes from the range check before the switch: mov #n,rX ; cmp/hi rX,rY
                let mut limit: Option<usize> = None;
                let mut p = at - 4;
                for _ in 0..14 {
                    if p < start + 2 { break; }
                    p -= 2;
                    let w = img.w(p);
                    if (w & 0xf00f) == 0x3006 || (w & 0xf00f) == 0x3002 {          // cmp/hi or cmp/hs: compares Rn with Rm
                        let hs = (w & 0xf00f) == 0x3002;
                        let rm = (w >> 4) & 15;
                        let mut q = p;
                        for _ in 0..8 {
                            if q < start + 2 { break; }
                            q -= 2;
                            let x = img.w(q);
                            if (x >> 12) == 0xe && ((x >> 8) & 15) == rm { let n = (x & 0xff) as usize; limit = Some(if hs { n } else { n + 1 }); break; }
                        }
                        break;
                    }
                }
                let mut ts = vec![];
                loop {
                    if let Some(l) = limit { if ts.len() >= l { break; } }
                    let off = if wide { img.w(base + 2 * ts.len() as u32) as i16 as i32 } else { (img.w(base + ts.len() as u32) & 0xff) as u8 as i8 as i32 };
                    let t = (at as i64 + 4 + off as i64) as u32;
                    if inside(t) && ts.len() < 1024 { ts.push(t); } else { break; }
                }
                if !ts.is_empty() { return Jump::Switch(ts); }
            }
        }
        Jump::Dynamic
    }
}

/// Everything the lifter needs to know to translate one function.
pub struct Ctx<'a> {
    pub img: &'a Image,
    pub funcs: &'a HashSet<u32>,     // known function starts
    pub code_lo: u32,
    pub code_hi: u32,
}

#[derive(Clone, Copy, PartialEq, Debug)]
struct Mode { sz: bool, pr: bool, dynamic: bool, lock: bool }

fn fname(a: u32) -> String { format!("f_{:08x}", a) }

/// Semantics of one non-branching instruction. Returns statements, and may change the FP mode.
fn sem(img: &Image, w: u16, pc: u32, mode: &mut Mode, start: u32, st: &mut Stats) -> Vec<String> {
    let n = (w >> 8) & 15;
    let m = (w >> 4) & 15;
    let d = w & 15;
    let i8 = (w & 0xff) as u8;
    let s8 = i8 as i8 as i32;
    let (rn, rm) = (rr(n), rr(m));
    let r0 = rr(0);
    let mut o: Vec<String> = vec![];
    macro_rules! p { ($($a:tt)*) => { o.push(format!($($a)*)) } }
    match w >> 12 {
        0x0 => match w {
            0x0009 => {}
            0x0008 => p!("c.t = 0;"),
            0x0018 => p!("c.t = 1;"),
            0x0019 => p!("op_div0u(c);"),
            0x0028 => p!("c.mach = 0; c.macl = 0;"),
            0x0048 => p!("c.s = 0;"),
            0x0058 => p!("c.s = 1;"),
            _ => match d {
                2 => match m {
                    0 => p!("{} = op_sr(c);", rn),
                    1 => p!("{} = c.gbr;", rn),
                    2 => p!("{} = c.vbr;", rn),
                    _ => p!("guest_fault(c, {:#x}, \"privileged stc\");", pc),
                },
                3 => match m {
                    8 | 9 | 0xa | 0xb => {}
                    0xc => p!("wr32({}, {});", rn, r0),
                    _ => p!("guest_fault(c, {:#x}, \"bad 03\");", pc),
                },
                4 => p!("wr8({} + {}, {});", r0, rn, rm),
                5 => p!("wr16({} + {}, {});", r0, rn, rm),
                6 => p!("wr32({} + {}, {});", r0, rn, rm),
                7 => p!("c.macl = {} * {};", rn, rm),
                9 if m == 2 => p!("{} = c.t;", rn),
                0xa => match m {
                    0 => p!("{} = c.mach;", rn),
                    1 => p!("{} = c.macl;", rn),
                    2 => p!("{} = c.pr;", rn),
                    5 => p!("{} = c.fpul;", rn),
                    6 => p!("{} = c.fpscr;", rn),
                    _ => p!("guest_fault(c, {:#x}, \"bad sts\");", pc),
                },
                0xc => p!("{} = ld8s({} + {});", rn, r0, rm),
                0xd => p!("{} = ld16s({} + {});", rn, r0, rm),
                0xe => p!("{} = rd32({} + {});", rn, r0, rm),
                0xf => p!("op_macl(c, {}, {});", rm, rn),
                _ => { st.unknown += 1; p!("guest_fault(c, {:#x}, \"bad opcode\");", pc) }
            },
        },
        0x1 => p!("wr32({} + {}, {});", rn, d * 4, rm),
        0x2 => match d {
            0 => p!("wr8({}, {});", rn, rm),
            1 => p!("wr16({}, {});", rn, rm),
            2 => p!("wr32({}, {});", rn, rm),
            4 => p!("{{ uint32_t v = {}; {} -= 1; wr8({}, v); }}", rm, rn, rn),
            5 => p!("{{ uint32_t v = {}; {} -= 2; wr16({}, v); }}", rm, rn, rn),
            6 => p!("{{ uint32_t v = {}; {} -= 4; wr32({}, v); }}", rm, rn, rn),
            7 => p!("op_div0s(c, {}, {});", rm, rn),
            8 => p!("c.t = (({} & {}) == 0);", rn, rm),
            9 => p!("{} &= {};", rn, rm),
            0xa => p!("{} ^= {};", rn, rm),
            0xb => p!("{} |= {};", rn, rm),
            0xc => p!("{{ uint32_t x = {} ^ {}; c.t = !(x & 0xff000000u) || !(x & 0xff0000u) || !(x & 0xff00u) || !(x & 0xffu); }}", rn, rm),
            0xd => p!("{} = ({} << 16) | ({} >> 16);", rn, rm, rn),
            0xe => p!("c.macl = (uint32_t)(uint16_t){} * (uint32_t)(uint16_t){};", rn, rm),
            0xf => p!("c.macl = (uint32_t)((int32_t)(int16_t){} * (int32_t)(int16_t){});", rn, rm),
            _ => { st.unknown += 1; p!("guest_fault(c, {:#x}, \"bad opcode\");", pc) }
        },
        0x3 => match d {
            0 => p!("c.t = ({} == {});", rn, rm),
            2 => p!("c.t = ({} >= {});", rn, rm),
            3 => p!("c.t = ((int32_t){} >= (int32_t){});", rn, rm),
            4 => p!("op_div1(c, {}, {});", rm, rn),
            5 => p!("op_dmulu(c, {}, {});", rm, rn),
            6 => p!("c.t = ({} > {});", rn, rm),
            7 => p!("c.t = ((int32_t){} > (int32_t){});", rn, rm),
            8 => p!("{} -= {};", rn, rm),
            0xa => p!("op_subc(c, {}, {});", rm, rn),
            0xb => p!("op_subv(c, {}, {});", rm, rn),
            0xc => p!("{} += {};", rn, rm),
            0xd => p!("op_dmuls(c, {}, {});", rm, rn),
            0xe => p!("op_addc(c, {}, {});", rm, rn),
            0xf => p!("op_addv(c, {}, {});", rm, rn),
            _ => { st.unknown += 1; p!("guest_fault(c, {:#x}, \"bad opcode\");", pc) }
        },
        0x4 => match d {
            0xc => p!("op_shad({}, {});", rm, rn),
            0xd => p!("op_shld({}, {});", rm, rn),
            0xf => p!("op_macw(c, {}, {});", rm, rn),
            0xe if m & 8 != 0 => p!("guest_fault(c, {:#x}, \"banked ldc\");", pc),
            0x3 if m & 8 != 0 => p!("guest_fault(c, {:#x}, \"banked stc\");", pc),
            0x7 if m & 8 != 0 => p!("guest_fault(c, {:#x}, \"banked ldc\");", pc),
            _ => match i8 {
                0x00 => p!("c.t = {} >> 31; {} <<= 1;", rn, rn),
                0x01 => p!("c.t = {} & 1; {} >>= 1;", rn, rn),
                0x02 => p!("{} -= 4; wr32({}, c.mach);", rn, rn),
                0x04 => p!("c.t = {} >> 31; {} = ({} << 1) | c.t;", rn, rn, rn),
                0x05 => p!("c.t = {} & 1; {} = ({} >> 1) | (c.t << 31);", rn, rn, rn),
                0x06 => p!("c.mach = rd32({}); {} += 4;", rn, rn),
                0x08 => p!("{} <<= 2;", rn),
                0x09 => p!("{} >>= 2;", rn),
                0x0a => p!("c.mach = {};", rn),
                0x10 => p!("{} -= 1; c.t = ({} == 0);", rn, rn),
                0x11 => p!("c.t = ((int32_t){} >= 0);", rn),
                0x12 => p!("{} -= 4; wr32({}, c.macl);", rn, rn),
                0x13 => p!("{} -= 4; wr32({}, c.gbr);", rn, rn),
                0x15 => p!("c.t = ((int32_t){} > 0);", rn),
                0x16 => p!("c.macl = rd32({}); {} += 4;", rn, rn),
                0x17 => p!("c.gbr = rd32({}); {} += 4;", rn, rn),
                0x18 => p!("{} <<= 8;", rn),
                0x19 => p!("{} >>= 8;", rn),
                0x1a => p!("c.macl = {};", rn),
                0x1b => p!("{{ uint32_t v = rd8({}); c.t = (v == 0); wr8({}, v | 0x80); }}", rn, rn),
                0x1e => p!("c.gbr = {};", rn),
                0x20 => p!("c.t = {} >> 31; {} <<= 1;", rn, rn),
                0x21 => p!("c.t = {} & 1; {} = (uint32_t)((int32_t){} >> 1);", rn, rn, rn),
                0x22 => p!("{} -= 4; wr32({}, c.pr);", rn, rn),
                0x23 => p!("{} -= 4; wr32({}, c.vbr);", rn, rn),
                0x24 => p!("{{ uint32_t t = c.t; c.t = {} >> 31; {} = ({} << 1) | t; }}", rn, rn, rn),
                0x25 => p!("{{ uint32_t t = c.t; c.t = {} & 1; {} = ({} >> 1) | (t << 31); }}", rn, rn, rn),
                0x26 => p!("c.pr = rd32({}); {} += 4;", rn, rn),
                0x27 => p!("c.vbr = rd32({}); {} += 4;", rn, rn),
                0x28 => p!("{} <<= 16;", rn),
                0x29 => p!("{} >>= 16;", rn),
                0x2a => p!("c.pr = {};", rn),
                0x2e => p!("c.vbr = {};", rn),
                0x52 => p!("{} -= 4; wr32({}, c.fpul);", rn, rn),
                0x56 => p!("c.fpul = rd32({}); {} += 4;", rn, rn),
                0x5a => p!("c.fpul = {};", rn),
                0x62 => p!("{} -= 4; wr32({}, c.fpscr);", rn, rn),
                0x66 | 0x6a => {
                    // loading FPSCR: try to learn the new mode from a literal
                    if i8 == 0x66 { p!("c.fpscr = rd32({}); {} += 4;", rn, rn); st.mode_unknown += 1; mode.dynamic = true; }
                    else {
                        p!("c.fpscr = {};", rn);
                        match find_literal(img, pc, n, start) {
                            Some(v) if !mode.lock => { mode.sz = v & (1 << 20) != 0; mode.pr = v & (1 << 19) != 0; mode.dynamic = false; }
                            _ => { st.mode_unknown += 1; mode.dynamic = true; }
                        }
                    }
                }
                _ => { st.unknown += 1; p!("guest_fault(c, {:#x}, \"privileged or bad\");", pc) }
            },
        },
        0x5 => p!("{} = rd32({} + {});", rn, rm, d * 4),
        0x6 => match d {
            0 => p!("{} = ld8s({});", rn, rm),
            1 => p!("{} = ld16s({});", rn, rm),
            2 => p!("{} = rd32({});", rn, rm),
            3 => p!("{} = {};", rn, rm),
            4 => p!("{} = ld8s({}); if ({} != {}) {} += 1;", rn, rm, rn, rm, rm),
            5 => p!("{} = ld16s({}); if ({} != {}) {} += 2;", rn, rm, rn, rm, rm),
            6 => p!("{} = rd32({}); if ({} != {}) {} += 4;", rn, rm, rn, rm, rm),
            7 => p!("{} = ~{};", rn, rm),
            8 => p!("{} = ({} & 0xffff0000u) | (({} & 0xff) << 8) | (({} >> 8) & 0xff);", rn, rm, rm, rm),
            9 => p!("{} = ({} << 16) | ({} >> 16);", rn, rm, rm),
            0xa => p!("op_negc(c, {}, {});", rm, rn),
            0xb => p!("{} = 0 - {};", rn, rm),
            0xc => p!("{} = {} & 0xff;", rn, rm),
            0xd => p!("{} = {} & 0xffff;", rn, rm),
            0xe => p!("{} = (uint32_t)(int32_t)(int8_t){};", rn, rm),
            _ => p!("{} = (uint32_t)(int32_t)(int16_t){};", rn, rm),
        },
        0x7 => p!("{} += {};", rn, s8),
        0x8 => match n {
            0 => p!("wr8({} + {}, {});", rm, d, r0),
            1 => p!("wr16({} + {}, {});", rm, d * 2, r0),
            4 => p!("{} = ld8s({} + {});", r0, rm, d),
            5 => p!("{} = ld16s({} + {});", r0, rm, d * 2),
            8 => p!("c.t = ({} == (uint32_t){});", r0, s8),
            _ => { st.unknown += 1; p!("guest_fault(c, {:#x}, \"bad opcode\");", pc) }
        },
        0x9 => {
            let v = img.w(pc + 4 + i8 as u32 * 2) as i16 as i32 as u32;
            p!("{} = {:#x}u;", rn, v)
        }
        0xc => match n {
            0 => p!("wr8(c.gbr + {}, {});", i8, r0),
            1 => p!("wr16(c.gbr + {}, {});", i8 as u32 * 2, r0),
            2 => p!("wr32(c.gbr + {}, {});", i8 as u32 * 4, r0),
            3 => if i8 == 1 { p!("/* trapa #1: the program's own debug break (its watchdog and assert); skipped */") } else { st.trapa += 1; p!("guest_fault(c, {:#x}, \"trapa\");", pc) },
            4 => p!("{} = ld8s(c.gbr + {});", r0, i8),
            5 => p!("{} = ld16s(c.gbr + {});", r0, i8 as u32 * 2),
            6 => p!("{} = rd32(c.gbr + {});", r0, i8 as u32 * 4),
            7 => p!("{} = {:#x}u;", r0, ((pc + 4) & !3) + i8 as u32 * 4),
            8 => p!("c.t = (({} & {:#x}u) == 0);", r0, i8),
            9 => p!("{} &= {:#x}u;", r0, i8),
            0xa => p!("{} ^= {:#x}u;", r0, i8),
            0xb => p!("{} |= {:#x}u;", r0, i8),
            0xc => p!("c.t = ((rd8(c.gbr + {}) & {:#x}u) == 0);", r0, i8),
            0xd => p!("wr8(c.gbr + {}, rd8(c.gbr + {}) & {:#x}u);", r0, r0, i8),
            0xe => p!("wr8(c.gbr + {}, rd8(c.gbr + {}) ^ {:#x}u);", r0, r0, i8),
            _ => p!("wr8(c.gbr + {}, rd8(c.gbr + {}) | {:#x}u);", r0, r0, i8),
        },
        0xd => p!("{} = {:#x}u;", rn, img.l(((pc + 4) & !3) + i8 as u32 * 4)),
        0xe => p!("{} = {:#x}u;", rn, s8 as u32),
        0xf => fp(w, mode, pc, &mut o, st),
        _ => { st.unknown += 1; p!("guest_fault(c, {:#x}, \"bad opcode\");", pc) }
    }
    o
}

fn fp(w: u16, mode: &mut Mode, pc: u32, o: &mut Vec<String>, st: &mut Stats) {
    if mode.dynamic {
        let d = w & 15;
        let m = (w >> 4) & 15;
        let pr_dep = d <= 5 || (d == 0xd && matches!(m, 2..=6));
        let sz_dep = (6..=0xc).contains(&d);
        if pr_dep || sz_dep {
            let (bit, name) = if pr_dep { (0x80000u32, "PR") } else { (0x100000u32, "SZ") };
            let _ = name;
            let mut a = vec![]; let mut b = vec![];
            let mut ma = Mode { sz: mode.sz, pr: mode.pr, dynamic: false, lock: mode.lock };
            let mut mb = ma;
            if pr_dep { ma.pr = true; mb.pr = false; } else { ma.sz = true; mb.sz = false; }
            fp(w, &mut ma, pc, &mut a, st);
            fp(w, &mut mb, pc, &mut b, st);
            o.push(format!("if (c.fpscr & {:#x}u) {{ {} }} else {{ {} }}", bit, a.join(" "), b.join(" ")));
            return;
        }
    }
    let n = (w >> 8) & 15;
    let m = (w >> 4) & 15;
    let d = w & 15;
    let (rn, rm) = (rr(n), rr(m));
    let r0 = rr(0);
    let dbl = mode.pr;
    let sz = mode.sz;
    macro_rules! p { ($($a:tt)*) => { o.push(format!($($a)*)) } }
    match d {
        0 | 1 | 2 | 3 => {
            let op = ["+", "-", "*", "/"][d as usize];
            if dbl { p!("set_dr(c, {}, get_dr(c, {}) {} get_dr(c, {}));", n, n, op, m) }
            else { p!("c.fr[{}] = c.fr[{}] {} c.fr[{}];", n, n, op, m) }
        }
        4 => if dbl { p!("c.t = (get_dr(c, {}) == get_dr(c, {}));", n, m) } else { p!("c.t = (c.fr[{}] == c.fr[{}]);", n, m) },
        5 => if dbl { p!("c.t = (get_dr(c, {}) > get_dr(c, {}));", n, m) } else { p!("c.t = (c.fr[{}] > c.fr[{}]);", n, m) },
        6 => if sz { p!("fld64(c, {}, {} + {});", n, r0, rm) } else { p!("c.fr[{}] = ldf({} + {});", n, r0, rm) },
        7 => if sz { p!("fst64(c, {}, {} + {});", m, r0, rn) } else { p!("stf({} + {}, c.fr[{}]);", r0, rn, m) },
        8 => if sz { p!("fld64(c, {}, {});", n, rm) } else { p!("c.fr[{}] = ldf({});", n, rm) },
        9 => if sz { p!("fld64(c, {}, {}); {} += 8;", n, rm, rm) } else { p!("c.fr[{}] = ldf({}); {} += 4;", n, rm, rm) },
        0xa => if sz { p!("fst64(c, {}, {});", m, rn) } else { p!("stf({}, c.fr[{}]);", rn, m) },
        0xb => if sz { p!("{} -= 8; fst64(c, {}, {});", rn, m, rn) } else { p!("{} -= 4; stf({}, c.fr[{}]);", rn, rn, m) },
        0xc => if sz { p!("fmov64(c, {}, {});", n, m) } else { p!("c.fr[{}] = c.fr[{}];", n, m) },
        0xe => p!("c.fr[{}] = c.fr[{}] + c.fr[0] * c.fr[{}];", n, n, m),
        0xd => match m {
            0 => p!("c.fr[{}] = u2f(c.fpul);", n),
            1 => p!("c.fpul = f2u(c.fr[{}]);", n),
            2 => if dbl { p!("set_dr(c, {}, (double)(int32_t)c.fpul);", n) } else { p!("c.fr[{}] = (float)(int32_t)c.fpul;", n) },
            3 => if dbl { p!("c.fpul = op_ftrc(get_dr(c, {}));", n) } else { p!("c.fpul = op_ftrc((double)c.fr[{}]);", n) },
            4 => if dbl { p!("set_dr(c, {}, -get_dr(c, {}));", n, n) } else { p!("c.fr[{}] = -c.fr[{}];", n, n) },
            5 => if dbl { p!("set_dr(c, {}, fabs(get_dr(c, {})));", n, n) } else { p!("c.fr[{}] = fabsf(c.fr[{}]);", n, n) },
            6 => if dbl { p!("set_dr(c, {}, sqrt(get_dr(c, {})));", n, n) } else { p!("c.fr[{}] = sqrtf(c.fr[{}]);", n, n) },
            7 => p!("c.fr[{}] = 1.0f / sqrtf(c.fr[{}]);", n, n),
            8 => p!("c.fr[{}] = 0.0f;", n),
            9 => p!("c.fr[{}] = 1.0f;", n),
            0xa => p!("set_dr(c, {}, (double)u2f(c.fpul));", n),
            0xb => p!("c.fpul = f2u((float)get_dr(c, {}));", n),
            0xe => p!("op_fipr(c, {}, {});", (n & 3) * 4, (n >> 2) * 4),
            0xf => {
                if w == 0xf3fd { mode.sz = !mode.sz; p!("c.fpscr ^= 1u << 20;") }
                else if w == 0xfbfd { p!("op_frchg(c);") }
                else if n & 1 == 0 { p!("op_fsca(c, {});", n & 14) }
                else if n & 3 == 1 { p!("op_ftrv(c, {});", (n >> 2) * 4) }
                else { st.unknown += 1; p!("guest_fault(c, {:#x}, \"bad fp\");", pc) }
            }
            _ => { st.unknown += 1; p!("guest_fault(c, {:#x}, \"bad fp\");", pc) }
        },
        _ => { st.unknown += 1; p!("guest_fault(c, {:#x}, \"bad fp\");", pc) }
    }
}

fn body(stmts: &[String]) -> String {
    stmts.join(" ")
}

pub fn lift_function(cx: &Ctx, start: u32, end: u32) -> Lifted {
    let l = lift_inner(cx, start, end, false);
    if l.stats.mode_conflicts > 0 { return lift_inner(cx, start, end, true); }
    l
}

fn lift_inner(cx: &Ctx, start: u32, end: u32, force_dyn: bool) -> Lifted {
    let img = cx.img;
    let mut st = Stats::default();
    let mut calls: BTreeSet<u32> = BTreeSet::new();
    // ---- pass 1: reachability, labels, and FP mode per instruction -------------------------
    let mut modes: BTreeMap<u32, Mode> = BTreeMap::new();
    let mut slots: HashSet<u32> = HashSet::new();       // addresses that are delay slots (consumed with their branch)
    let mut labels: BTreeSet<u32> = BTreeSet::new();
    let mut jumps: BTreeMap<u32, Jump> = BTreeMap::new();
    let mut lits: BTreeSet<u32> = BTreeSet::new();
    let mut exits: BTreeSet<u32> = BTreeSet::new();   // addresses where execution runs off the end of the function
    let mut work: Vec<(u32, Mode)> = vec![(start, Mode { sz: false, pr: false, dynamic: force_dyn, lock: force_dyn })];
    let in_fn = |a: u32| a >= start && a < end && a % 2 == 0;
    while let Some((mut pc, mut mode)) = work.pop() {
        loop {
            if !in_fn(pc) { if pc == end { exits.insert(pc); calls.insert(pc); } break; }
            if let Some(prev) = modes.get(&pc) {
                if *prev != mode { st.mode_conflicts += 1; }
                break;
            }
            modes.insert(pc, mode);
            let w = img.w(pc);
            if w >> 12 == 0xd { lits.insert(img.l(((pc + 4) & !3) + (w & 0xff) as u32 * 4)); }
            let ins = sh4::decode(w, pc);
            // keep the FP mode in step through plain instructions
            let mut dummy = Stats::default();
            let mut m2 = mode;
            let _ = sem(img, w, pc, &mut m2, start, &mut dummy);
            match ins.flow {
                Flow::Unknown => { break; }
                Flow::Next => { mode = m2; pc += 2; }
                Flow::CondBranch { target, delay } => {
                    if delay { slots.insert(pc + 2); modes.insert(pc + 2, mode); }
                    if in_fn(target) { labels.insert(target); work.push((target, mode)); } else { calls.insert(target); }
                    pc += if delay { 4 } else { 2 };
                    if delay { let mut d2 = Stats::default(); let _ = sem(img, img.w(pc - 2), pc - 2, &mut mode, start, &mut d2); }
                }
                Flow::Branch { target } => {
                    slots.insert(pc + 2); modes.insert(pc + 2, mode);
                    let mut d2 = Stats::default(); let mut mm = mode; let _ = sem(img, img.w(pc + 2), pc + 2, &mut mm, start, &mut d2);
                    if in_fn(target) { labels.insert(target); work.push((target, mm)); } else { calls.insert(target); }
                    break;
                }
                Flow::Call { target } => {
                    slots.insert(pc + 2); modes.insert(pc + 2, mode);
                    calls.insert(target);
                    let mut d2 = Stats::default(); let _ = sem(img, img.w(pc + 2), pc + 2, &mut mode, start, &mut d2);
                    pc += 4;
                }
                Flow::Return => {
                    slots.insert(pc + 2); modes.insert(pc + 2, mode);
                    break;
                }
                Flow::IndirectJump { reg, call, relative } => {
                    slots.insert(pc + 2); modes.insert(pc + 2, mode);
                    let mut d2 = Stats::default(); let mut mm = mode; let _ = sem(img, img.w(pc + 2), pc + 2, &mut mm, start, &mut d2);
                    let j = resolve_jump(img, pc, reg as u16, relative, start, end);
                    if call {
                        if let Jump::Fixed(t) = &j { calls.insert(*t); }
                        jumps.insert(pc, j);
                        mode = mm;
                        pc += 4;
                    } else {
                        match &j {
                            Jump::Fixed(t) => { if in_fn(*t) { labels.insert(*t); work.push((*t, mm)); } else { calls.insert(*t); } }
                            Jump::Switch(ts) => { for t in ts { labels.insert(*t); work.push((*t, mm)); } }
                            Jump::Dynamic => {}
                        }
                        jumps.insert(pc, j);
                        break;
                    }
                }
            }
        }
    }
    // ---- pass 2: emit -----------------------------------------------------------------------
    let mut out = String::new();
    out.push_str(&format!("void {}(Cpu& c) {{\n", fname(start)));
    out.push_str(&format!("  TRACE_FN({:#x}u);\n", start));
    // Optional host hooks (LIFT_HOOKS="d6a04,d663c"): the function starts with a call the host may answer in its place.
    if std::env::var("LIFT_HOOKS").map_or(false, |h| h.split(',').any(|x| u32::from_str_radix(x.trim(), 16).ok() == Some(start as u32))) {
        out.push_str(&format!("  if (guest_hook(c, {:#x}u)) return;\n", start));
    }
    let addrs: Vec<u32> = modes.keys().cloned().filter(|a| !slots.contains(a)).collect();
    let mut skip_to: u32 = 0;
    for a in addrs {
        if a < skip_to { continue; }
        let mut mode = modes[&a];
        let w = img.w(a);
        let ins = sh4::decode(w, a);
        st.insns += 1;
        if labels.contains(&a) { out.push_str(&format!("L_{:08x}:;\n", a)); }
        out.push_str(&format!("  // {:08x}: {}\n", a, ins.text));
        let slot_code = |mode: &mut Mode, st: &mut Stats| -> String {
            let sw = img.w(a + 2);
            body(&sem(img, sw, a + 2, mode, start, st))
        };
        match ins.flow {
            Flow::Next | Flow::Unknown => {
                if ins.flow == Flow::Unknown { st.unknown += 1; out.push_str(&format!("  guest_fault(c, {:#x}, \"bad opcode\");\n", a)); continue; }
                let s = sem(img, w, a, &mut mode, start, &mut st);
                if !s.is_empty() { out.push_str(&format!("  {{ {} }}\n", body(&s))); }
            }
            Flow::CondBranch { target, delay } => {
                let neg = (w >> 8) & 15 == 0xb || (w >> 8) & 15 == 0xf;
                let cond = if neg { "!c.t" } else { "c.t" };
                let tgt = if in_fn(target) { format!("goto L_{:08x};", target) } else { tail(cx, target) };
                if delay {
                    let sl = slot_code(&mut mode, &mut st);
                    out.push_str(&format!("  {{ uint32_t t_ = {}; {} if (t_) {{ {} }} }}\n", cond, sl, tgt));
                    skip_to = a + 4;
                } else {
                    out.push_str(&format!("  if ({}) {{ {} }}\n", cond, tgt));
                }
            }
            Flow::Branch { target } => {
                let sl = slot_code(&mut mode, &mut st);
                let tgt = if in_fn(target) { format!("goto L_{:08x};", target) } else { tail(cx, target) };
                out.push_str(&format!("  {{ {} {} }}\n", sl, tgt));
                skip_to = a + 4;
            }
            Flow::Call { target } => {
                let sl = slot_code(&mut mode, &mut st);
                out.push_str(&format!("  {{ {} c.pr = {:#x}u; {} }}\n", sl, a + 4, callf(cx, target)));
                skip_to = a + 4;
            }
            Flow::Return => {
                let sl = slot_code(&mut mode, &mut st);
                out.push_str(&format!("  {{ {} return; }}\n", sl));
                skip_to = a + 4;
            }
            Flow::IndirectJump { reg, call, relative } => {
                let sl = slot_code(&mut mode, &mut st);
                let reg = reg as u16;
                let j = jumps.get(&a).cloned().unwrap_or(Jump::Dynamic);
                let tv = if relative { format!("({:#x}u + {})", a + 4, rr(reg)) } else { rr(reg) };
                if call {
                    match j {
                        Jump::Fixed(t) => out.push_str(&format!("  {{ {} c.pr = {:#x}u; {} }}\n", sl, a + 4, callf(cx, t))),
                        _ => { st.dynamic_jumps += 1; out.push_str(&format!("  {{ uint32_t t_ = {}; {} c.pr = {:#x}u; call_guest(c, t_); }}\n", tv, sl, a + 4)) }
                    }
                } else {
                    match j {
                        Jump::Fixed(t) => {
                            let tgt = if in_fn(t) { format!("goto L_{:08x};", t) } else { tail(cx, t) };
                            out.push_str(&format!("  {{ {} {} }}\n", sl, tgt));
                        }
                        Jump::Switch(ts) => {
                            st.switches += 1;
                            let mut s = format!("  {{ uint32_t t_ = {}; {} switch (t_) {{", tv, sl);
                            let uniq: BTreeSet<u32> = ts.iter().cloned().collect();
                            for t in uniq { s.push_str(&format!(" case {:#x}u: goto L_{:08x};", t, t)); }
                            s.push_str(&format!(" default: guest_fault(c, {:#x}, \"switch\"); }} }}\n", a));
                            out.push_str(&s);
                        }
                        Jump::Dynamic => {
                            st.dynamic_jumps += 1;
                            out.push_str(&format!("  {{ uint32_t t_ = {}; {} call_guest(c, t_); return; }}\n", tv, sl));
                        }
                    }
                }
                skip_to = a + 4;
            }
        }
        let next = if skip_to > a { skip_to } else { a + 2 };
        if exits.contains(&next) { out.push_str(&format!("  {}\n", tail(cx, next))); }
    }
    out.push_str("}\n");
    st.mode_unknown += 0;
    let extent = modes.keys().next_back().map(|a| a + 2).unwrap_or(start);
    Lifted { lits, extent, code: out, calls, stats: st }
}

fn callf(cx: &Ctx, t: u32) -> String {
    if cx.funcs.contains(&t) { format!("{}(c);", fname(t)) } else { format!("call_guest(c, {:#x}u);", t) }
}
fn tail(cx: &Ctx, t: u32) -> String {
    format!("{} return;", callf(cx, t))
}

/// Find function pointers stored as data (vtables, callbacks, literal pools): 4 byte aligned words that
/// point into the code, 4 byte aligned, right after the end of another function (return + padding).
pub fn scan_pointers(img: &Image, lo: u32, hi: u32) -> BTreeSet<u32> {
    let mut out = BTreeSet::new();
    let mut a = img.base;
    let end = img.base + img.mem.len() as u32;
    while a + 4 <= end {
        let t = img.l(a);
        if t >= lo && t < hi && t % 4 == 0 {
            let p1 = img.w(t - 2);
            let p2 = img.w(t - 4);
            let _ = (p1, p2);
            let first = img.w(t);
            if !matches!(sh4::decode(first, t).flow, Flow::Unknown) { out.insert(t); }
        }
        a += 4;
    }
    out
}
