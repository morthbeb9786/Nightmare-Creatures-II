// ce_extract: opens the Windows CE ROM image of a Dreamcast disc (0WINCEOS.BIN) and writes out
// what is inside it, so we can see the game program, the OS modules and the functions they call.
//
//   ce_extract <0WINCEOS.BIN> <output folder>
//
// Writes rom-info.txt, one folder per module (raw sections, the decompressed sections, a table of
// its layout, exports.txt, functions.txt and a flat memory image as the loader would build it),
// imports.txt (every OS function the program calls, by name) and the plain files of the ROM.
// It never modifies the input. The compression scheme was worked out from the data itself; this
// file contains no Microsoft code and no game data.

use std::fs;
use std::path::Path;

type R<T> = Result<T, Box<dyn std::error::Error>>;

const IMG_FILE_HDR: usize = 0x800; // the image file starts with 0x800 bytes before the first ROM byte
const ROM_SIG: u32 = 0x43454345; // "ECEC", stored 0x40 bytes into the image

fn u32le(d: &[u8], o: usize) -> u32 {
    u32::from_le_bytes([d[o], d[o + 1], d[o + 2], d[o + 3]])
}
fn u16le(d: &[u8], o: usize) -> u16 {
    u16::from_le_bytes([d[o], d[o + 1]])
}


// ---- ROM compression --------------------------------------------------------------------------
// Compressed sections and files start with a 3 byte size (the size after decompression), then a
// table with one 3 byte end offset per 4096 byte block, then the blocks. Each block is decoded
// on its own into a zeroed 4096 byte buffer:
//   a flag byte is followed by 8 items, lowest bit first. A 0 bit is one literal byte.
//   A 1 bit is a match, starting with a byte b0: low nibble n, high nibble h.
//     n == 1: a short match of 2 bytes copied from (current position - 2 - h).
//     n >= 2: one more byte b1; position = h | (b1 << 4) from the start of the block,
//             length = n + 1.
//     n == 0: like above but length = (next byte) + 17.
//   Matches may point at bytes not written yet in the block, which read as zero.
fn ce_decompress(b: &[u8]) -> Option<Vec<u8>> {
    if b.len() < 6 {
        return None;
    }
    let size = b[0] as usize | (b[1] as usize) << 8 | (b[2] as usize) << 16;
    let nb = (size + 4095) / 4096;
    if 3 + 3 * nb > b.len() {
        return None;
    }
    let mut ends = Vec::new();
    for i in 0..nb {
        ends.push(b[3 + 3 * i] as usize | (b[4 + 3 * i] as usize) << 8 | (b[5 + 3 * i] as usize) << 16);
    }
    let mut out = Vec::with_capacity(size);
    let mut start = 3 + 3 * nb;
    for &end in &ends {
        if end < start || end > b.len() {
            return None;
        }
        let data = &b[start..end];
        let t = (size - out.len()).min(4096);
        let mut buf = vec![0u8; 4096 + 600];
        let (mut w, mut p) = (0usize, 0usize);
        while p < data.len() && w < t {
            let fl = data[p];
            p += 1;
            for i in 0..8 {
                if w >= t || p >= data.len() {
                    break;
                }
                let b0 = data[p];
                p += 1;
                if (fl >> i) & 1 == 0 {
                    buf[w] = b0;
                    w += 1;
                    continue;
                }
                let n = (b0 & 15) as usize;
                let h = (b0 >> 4) as usize;
                let (src, len);
                if n == 1 {
                    if w < 2 + h {
                        return None;
                    }
                    src = w - 2 - h;
                    len = 2;
                } else {
                    if p >= data.len() {
                        return None;
                    }
                    let b1 = data[p] as usize;
                    p += 1;
                    src = h | (b1 << 4);
                    if n >= 2 {
                        len = n + 1;
                    } else {
                        if p >= data.len() {
                            return None;
                        }
                        len = data[p] as usize + 17;
                        p += 1;
                    }
                }
                if w + len > buf.len() {
                    return None;
                }
                for k in 0..len {
                    buf[w] = buf[src + k];
                    w += 1;
                }
            }
        }
        if w < t {
            return None;
        }
        out.extend_from_slice(&buf[..t]);
        start = end;
    }
    Some(out)
}

const SEC_COMPRESSED: u32 = 0x2000;

