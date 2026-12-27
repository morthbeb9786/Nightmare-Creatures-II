// sh4_survey: disassembles the game program of a Dreamcast Windows CE title and reports what kind of
// code it holds, so we can judge how big the translation job is.
//
//   sh4_survey <memory.bin of the game module> <functions.txt> <virtual base> <code rva> <code size> <output folder>
//
// Writes survey.txt (summary) and disasm.txt (every function). Reads only; never modifies input.

#[path = "../sh4.rs"]
mod sh4;

use sh4::{decode, Flow};
use std::collections::{BTreeMap, BTreeSet};
use std::fs;
use std::path::Path;

type R<T> = Result<T, Box<dyn std::error::Error>>;

fn parse_hex(s: &str) -> Option<u32> {
    let t = s.trim().trim_start_matches("0x").trim_start_matches("0X");
    u32::from_str_radix(t, 16).ok()
}

fn main() {
    if let Err(e) = run() {
        eprintln!("\nERROR: {}", e);
        std::process::exit(1);
    }
}

fn run() -> R<()> {
    let a: Vec<String> = std::env::args().skip(1).collect();
    if a.len() < 6 {
        return Err("usage: sh4_survey <memory.bin> <functions.txt> <virtual base hex> <code rva hex> <code size hex> <output folder>".into());
    }
    let mem = fs::read(&a[0])?;
    let ftxt = fs::read_to_string(&a[1])?;
    let vbase = parse_hex(&a[2]).ok_or("bad virtual base")?;
    let code_rva = parse_hex(&a[3]).ok_or("bad code rva")?;
    let code_size = parse_hex(&a[4]).ok_or("bad code size")?;
    let out = Path::new(&a[5]);
    fs::create_dir_all(out)?;

    let code_lo = vbase + code_rva;
    let code_hi = code_lo + code_size;
    let rd16 = |addr: u32| -> u16 {
        let o = (addr - vbase) as usize;
        u16::from_le_bytes([mem[o], mem[o + 1]])
    };
    let rd32 = |addr: u32| -> u32 {
        let o = (addr - vbase) as usize;
        u32::from_le_bytes([mem[o], mem[o + 1], mem[o + 2], mem[o + 3]])
    };

    let mut funcs: Vec<u32> = Vec::new();
    for l in ftxt.lines().skip(1) {
        if let Some(f) = l.split_whitespace().next().and_then(parse_hex) {
            if f >= code_lo && f < code_hi {
                funcs.push(f);
            }
        }
    }
    funcs.sort();
    funcs.dedup();

    let mut hist: BTreeMap<String, u64> = BTreeMap::new();
    let mut total = 0u64;
    let mut unknown = 0u64;
    let mut pool_words = 0u64;
    let mut fp_ops = 0u64;
    let mut sz_pr_switches = 0u64;
    let mut jsr_total = 0u64;
    let mut jsr_resolved = 0u64;
    let mut jsr_to_known_func = 0u64;
    let mut jmp_indirect = 0u64;
    let mut bsr_total = 0u64;
    let mut bsr_to_known = 0u64;
    let mut sys_ops = 0u64;
    let mut call_targets: BTreeSet<u32> = BTreeSet::new();
    let fset: BTreeSet<u32> = funcs.iter().cloned().collect();
    let mut dis = String::new();
    let mut unknown_funcs = 0u64;
    let mut sizes: Vec<u32> = Vec::new();

    for (idx, &start) in funcs.iter().enumerate() {
        let end = if idx + 1 < funcs.len() { funcs[idx + 1] } else { code_hi };
        sizes.push(end - start);
        // first pass: find literal pool addresses read by this function
        let mut pool: BTreeSet<u32> = BTreeSet::new();
        let mut pc = start;
        while pc + 2 <= end {
            let ins = decode(rd16(pc), pc);
            if let Some((la, sz)) = ins.literal {
                pool.insert(la);
                if sz == 4 { pool.insert(la + 2); }
            }
            pc += 2;
        }
        dis.push_str(&format!("\n; function {:#010x}  ({} bytes)\n", start, end - start));
        let mut fu = 0;
        let mut pc = start;
        let mut regval: BTreeMap<u16, u32> = BTreeMap::new();
        while pc + 2 <= end {
            if pool.contains(&pc) {
                if pc % 4 == 0 && pool.contains(&(pc + 2)) && pc + 4 <= end {
                    dis.push_str(&format!("{:08x}:  .long {:#010x}\n", pc, rd32(pc)));
                    pc += 4;
                } else {
                    dis.push_str(&format!("{:08x}:  .word {:#06x}\n", pc, rd16(pc)));
                    pc += 2;
                }
                pool_words += 1;
                continue;
            }
            let w = rd16(pc);
            let ins = decode(w, pc);
            total += 1;
            let mn = ins.text.split(|c: char| c == ' ' ).next().unwrap_or("").to_string();
            *hist.entry(mn.clone()).or_insert(0) += 1;
            let mut note = String::new();
            if matches!(ins.flow, Flow::Unknown) { unknown += 1; fu += 1; }
            if mn.starts_with('f') && mn != "fmov" || mn == "fmov" || mn.starts_with("fmov") || mn == "float" || mn == "ftrc" || mn == "flds" || mn == "fsts" { fp_ops += 1; }
            if w == 0xf3fd || w == 0xfbfd { sz_pr_switches += 1; }
            if mn == "lds" && ins.text.contains("fpscr") { sz_pr_switches += 1; }
            if matches!(mn.as_str(), "ldc" | "stc" | "ldtlb" | "sleep" | "trapa" | "rte" | "ocbi" | "ocbp" | "ocbwb" | "pref") { sys_ops += 1; }
            if let Some((la, sz)) = ins.literal {
                if sz == 4 && la + 4 <= code_hi.max(vbase + mem.len() as u32) {
                    let v = rd32(la);
                    let reg: u16 = ins.text.rsplit('r').next().and_then(|x| x.parse().ok()).unwrap_or(99);
                    regval.insert(reg, v);
                    note = format!("   ; = {:#x}", v);
                }
            }
            match ins.flow {
                Flow::IndirectJump { reg, call, relative: false } => {
                    if call { jsr_total += 1; } else { jmp_indirect += 1; }
                    if let Some(&v) = regval.get(&(reg as u16)) {
                        if call {
                            jsr_resolved += 1;
                            call_targets.insert(v);
                            if fset.contains(&v) { jsr_to_known_func += 1; }
                        }
                        note = format!("   ; -> {:#x}", v);
                    }
                }
                Flow::IndirectJump { relative: true, .. } => { jmp_indirect += 1; }
                Flow::Call { target } => {
                    bsr_total += 1;
                    call_targets.insert(target);
                    if fset.contains(&target) { bsr_to_known += 1; }
                }
                _ => {}
            }
            dis.push_str(&format!("{:08x}:  {:04x}  {}{}\n", pc, w, ins.text, note));
            pc += 2;
        }
        if fu > 0 { unknown_funcs += 1; }
    }

    sizes.sort();
    let mut s = String::new();
    s.push_str(&format!("code range {:#x}-{:#x}  ({} bytes)\n", code_lo, code_hi, code_size));
    s.push_str(&format!("functions in the table inside the code: {}\n", funcs.len()));
    s.push_str(&format!("function size bytes: smallest {}  median {}  largest {}\n", sizes[0], sizes[sizes.len() / 2], sizes[sizes.len() - 1]));
    s.push_str(&format!("instructions decoded: {}   literal pool words skipped: {}\n", total, pool_words));
    s.push_str(&format!("unknown opcodes: {}  (in {} functions)\n", unknown, unknown_funcs));
    s.push_str(&format!("floating point instructions: {}   fpscr/fschg/frchg mode switches: {}\n", fp_ops, sz_pr_switches));
    s.push_str(&format!("system/privileged/cache instructions: {}\n", sys_ops));
    s.push_str(&format!("bsr calls: {} (to known functions: {})\n", bsr_total, bsr_to_known));
    s.push_str(&format!("jsr calls: {} (target found in a literal: {}, of those to known functions: {})\n", jsr_total, jsr_resolved, jsr_to_known_func));
    s.push_str(&format!("indirect jumps (jmp/braf/bsrf): {}\n", jmp_indirect));
    s.push_str(&format!("distinct call targets: {}\n\ninstruction counts:\n", call_targets.len()));
    let mut hv: Vec<_> = hist.into_iter().collect();
    hv.sort_by(|a, b| b.1.cmp(&a.1));
    for (k, v) in hv {
        s.push_str(&format!("  {:<12} {}\n", k, v));
    }
    fs::write(out.join("survey.txt"), &s)?;
    fs::write(out.join("disasm.txt"), &dis)?;
    println!("{}", s.lines().take(14).collect::<Vec<_>>().join("\n"));
    Ok(())
}
