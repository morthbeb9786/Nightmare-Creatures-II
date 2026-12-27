// sh4: a decoder for SH-4 machine code (little endian, as used by the Dreamcast).
//
// decode() turns one 16 bit instruction word into its text and what it does to control flow, which
// is what a disassembler, a function finder and the later translator all need. It is written from
// the public SH-4 instruction set (opcode tables in the Renesas manual), and contains no game code.

#[derive(Clone, Copy, Debug, PartialEq)]
pub enum Flow {
    /// ordinary instruction, execution continues with the next one
    Next,
    /// conditional branch to an address; `delay` = the following instruction runs first
    CondBranch { target: u32, delay: bool },
    /// unconditional branch to an address (BRA)
    Branch { target: u32 },
    /// call to an address (BSR); the delay slot runs first
    Call { target: u32 },
    /// register based branch or call (JMP, JSR, BRAF, BSRF); `reg` holds the target (or an offset for the F forms)
    IndirectJump { reg: u8, call: bool, relative: bool },
    /// RTS or RTE
    Return,
    /// the instruction is not valid SH-4 (usually data inside code)
    Unknown,
}

#[derive(Clone, Debug)]
pub struct Insn {
    pub text: String,
    pub flow: Flow,
    /// instruction has a delay slot (the next instruction executes before the branch happens)
    pub delay: bool,
    /// for PC relative loads: the address of the literal being read, and its size in bytes
    pub literal: Option<(u32, u8)>,
}

fn r(n: u16) -> String { format!("r{}", n) }
fn fr(n: u16) -> String { format!("fr{}", n) }