struct Export {
    module: String,
    name: Option<String>,
    ordinal: u32,
    rva: u32,
}

// Finds the export directory of a module image (a standard export directory somewhere in its
// memory) and returns every exported function.
fn find_exports(modname: &str, mem: &[u8]) -> Vec<Export> {
    let n = mem.len();
    let mut o = 0;
    while o + 40 <= n {
        let ch = u32le(mem, o);
        let nm = u32le(mem, o + 12) as usize;
        let base = u32le(mem, o + 16);
        let nf = u32le(mem, o + 20) as usize;
        let nn = u32le(mem, o + 24) as usize;
        let af = u32le(mem, o + 28) as usize;
        let an = u32le(mem, o + 32) as usize;
        let ao = u32le(mem, o + 36) as usize;
        if ch == 0 && nm > 0 && nm + 4 < n && nf > 0 && nf < 5000 && nn <= nf && af > 0 && an > 0 && ao > an && af + 4 * nf <= n
            && an + 4 * nn <= n && ao + 2 * nn <= n && base <= 65536
        {
            let s: Vec<u8> = mem[nm..(nm + 40).min(n)].iter().take_while(|&&c| c != 0).cloned().collect();
            if s.len() >= 3 && s.iter().all(|&c| (32..127).contains(&c)) && an + 4 * nn <= ao + 4 {
                let mut v = Vec::new();
                let mut named = vec![None; nf];
                for i in 0..nn {
                    let p = u32le(mem, an + 4 * i) as usize;
                    let ord = u16le(mem, ao + 2 * i) as usize;
                    if p < n && ord < nf {
                        let e = mem[p..].iter().position(|&c| c == 0).unwrap_or(0);
                        named[ord] = Some(String::from_utf8_lossy(&mem[p..p + e]).to_string());
                    }
                }
                for i in 0..nf {
                    let a = u32le(mem, af + 4 * i);
                    if a != 0 {
                        v.push(Export { module: modname.to_string(), name: named[i].clone(), ordinal: base + i as u32, rva: a });
                    }
                }
                return v;
            }
        }
        o += 4;
    }
    Vec::new()
}

struct Image {
    d: Vec<u8>,
    base: u32, // address of the first ROM byte (after the 0x800 header)
}

impl Image {
    fn off(&self, addr: u32) -> Option<usize> {
        if addr < self.base {
            return None;
        }
        let o = (addr - self.base) as usize + IMG_FILE_HDR;
        if o < self.d.len() { Some(o) } else { None }
    }
    fn cstr(&self, addr: u32) -> String {
        match self.off(addr) {
            Some(o) => {
                let e = self.d[o..].iter().position(|&c| c == 0).unwrap_or(0);
                String::from_utf8_lossy(&self.d[o..o + e]).to_string()
            }
            None => String::new(),
        }
    }
}

struct Section {
    vsize: u32,
    rva: u32,
    psize: u32,
    dataptr: u32,
    realaddr: u32,
    flags: u32,
}

struct Module {
    name: String,
    size: u32,
    load: u32,
    objcnt: u16,
    flags: u16,
    entry_rva: u32,
    vbase: u32,
    vsize: u32,
    stack: u32,
    subsys: (u16, u16),
    units: Vec<(u32, u32)>, // export, import, resource, exception, security, fixup
    secs: Vec<Section>,
}

// the order in which the ROM header lists them (the first is the import directory, the third is a
// table of function start addresses used for exception handling)
const UNIT_NAMES: [&str; 6] = ["import", "resource", "functions", "unit3", "unit4", "fixup"];

fn main() {
    if let Err(e) = run() {
        eprintln!("\nERROR: {}", e);
        std::process::exit(1);
    }
}

