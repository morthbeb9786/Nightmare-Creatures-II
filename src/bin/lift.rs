// lift: translate the SH-4 code of one module into C++.
//
// usage: lift <memory.bin> <functions.txt> <virtual base hex> <code rva hex> <code size hex> <output folder> [imports.txt module name]
//
// The output (game derived, private) is written to <output folder>:
//   funcs.h      prototypes of every translated function
//   lift_NNN.cpp the translated functions, 100 per file
//   table.cpp    table of function addresses for run time lookup
//   imports.cpp  the module's imported OS functions (address, name), if imports.txt was given
//   report.txt   what was found

#[path = "../lift.rs"]
mod lift;
#[path = "../sh4.rs"]
mod sh4;

use lift::{Ctx, Image, Stats};
use std::collections::{BTreeSet, HashSet};
use std::fmt::Write as _;
use std::fs;
use std::path::Path;

fn hex(s: &str) -> u32 { u32::from_str_radix(s.trim_start_matches("0x"), 16).expect("bad hex") }

fn main() {
    let a: Vec<String> = std::env::args().collect();
    if a.len() != 7 && a.len() != 9 {
        eprintln!("usage: lift <memory.bin> <functions.txt> <virtual base hex> <code rva hex> <code size hex> <output folder> [imports.txt module name]");
        std::process::exit(2);
    }
    let mem = fs::read(&a[1]).expect("cannot read memory.bin");
    let base = hex(&a[3]);
    let lo = base + hex(&a[4]);
    let hi = lo + hex(&a[5]);
    let out = Path::new(&a[6]);
    let img = Image { base, mem };

    // function starts from the table
    let mut funcs: BTreeSet<u32> = BTreeSet::new();
    let table = fs::read_to_string(&a[2]).expect("cannot read functions.txt");
    let mut from_table = 0;
    let mut table_ranges: Vec<(u32, u32)> = vec![];
    for l in table.lines().skip(1) {
        if let Some(f) = l.split_whitespace().next() {
            let v = hex(f);
            if v >= lo && v < hi && v % 2 == 0 {
                funcs.insert(v); from_table += 1;
                // the second column is the unwind record: bits 8..30 hold the function length in instructions
                if let Some(w2) = l.split_whitespace().nth(1) { let w2 = hex(w2); let len = ((w2 >> 8) & 0x3fffff) * 2; if len > 4 { table_ranges.push((v, v + len)); } }
            }
        }
    }

    // discovery: lift everything, add the call and jump targets that are code, repeat until stable.
    // Also add code pointers stored as data or loaded as constants (callbacks, vtable entries) when they point
    // into the gap after a function's last reachable instruction (so never into the middle of a function).
    let data_ptrs = lift::scan_pointers(&img, lo, hi);
    let mut from_ptr = 0;
    let mut skipped_slots = 0;
    let mut rounds = 0;
    loop {
        rounds += 1;
        let set: HashSet<u32> = funcs.iter().cloned().collect();
        let cx = Ctx { img: &img, funcs: &set, code_lo: lo, code_hi: hi };
        let starts: Vec<u32> = funcs.iter().cloned().collect();
        let mut found: BTreeSet<u32> = BTreeSet::new();
        let mut cand: BTreeSet<u32> = data_ptrs.clone();
        let mut extents: Vec<u32> = Vec::with_capacity(starts.len());
        for (i, &s) in starts.iter().enumerate() {
            let end = if i + 1 < starts.len() { starts[i + 1] } else { hi };
            let l = lift::lift_function(&cx, s, end);
            extents.push(l.extent);
            for t in l.calls { if t >= lo && t < hi && t % 2 == 0 && !set.contains(&t) { found.insert(t); } }
            for t in l.lits { cand.insert(t); }
        }
        for t in cand {
            if t < lo || t >= hi || t % 4 != 0 || set.contains(&t) { continue; }
            let i = match starts.binary_search(&t) { Ok(_) => continue, Err(i) => i };
            if i == 0 { continue; }
            if t < extents[i - 1] { continue; }                       // inside a function that is already reached
            if matches!(sh4::decode(img.w(t), t).flow, sh4::Flow::Unknown) { continue; }
            // an address right after a branch, call or return is that instruction's delay slot, never a function start
            { use sh4::Flow::*; let p = sh4::decode(img.w(t - 2), t - 2).flow;
              if matches!(p, Branch { .. } | Call { .. } | Return | IndirectJump { .. } | CondBranch { delay: true, .. }) { skipped_slots += 1; continue; } }
            if found.insert(t) { from_ptr += 1; }
        }
        // a start inside a function the table describes is never real: it would split that function and drop its tail
        found.retain(|t| !table_ranges.iter().any(|&(a, b)| *t > a && *t < b));
        if found.is_empty() || rounds > 8 { break; }
        for t in found { funcs.insert(t); }
    }

    // final translation
    let set: HashSet<u32> = funcs.iter().cloned().collect();
    let cx = Ctx { img: &img, funcs: &set, code_lo: lo, code_hi: hi };
    let starts: Vec<u32> = funcs.iter().cloned().collect();
    fs::create_dir_all(out).expect("cannot create output folder");
    // clear old output so no stale files stay behind
    for e in fs::read_dir(out).unwrap().flatten() {
        let n = e.file_name().to_string_lossy().to_string();
        if n.starts_with("lift_") && n.ends_with(".cpp") { let _ = fs::remove_file(e.path()); }
    }
    let mut total = Stats::default();
    let mut header = String::from("// generated: prototypes of translated functions\n#pragma once\n#include \"sh4rt.h\"\n");
    let mut chunk = String::new();
    let mut chunk_no = 0;
    let mut in_chunk = 0;
    let mut bad_funcs: Vec<(u32, Stats)> = vec![];
    for (i, &s) in starts.iter().enumerate() {
        let end = if i + 1 < starts.len() { starts[i + 1] } else { hi };
        let l = lift::lift_function(&cx, s, end);
        let _ = writeln!(header, "void f_{:08x}(Cpu& c);", s);
        let st = &l.stats;
        total.insns += st.insns; total.unknown += st.unknown; total.mode_conflicts += st.mode_conflicts;
        total.mode_unknown += st.mode_unknown; total.switches += st.switches;
        total.dynamic_jumps += st.dynamic_jumps; total.trapa += st.trapa;
        if st.unknown > 0 || st.mode_conflicts > 0 { bad_funcs.push((s, st.clone())); }
        if chunk.is_empty() { chunk.push_str("// generated by lift (private, game derived)\n#include \"funcs.h\"\n\n"); }
        chunk.push_str(&l.code);
        chunk.push('\n');
        in_chunk += 1;
        if in_chunk == 100 || i + 1 == starts.len() {
            fs::write(out.join(format!("lift_{:03}.cpp", chunk_no)), &chunk).unwrap();
            chunk.clear(); chunk_no += 1; in_chunk = 0;
        }
    }
    fs::write(out.join("funcs.h"), header).unwrap();
    let mut t = String::from("// generated: function address table\n#include \"funcs.h\"\nconst GuestFunc g_funcs[] = {\n");
    for s in &starts { let _ = writeln!(t, "  {{ {:#x}u, f_{:08x} }},", s, s); }
    t.push_str("};\nconst unsigned g_nfuncs = sizeof(g_funcs) / sizeof(g_funcs[0]);\n");
    fs::write(out.join("table.cpp"), t).unwrap();

    // imported OS functions of the module, from the imports list the extractor wrote
    if a.len() == 9 {
        let txt = fs::read_to_string(&a[7]).expect("cannot read imports.txt");
        let header = format!("== {}:", a[8]);
        let mut on = false;
        let mut im = String::from("// generated: imported OS functions of the module (target address, name)\n#include \"sh4rt.h\"\nconst HostImport g_imports[] = {\n");
        let mut n = 0;
        for l in txt.lines() {
            if l.starts_with("== ") { on = l.starts_with(&header); continue; }
            if !on { continue; }
            if let (Some(i), Some(name)) = (l.find("-> 0x"), l.split_whitespace().last()) {
                let t = l[i + 5..].split_whitespace().next().unwrap_or("0");
                let _ = writeln!(im, "  {{ 0x{}u, \"{}\" }},", t, name);
                n += 1;
            }
        }
        im.push_str("};\nconst unsigned g_nimports = sizeof(g_imports) / sizeof(g_imports[0]);\n");
        fs::write(out.join("imports.cpp"), im).unwrap();
        println!("imported OS functions: {}", n);
    }
    let mut r = String::new();
    let _ = writeln!(r, "functions from the table: {}", from_table);
    let _ = writeln!(r, "functions found from stored pointers: {}", from_ptr);
    let _ = writeln!(r, "pointer candidates rejected because they are delay slots: {}", skipped_slots);
    let _ = writeln!(r, "functions after discovery: {} (rounds {})", starts.len(), rounds);
    let _ = writeln!(r, "instructions translated: {}", total.insns);
    let _ = writeln!(r, "switch tables: {}", total.switches);
    let _ = writeln!(r, "run time indirect jumps/calls: {}", total.dynamic_jumps);
    let _ = writeln!(r, "invalid instructions reached: {}", total.unknown);
    let _ = writeln!(r, "trapa: {}", total.trapa);
    let _ = writeln!(r, "FP mode conflicts at joins: {}", total.mode_conflicts);
    let _ = writeln!(r, "FP mode loads from unknown values: {}", total.mode_unknown);
    let _ = writeln!(r, "files: {} lift_NNN.cpp", chunk_no);
    for (s, st) in bad_funcs.iter().take(60) { let _ = writeln!(r, "check f_{:08x}: unknown {} mode_conflicts {}", s, st.unknown, st.mode_conflicts); }
    fs::write(out.join("report.txt"), &r).unwrap();
    print!("{}", r);
}