pub fn decode(w: u16, pc: u32) -> Insn {
    let n = ((w >> 8) & 0xf) as u16;
    let m = ((w >> 4) & 0xf) as u16;
    let d = (w & 0xf) as u16;
    let i8 = (w & 0xff) as u8;
    let s8 = i8 as i8 as i32;
    let mut flow = Flow::Next;
    let mut delay = false;
    let mut literal = None;
    let t: String = match w >> 12 {
        0x0 => match w {
            0x0009 => "nop".into(),
            0x000b => { flow = Flow::Return; delay = true; "rts".into() }
            0x002b => { flow = Flow::Return; delay = true; "rte".into() }
            0x0008 => "clrt".into(),
            0x0018 => "sett".into(),
            0x0019 => "div0u".into(),
            0x001b => "sleep".into(),
            0x0028 => "clrmac".into(),
            0x0038 => "ldtlb".into(),
            0x0048 => "clrs".into(),
            0x0058 => "sets".into(),
            _ => match d {
                0x2 => {
                    if m & 8 != 0 { format!("stc r{}_bank,{}", m & 7, r(n)) }
                    else {
                        match m { 0 => format!("stc sr,{}", r(n)), 1 => format!("stc gbr,{}", r(n)), 2 => format!("stc vbr,{}", r(n)), 3 => format!("stc ssr,{}", r(n)), 4 => format!("stc spc,{}", r(n)), _ => "?".into() }
                    }
                }
                0x3 => match m {
                    0 => { flow = Flow::IndirectJump { reg: n as u8, call: true, relative: true }; delay = true; format!("bsrf {}", r(n)) }
                    2 => { flow = Flow::IndirectJump { reg: n as u8, call: false, relative: true }; delay = true; format!("braf {}", r(n)) }
                    8 => format!("pref @{}", r(n)),
                    9 => format!("ocbi @{}", r(n)),
                    0xa => format!("ocbp @{}", r(n)),
                    0xb => format!("ocbwb @{}", r(n)),
                    0xc => format!("movca.l r0,@{}", r(n)),
                    _ => "?".into(),
                },
                0x4 => format!("mov.b {},@(r0,{})", r(m), r(n)),
                0x5 => format!("mov.w {},@(r0,{})", r(m), r(n)),
                0x6 => format!("mov.l {},@(r0,{})", r(m), r(n)),
                0x7 => format!("mul.l {},{}", r(m), r(n)),
                0x9 if m == 2 => format!("movt {}", r(n)),
                0xa => match m { 0 => format!("sts mach,{}", r(n)), 1 => format!("sts macl,{}", r(n)), 2 => format!("sts pr,{}", r(n)), 3 => format!("stc sgr,{}", r(n)), 5 => format!("sts fpul,{}", r(n)), 6 => format!("sts fpscr,{}", r(n)), 0xf => format!("stc dbr,{}", r(n)), _ => "?".into() },
                0xc => format!("mov.b @(r0,{}),{}", r(m), r(n)),
                0xd => format!("mov.w @(r0,{}),{}", r(m), r(n)),
                0xe => format!("mov.l @(r0,{}),{}", r(m), r(n)),
                0xf => format!("mac.l @{}+,@{}+", r(m), r(n)),
                _ => "?".into(),
            },
        },
        0x1 => format!("mov.l {},@({},{})", r(m), d * 4, r(n)),
        0x2 => match d {
            0 => format!("mov.b {},@{}", r(m), r(n)),
            1 => format!("mov.w {},@{}", r(m), r(n)),
            2 => format!("mov.l {},@{}", r(m), r(n)),
            4 => format!("mov.b {},@-{}", r(m), r(n)),
            5 => format!("mov.w {},@-{}", r(m), r(n)),
            6 => format!("mov.l {},@-{}", r(m), r(n)),
            7 => format!("div0s {},{}", r(m), r(n)),
            8 => format!("tst {},{}", r(m), r(n)),
            9 => format!("and {},{}", r(m), r(n)),
            0xa => format!("xor {},{}", r(m), r(n)),
            0xb => format!("or {},{}", r(m), r(n)),
            0xc => format!("cmp/str {},{}", r(m), r(n)),
            0xd => format!("xtrct {},{}", r(m), r(n)),
            0xe => format!("mulu.w {},{}", r(m), r(n)),
            0xf => format!("muls.w {},{}", r(m), r(n)),
            _ => "?".into(),
        },
        0x3 => match d {
            0 => format!("cmp/eq {},{}", r(m), r(n)),
            2 => format!("cmp/hs {},{}", r(m), r(n)),
            3 => format!("cmp/ge {},{}", r(m), r(n)),
            4 => format!("div1 {},{}", r(m), r(n)),
            5 => format!("dmulu.l {},{}", r(m), r(n)),
            6 => format!("cmp/hi {},{}", r(m), r(n)),
            7 => format!("cmp/gt {},{}", r(m), r(n)),
            8 => format!("sub {},{}", r(m), r(n)),
            0xa => format!("subc {},{}", r(m), r(n)),
            0xb => format!("subv {},{}", r(m), r(n)),
            0xc => format!("add {},{}", r(m), r(n)),
            0xd => format!("dmuls.l {},{}", r(m), r(n)),
            0xe => format!("addc {},{}", r(m), r(n)),
            0xf => format!("addv {},{}", r(m), r(n)),
            _ => "?".into(),
        },
        0x4 => match d {
            0xc => format!("shad {},{}", r(m), r(n)),
            0xd => format!("shld {},{}", r(m), r(n)),
            0xf => format!("mac.w @{}+,@{}+", r(m), r(n)),
            0xe if m & 8 != 0 => format!("ldc {},r{}_bank", r(n), m & 7),
            0x3 if m & 8 != 0 => format!("stc.l r{}_bank,@-{}", m & 7, r(n)),
            0x7 if m & 8 != 0 => format!("ldc.l @{}+,r{}_bank", r(n), m & 7),
            _ => match i8 {
                0x00 => format!("shll {}", r(n)),
                0x01 => format!("shlr {}", r(n)),
                0x02 => format!("sts.l mach,@-{}", r(n)),
                0x03 => format!("stc.l sr,@-{}", r(n)),
                0x04 => format!("rotl {}", r(n)),
                0x05 => format!("rotr {}", r(n)),
                0x06 => format!("lds.l @{}+,mach", r(n)),
                0x07 => format!("ldc.l @{}+,sr", r(n)),
                0x08 => format!("shll2 {}", r(n)),
                0x09 => format!("shlr2 {}", r(n)),
                0x0a => format!("lds {},mach", r(n)),
                0x0b => { flow = Flow::IndirectJump { reg: n as u8, call: true, relative: false }; delay = true; format!("jsr @{}", r(n)) }
                0x0e => format!("ldc {},sr", r(n)),
                0x10 => format!("dt {}", r(n)),
                0x11 => format!("cmp/pz {}", r(n)),
                0x12 => format!("sts.l macl,@-{}", r(n)),
                0x13 => format!("stc.l gbr,@-{}", r(n)),
                0x15 => format!("cmp/pl {}", r(n)),
                0x16 => format!("lds.l @{}+,macl", r(n)),
                0x17 => format!("ldc.l @{}+,gbr", r(n)),
                0x18 => format!("shll8 {}", r(n)),
                0x19 => format!("shlr8 {}", r(n)),
                0x1a => format!("lds {},macl", r(n)),
                0x1b => format!("tas.b @{}", r(n)),
                0x1e => format!("ldc {},gbr", r(n)),
                0x20 => format!("shal {}", r(n)),
                0x21 => format!("shar {}", r(n)),
                0x22 => format!("sts.l pr,@-{}", r(n)),
                0x23 => format!("stc.l vbr,@-{}", r(n)),
                0x24 => format!("rotcl {}", r(n)),
                0x25 => format!("rotcr {}", r(n)),
                0x26 => format!("lds.l @{}+,pr", r(n)),
                0x27 => format!("ldc.l @{}+,vbr", r(n)),
                0x28 => format!("shll16 {}", r(n)),
                0x29 => format!("shlr16 {}", r(n)),
                0x2a => format!("lds {},pr", r(n)),
                0x2b => { flow = Flow::IndirectJump { reg: n as u8, call: false, relative: false }; delay = true; format!("jmp @{}", r(n)) }
                0x2e => format!("ldc {},vbr", r(n)),
                0x32 => format!("stc.l sgr,@-{}", r(n)),
                0x33 => format!("stc.l ssr,@-{}", r(n)),
                0x37 => format!("ldc.l @{}+,ssr", r(n)),
                0x3e => format!("ldc {},ssr", r(n)),
                0x43 => format!("stc.l spc,@-{}", r(n)),
                0x47 => format!("ldc.l @{}+,spc", r(n)),
                0x4e => format!("ldc {},spc", r(n)),
                0x52 => format!("sts.l fpul,@-{}", r(n)),
                0x56 => format!("lds.l @{}+,fpul", r(n)),
                0x5a => format!("lds {},fpul", r(n)),
                0x62 => format!("sts.l fpscr,@-{}", r(n)),
                0x66 => format!("lds.l @{}+,fpscr", r(n)),
                0x6a => format!("lds {},fpscr", r(n)),
                0xf2 => format!("stc.l dbr,@-{}", r(n)),
                0xf6 => format!("ldc.l @{}+,dbr", r(n)),
                0xfa => format!("ldc {},dbr", r(n)),
                _ => "?".into(),
            },
        },
        0x5 => format!("mov.l @({},{}),{}", d * 4, r(m), r(n)),
        0x6 => match d {
            0 => format!("mov.b @{},{}", r(m), r(n)),
            1 => format!("mov.w @{},{}", r(m), r(n)),
            2 => format!("mov.l @{},{}", r(m), r(n)),
            3 => format!("mov {},{}", r(m), r(n)),
            4 => format!("mov.b @{}+,{}", r(m), r(n)),
            5 => format!("mov.w @{}+,{}", r(m), r(n)),
            6 => format!("mov.l @{}+,{}", r(m), r(n)),
            7 => format!("not {},{}", r(m), r(n)),
            8 => format!("swap.b {},{}", r(m), r(n)),
            9 => format!("swap.w {},{}", r(m), r(n)),
            0xa => format!("negc {},{}", r(m), r(n)),
            0xb => format!("neg {},{}", r(m), r(n)),
            0xc => format!("extu.b {},{}", r(m), r(n)),
            0xd => format!("extu.w {},{}", r(m), r(n)),
            0xe => format!("exts.b {},{}", r(m), r(n)),
            _ => format!("exts.w {},{}", r(m), r(n)),
        },
        0x7 => format!("add #{},{}", s8, r(n)),
        0x8 => match n {
            0 => format!("mov.b r0,@({},{})", d, r(m)),
            1 => format!("mov.w r0,@({},{})", d * 2, r(m)),
            4 => format!("mov.b @({},{}),r0", d, r(m)),
            5 => format!("mov.w @({},{}),r0", d * 2, r(m)),
            8 => format!("cmp/eq #{},r0", s8),
            9 | 0xb | 0xd | 0xf => {
                let target = (pc as i64 + 4 + (s8 as i64) * 2) as u32;
                let (nm, dl) = match n { 9 => ("bt", false), 0xb => ("bf", false), 0xd => ("bt/s", true), _ => ("bf/s", true) };
                flow = Flow::CondBranch { target, delay: dl };
                delay = dl;
                format!("{} {:#x}", nm, target)
            }
            _ => "?".into(),
        },
        0x9 => {
            let a = pc + 4 + (i8 as u32) * 2;
            literal = Some((a, 2));
            format!("mov.w @({:#x}),{}", a, r(n))
        }
        0xa | 0xb => {
            let mut disp = (w & 0xfff) as i32;
            if disp & 0x800 != 0 { disp -= 0x1000; }
            let target = (pc as i64 + 4 + (disp as i64) * 2) as u32;
            delay = true;
            if w >> 12 == 0xa { flow = Flow::Branch { target }; format!("bra {:#x}", target) }
            else { flow = Flow::Call { target }; format!("bsr {:#x}", target) }
        }
        0xc => match n {
            0 => format!("mov.b r0,@({},gbr)", i8),
            1 => format!("mov.w r0,@({},gbr)", i8 as u32 * 2),
            2 => format!("mov.l r0,@({},gbr)", i8 as u32 * 4),
            3 => format!("trapa #{}", i8),
            4 => format!("mov.b @({},gbr),r0", i8),
            5 => format!("mov.w @({},gbr),r0", i8 as u32 * 2),
            6 => format!("mov.l @({},gbr),r0", i8 as u32 * 4),
            7 => { let a = ((pc + 4) & !3) + i8 as u32 * 4; format!("mova @({:#x}),r0", a) }
            8 => format!("tst #{},r0", i8),
            9 => format!("and #{},r0", i8),
            0xa => format!("xor #{},r0", i8),
            0xb => format!("or #{},r0", i8),
            0xc => format!("tst.b #{},@(r0,gbr)", i8),
            0xd => format!("and.b #{},@(r0,gbr)", i8),
            0xe => format!("xor.b #{},@(r0,gbr)", i8),
            _ => format!("or.b #{},@(r0,gbr)", i8),
        },
        0xd => {
            let a = ((pc + 4) & !3) + (i8 as u32) * 4;
            literal = Some((a, 4));
            format!("mov.l @({:#x}),{}", a, r(n))
        }
        0xe => format!("mov #{},{}", s8, r(n)),
        _ => {
            // 0xF: floating point
            match d {
                0 => format!("fadd {},{}", fr(m), fr(n)),
                1 => format!("fsub {},{}", fr(m), fr(n)),
                2 => format!("fmul {},{}", fr(m), fr(n)),
                3 => format!("fdiv {},{}", fr(m), fr(n)),
                4 => format!("fcmp/eq {},{}", fr(m), fr(n)),
                5 => format!("fcmp/gt {},{}", fr(m), fr(n)),
                6 => format!("fmov.s @(r0,{}),{}", r(m), fr(n)),
                7 => format!("fmov.s {},@(r0,{})", fr(m), r(n)),
                8 => format!("fmov.s @{},{}", r(m), fr(n)),
                9 => format!("fmov.s @{}+,{}", r(m), fr(n)),
                0xa => format!("fmov.s {},@{}", fr(m), r(n)),
                0xb => format!("fmov.s {},@-{}", fr(m), r(n)),
                0xc => format!("fmov {},{}", fr(m), fr(n)),
                0xe => format!("fmac fr0,{},{}", fr(m), fr(n)),
                0xd => match m {
                    0 => format!("fsts fpul,{}", fr(n)),
                    1 => format!("flds {},fpul", fr(n)),
                    2 => format!("float fpul,{}", fr(n)),
                    3 => format!("ftrc {},fpul", fr(n)),
                    4 => format!("fneg {}", fr(n)),
                    5 => format!("fabs {}", fr(n)),
                    6 => format!("fsqrt {}", fr(n)),
                    7 => format!("fsrra {}", fr(n)),
                    8 => format!("fldi0 {}", fr(n)),
                    9 => format!("fldi1 {}", fr(n)),
                    0xa => format!("fcnvsd fpul,dr{}", n & 0xe),
                    0xb => format!("fcnvds dr{},fpul", n & 0xe),
                    0xe => format!("fipr fv{},fv{}", (n & 3) * 4, (n >> 2) * 4),
                    _ if w == 0xf3fd => "fschg".into(),
                    _ if w == 0xfbfd => "frchg".into(),
                    _ if m == 0xf && (n & 1) == 0 => format!("fsca fpul,dr{}", n & 0xe),
                    _ if m == 0xf && (n & 3) == 1 => format!("ftrv xmtrx,fv{}", (n >> 2) * 4),
                    _ if (m == 0x1 || m == 0x3 || m == 0x5) => "?".into(),
                    _ => "?".into(),
                },
                _ => "?".into(),
            }
        }
    };
    let (text, flow) = if t.contains('?') && matches!(flow, Flow::Next) { (format!(".word {:#06x}", w), Flow::Unknown) } else { (t, flow) };
    Insn { text, flow, delay, literal }
}