fn run() -> R<()> {
    let args: Vec<String> = std::env::args().skip(1).collect();
    if args.len() < 2 {
        return Err("usage: ce_extract <0WINCEOS.BIN> <output folder>".into());
    }
    let d = fs::read(&args[0])?;
    let out = Path::new(&args[1]);
    fs::create_dir_all(out)?;

    // find the ROM signature that sits 0x40 bytes into the image; the table-of-contents pointer follows it
    let mut sig = None;
    let mut o = 0;
    while o + 8 <= d.len().min(0x4000) {
        if u32le(&d, o) == ROM_SIG {
            sig = Some(o);
            break;
        }
        o += 4;
    }
    let sig = sig.ok_or("no ROM signature (ECEC) found in the first 16 KB: not a Windows CE ROM image?")?;
    let ptoc = u32le(&d, sig + 4);
    let img_start_off = sig - 0x40; // file offset of the first ROM byte
    if img_start_off != IMG_FILE_HDR {
        eprintln!("note: image starts at file offset {:#x}, not the usual {:#x}", img_start_off, IMG_FILE_HDR);
    }
    // The first bytes of the image are loaded at a fixed address. Find the base so that the table of
    // contents pointer lands inside the file, trying the usual Dreamcast RAM addresses.
    let mut image = None;
    for &base in &[0x8c010000u32, 0x8c000000, 0x8c001000, 0x8c008000, 0x8c020000] {
        let im = Image { d: d.clone(), base };
        if let Some(ro) = im.off(ptoc) {
            if ro + 0x54 <= d.len() {
                let nummods = u32le(&d, ro + 16);
                let numfiles = u32le(&d, ro + 48);
                if nummods > 0 && nummods < 300 && numfiles < 3000 {
                    image = Some((im, ro));
                    break;
                }
            }
        }
    }
    let (im, ro) = image.ok_or("could not place the table of contents (unknown load address)")?;
    let d = &im.d;

    let mut info = String::new();
    let nummods = u32le(d, ro + 16) as usize;
    let numfiles = u32le(d, ro + 48) as usize;
    info.push_str(&format!("image: {}\n", args[0]));
    info.push_str(&format!("first ROM byte at address {:#010x}, table of contents at {:#010x} (file offset {:#x})\n", im.base, ptoc, ro));
    info.push_str(&format!("modules: {}  files: {}\n", nummods, numfiles));
    info.push_str(&format!(
        "ROM {:#010x}-{:#010x}, RAM {:#010x}-{:#010x}\n\n",
        u32le(d, ro + 8), u32le(d, ro + 12), u32le(d, ro + 20), u32le(d, ro + 28)
    ));

    let mut mods = Vec::new();
    let mut p = ro + 0x54;
    for _ in 0..nummods {
        let size = u32le(d, p + 12);
        let nameptr = u32le(d, p + 16);
        let e32 = u32le(d, p + 20);
        let o32 = u32le(d, p + 24);
        let load = u32le(d, p + 28);
        p += 32;
        let name = im.cstr(nameptr);
        let e = im.off(e32).ok_or("bad module header pointer")?;
        let objcnt = u16le(d, e);
        let mut units = Vec::new();
        for i in 0..6 {
            units.push((u32le(d, e + 0x24 + i * 8), u32le(d, e + 0x28 + i * 8)));
        }
        let oo = im.off(o32).ok_or("bad section table pointer")?;
        let mut secs = Vec::new();
        for s in 0..objcnt as usize {
            let q = oo + s * 24;
            secs.push(Section { vsize: u32le(d, q), rva: u32le(d, q + 4), psize: u32le(d, q + 8), dataptr: u32le(d, q + 12), realaddr: u32le(d, q + 16), flags: u32le(d, q + 20) });
        }
        mods.push(Module {
            name,
            size,
            load,
            objcnt,
            flags: u16le(d, e + 2),
            entry_rva: u32le(d, e + 4),
            vbase: u32le(d, e + 8),
            subsys: (u16le(d, e + 12), u16le(d, e + 14)),
            stack: u32le(d, e + 16),
            vsize: u32le(d, e + 20),
            units,
            secs,
        });
    }

    for m in &mods {
        info.push_str(&format!(
            "{:<14} size {:>8}  load {:#010x}  virtual base {:#010x}  entry rva {:#08x}  virtual size {:#08x}  sections {}\n",
            m.name, m.size, m.load, m.vbase, m.entry_rva, m.vsize, m.objcnt
        ));
    }

    // per-module output: raw and decompressed sections, a flat memory image, exports, function table
    let mut mems: Vec<Vec<u8>> = Vec::new();
    let mut all_exports: Vec<Export> = Vec::new();
    let mut ndec = 0;
    let mut nfail = 0;
    for m in &mods {
        let dir = out.join("modules").join(&m.name);
        fs::create_dir_all(&dir)?;
        let mut t = String::new();
        t.push_str(&format!(
            "{}\nsize in ROM {}  load address {:#010x}\nvirtual base {:#010x}  entry rva {:#x}  virtual size {:#x}  stack {:#x}  flags {:#06x}  subsystem {}.{}\n",
            m.name, m.size, m.load, m.vbase, m.entry_rva, m.vsize, m.stack, m.flags, m.subsys.0, m.subsys.1
        ));
        for (i, (rva, sz)) in m.units.iter().enumerate() {
            if *rva != 0 || *sz != 0 {
                t.push_str(&format!("unit {:<10} rva {:#010x} size {:#x}\n", UNIT_NAMES[i], rva, sz));
            }
        }
        t.push_str("\nsections: n  rva  virtual size  stored size  ROM address  load address  flags\n");
        let mut flat = if m.vsize > 0 && m.vsize < 0x2000000 { vec![0u8; m.vsize as usize] } else { Vec::new() };
        for (i, s) in m.secs.iter().enumerate() {
            t.push_str(&format!(
                "  {}  {:#010x}  {:#010x}  {:#010x}  {:#010x}  {:#010x}  {:#010x}{}\n",
                i, s.rva, s.vsize, s.psize, s.dataptr, s.realaddr, s.flags,
                if s.flags & SEC_COMPRESSED != 0 { "  (compressed)" } else { "" }
            ));
            if s.psize == 0 {
                continue;
            }
            let o = match im.off(s.dataptr) {
                Some(o) => o,
                None => {
                    t.push_str("     (section data is not inside the ROM image)\n");
                    continue;
                }
            };
            let end = (o + s.psize as usize).min(d.len());
            let raw = &d[o..end];
            fs::write(dir.join(format!("section{}_rva{:06x}.bin", i, s.rva)), raw)?;
            let mut content: Vec<u8> = raw.to_vec();
            if s.flags & SEC_COMPRESSED != 0 {
                match ce_decompress(raw) {
                    Some(dec) => {
                        fs::write(dir.join(format!("section{}_rva{:06x}.decompressed", i, s.rva)), &dec)?;
                        content = dec;
                        ndec += 1;
                    }
                    None => {
                        t.push_str("     (could not decompress this section)\n");
                        nfail += 1;
                    }
                }
            }
            let dst = s.rva as usize;
            let n = content.len().min(s.vsize.max(0) as usize);
            if !flat.is_empty() && dst + n <= flat.len() {
                flat[dst..dst + n].copy_from_slice(&content[..n]);
            }
        }
        if !flat.is_empty() {
            fs::write(dir.join("memory.bin"), &flat)?;
            t.push_str(&format!("\nmemory.bin = the module as loaded (compressed sections decompressed), virtual base {:#010x}, {} bytes (rva 0 is its first byte)\n", m.vbase, flat.len()));
        }
        // exports
        let ex = find_exports(&m.name, &flat);
        if !ex.is_empty() {
            let mut et = String::new();
            for e in &ex {
                et.push_str(&format!("ordinal {:>5}  rva {:#08x}  {}\n", e.ordinal, e.rva, e.name.clone().unwrap_or_default()));
            }
            fs::write(dir.join("exports.txt"), et)?;
            t.push_str(&format!("exports: {} (see exports.txt)\n", ex.len()));
        }
        all_exports.extend(ex);
        // function table: 8 byte entries, first word a function start address (virtual), the second
        // word describes it
        let (frva, fsz) = m.units[2];
        if fsz >= 8 && (frva as usize) + (fsz as usize) <= flat.len() {
            let mut ft = String::from("function start (virtual address)  info word\n");
            let mut cnt = 0;
            let mut q = frva as usize;
            while q + 8 <= (frva + fsz) as usize {
                ft.push_str(&format!("{:#010x}  {:#010x}\n", u32le(&flat, q), u32le(&flat, q + 4)));
                q += 8;
                cnt += 1;
            }
            fs::write(dir.join("functions.txt"), ft)?;
            t.push_str(&format!("function table: {} entries (see functions.txt)\n", cnt));
        }
        fs::write(dir.join("module.txt"), t)?;
        mems.push(flat);
    }
    info.push_str(&format!("\ncompressed sections decompressed: {}, failed: {}\n", ndec, nfail));

    // The OS functions each module calls. Programs call the OS through small stubs
    //   mov.l @(pc),r0 ; mov.l @r0,r0 ; jmp @r0 ; nop ; .long <slot address>
    // and the ROM tool has already filled each slot with the address of the real function, so the
    // slot value says which module and which function.
    let mut imptxt = String::new();
    for (mi, m) in mods.iter().enumerate() {
        let flat = &mems[mi];
        let mut found: Vec<(u32, u32, u32)> = Vec::new(); // stub address, slot address, target
        for s in &m.secs {
            if s.flags & 0x20 == 0 {
                continue; // code sections only
            }
            let o = match im.off(s.dataptr) { Some(o) => o, None => continue };
            let end = (o + s.psize as usize).min(d.len());
            let mut q = o;
            while q + 12 <= end {
                let (a, b, c, e) = (u16le(d, q), u16le(d, q + 2), u16le(d, q + 4), u16le(d, q + 6));
                if (a >> 8) == 0xd0 && b == 0x6002 && c == 0x402b && e == 0x0009 {
                    let pc = (q - o) as u32 + s.rva + m.vbase; // virtual address of this stub
                    let lit = ((pc + 4) & !3) + (a & 0xff) as u32 * 4;
                    let lo = (lit - m.vbase) as usize; // rva of the literal
                    let lo_o = lo as i64 - s.rva as i64;
                    if lo_o >= 0 && (o + lo_o as usize + 4) <= d.len() {
                        let slot = u32le(d, o + lo_o as usize);
                        let sr = slot.wrapping_sub(m.vbase) as usize;
                        if sr + 4 <= flat.len() {
                            found.push((pc, slot, u32le(flat, sr)));
                        }
                    }
                    q += 12;
                } else {
                    q += 2;
                }
            }
        }
        if found.is_empty() {
            continue;
        }
        found.sort_by_key(|f| f.1);
        imptxt.push_str(&format!("== {}: {} imported functions (stub address, slot address, target)\n", m.name, found.len()));
        for (stub, slot, target) in found {
            let mut what = String::from("(unknown)");
            for (ti, tm) in mods.iter().enumerate() {
                if target >= tm.vbase && target < tm.vbase + tm.vsize {
                    let rva = target - tm.vbase;
                    let _ = ti;
                    let hits: Vec<&Export> = all_exports.iter().filter(|e| e.module == tm.name && e.rva == rva).collect();
                    what = if hits.is_empty() {
                        format!("{} + {:#x}", tm.name, rva)
                    } else {
                        hits.iter().map(|e| format!("{}!{}", e.module, e.name.clone().unwrap_or_else(|| format!("#{}", e.ordinal)))).collect::<Vec<_>>().join(" | ")
                    };
                }
            }
            imptxt.push_str(&format!("  stub {:#08x}  slot {:#08x}  -> {:#010x}  {}\n", stub, slot, target, what));
        }
        imptxt.push('\n');
    }
    fs::write(out.join("imports.txt"), &imptxt)?;

    // the plain files stored in the ROM
    let mut p = ro + 0x54 + nummods * 32;
    info.push_str("\nfiles in the ROM image:\n");
    for _ in 0..numfiles {
        let real = u32le(d, p + 12);
        let comp = u32le(d, p + 16);
        let nameptr = u32le(d, p + 20);
        let load = u32le(d, p + 24);
        p += 28;
        let name = im.cstr(nameptr);
        info.push_str(&format!("{:<14} real size {:>7}  stored size {:>7}  at {:#010x}{}\n", name, real, comp, load, if real != comp { "  (compressed, decompressed on extraction)" } else { "" }));
        if let Some(o) = im.off(load) {
            let end = (o + comp as usize).min(d.len());
            fs::create_dir_all(out.join("files"))?;
            if real != comp {
                match ce_decompress(&d[o..end]) {
                    Some(dec) if dec.len() == real as usize => fs::write(out.join("files").join(&name), dec)?,
                    _ => {
                        info.push_str("   (could not decompress, raw data written as .compressed)\n");
                        fs::write(out.join("files").join(format!("{}.compressed", name)), &d[o..end])?
                    }
                }
            } else {
                fs::write(out.join("files").join(&name), &d[o..end])?;
            }
        }
    }
    fs::write(out.join("rom-info.txt"), &info)?;
    println!("{}", info);
    println!("Wrote rom-info.txt, imports.txt, modules\\ and files\\ into {}", out.display());
    Ok(())
}
