// gdi-unpack: reads a Dreamcast GD-ROM dump (.gdi + track .bin files) and writes out its files.
//
//   nmcii-recomp <game.gdi> <output folder> [--list]
//
// It writes IP.BIN (the 16 boot sectors), every file of the disc in its folder tree, and
// disc-info.txt / file-list.txt describing what it found. With --list nothing is written except
// the two text files. It never modifies the disc dump.

use std::collections::HashMap;
use std::fs::{self, File};
use std::io::{Read, Seek, SeekFrom, Write};
use std::path::{Path, PathBuf};

type R<T> = Result<T, Box<dyn std::error::Error>>;

const HD_BASE: u32 = 45000; // where the high-density area (and the game data) starts on a GD-ROM

struct Track {
    num: u32,
    lba: u32,
    kind: u32, // 4 = data, 0 = audio
    secsize: u32,
    path: PathBuf,
    sectors: u32, // 0 when the file is missing
}

struct Disc {
    tracks: Vec<Track>,
    open: HashMap<usize, File>,
}

impl Disc {
    fn load(gdi: &Path) -> R<Disc> {
        let dir = gdi.parent().unwrap_or(Path::new("."));
        let text = fs::read_to_string(gdi)?;
        let mut lines = text.lines().filter(|l| !l.trim().is_empty());
        let count: usize = lines.next().ok_or("empty .gdi file")?.trim().parse()?;
        let mut tracks = Vec::new();
        for line in lines {
            let q1 = line.find('"').ok_or("bad .gdi line (no file name)")?;
            let q2 = line.rfind('"').ok_or("bad .gdi line (no file name)")?;
            let head: Vec<&str> = line[..q1].split_whitespace().collect();
            if head.len() < 4 {
                return Err(format!("bad .gdi line: {}", line).into());
            }
            let name = &line[q1 + 1..q2];
            let path = dir.join(name);
            let secsize: u32 = head[3].parse()?;
            let sectors = match fs::metadata(&path) {
                Ok(m) => (m.len() / secsize as u64) as u32,
                Err(_) => 0,
            };
            tracks.push(Track { num: head[0].parse()?, lba: head[1].parse()?, kind: head[2].parse()?, secsize, path, sectors });
        }
        if tracks.len() != count {
            eprintln!("note: the .gdi says {} tracks, found {} lines", count, tracks.len());
        }
        Ok(Disc { tracks, open: HashMap::new() })
    }

    // Returns the 2048 bytes of user data of one sector, by absolute disc address.
    fn sector(&mut self, lba: u32) -> R<[u8; 2048]> {
        let mut found = None;
        for (i, t) in self.tracks.iter().enumerate() {
            if t.kind == 4 && lba >= t.lba && lba < t.lba + t.sectors {
                found = Some(i);
            }
        }
        let i = found.ok_or_else(|| format!("sector {} is not inside any data track file (is a track .bin missing?)", lba))?;
        let (tl, ss) = (self.tracks[i].lba, self.tracks[i].secsize);
        if !self.open.contains_key(&i) {
            let f = File::open(&self.tracks[i].path)?;
            self.open.insert(i, f);
        }
        let f = self.open.get_mut(&i).unwrap();
        f.seek(SeekFrom::Start((lba - tl) as u64 * ss as u64))?;
        let mut raw = vec![0u8; ss as usize];
        f.read_exact(&mut raw)?;
        let start = match ss {
            2048 => 0,
            2352 => {
                if raw[15] == 2 { 24 } else { 16 } // mode 1 has 16 header bytes, mode 2 has 24
            }
            _ => return Err(format!("unsupported sector size {}", ss).into()),
        };
        let mut out = [0u8; 2048];
        out.copy_from_slice(&raw[start..start + 2048]);
        Ok(out)
    }

    fn read_extent(&mut self, lba: u32, size: u32) -> R<Vec<u8>> {
        let n = (size + 2047) / 2048;
        let mut v = Vec::with_capacity((n * 2048) as usize);
        for s in 0..n {
            v.extend_from_slice(&self.sector(lba + s)?);
        }
        v.truncate(size as usize);
        Ok(v)
    }
}

fn u32le(b: &[u8], o: usize) -> u32 {
    u32::from_le_bytes([b[o], b[o + 1], b[o + 2], b[o + 3]])
}

struct Entry {
    path: String,
    lba: u32,
    size: u32,
}

fn clean(name: &[u8]) -> String {
    let mut s: String = name.iter().map(|&c| c as char).collect();
    if let Some(p) = s.find(';') {
        s.truncate(p);
    }
    if s.ends_with('.') {
        s.pop();
    }
    s.chars().map(|c| if c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|' { '_' } else { c }).collect()
}

fn walk(disc: &mut Disc, base: u32, lba: u32, size: u32, prefix: &str, out: &mut Vec<Entry>, depth: u32) -> R<()> {
    if depth > 24 {
        return Err("folders nested too deeply (loop?)".into());
    }
    let data = disc.read_extent(lba + base, size)?;
    let mut p = 0usize;
    while p < data.len() {
        let len = data[p] as usize;
        if len == 0 {
            p = (p / 2048 + 1) * 2048; // records never cross a sector boundary
            continue;
        }
        if p + len > data.len() || len < 34 {
            break;
        }
        let rec = &data[p..p + len];
        let nlen = rec[32] as usize;
        let name = &rec[33..33 + nlen.min(len - 33)];
        let ext = u32le(rec, 2);
        let sz = u32le(rec, 10);
        let is_dir = rec[25] & 2 != 0;
        p += len;
        if name == [0u8] || name == [1u8] {
            continue;
        }
        let nm = clean(name);
        if nm.is_empty() || nm == "." || nm == ".." {
            continue;
        }
        let full = if prefix.is_empty() { nm.clone() } else { format!("{}/{}", prefix, nm) };
        if is_dir {
            walk(disc, base, ext, sz, &full, out, depth + 1)?;
        } else {
            out.push(Entry { path: full, lba: ext + base, size: sz });
        }
    }
    Ok(())
}

fn main() {
    if let Err(e) = run() {
        eprintln!("\nERROR: {}", e);
        std::process::exit(1);
    }
}

fn run() -> R<()> {
    let args: Vec<String> = std::env::args().skip(1).collect();
    let list_only = args.iter().any(|a| a == "--list");
    let pos: Vec<&String> = args.iter().filter(|a| !a.starts_with("--")).collect();
    if pos.len() < 2 {
        return Err("usage: nmcii-recomp <game.gdi> <output folder> [--list]".into());
    }
    let gdi = Path::new(pos[0].as_str());
    let outdir = Path::new(pos[1].as_str());
    fs::create_dir_all(outdir)?;

    let mut disc = Disc::load(gdi)?;
    let mut info = String::new();
    info.push_str(&format!("disc: {}\n", gdi.display()));
    for t in &disc.tracks {
        info.push_str(&format!(
            "track {:>2}  start {:>7}  {}  sector {}  {} sectors{}  {}\n",
            t.num, t.lba, if t.kind == 4 { "data " } else { "audio" }, t.secsize, t.sectors,
            if t.sectors == 0 { "  (FILE MISSING)" } else { "" },
            t.path.file_name().map(|s| s.to_string_lossy().to_string()).unwrap_or_default()
        ));
    }

    // boot sectors
    let mut ip = Vec::new();
    for s in 0..16 {
        ip.extend_from_slice(&disc.sector(HD_BASE + s)?);
    }
    info.push_str(&format!("\nIP.BIN first bytes: {:?}\n", String::from_utf8_lossy(&ip[0..16])));
    info.push_str(&format!("IP.BIN title: {:?}\n", String::from_utf8_lossy(&ip[0x80..0x100]).trim()));
    info.push_str(&format!("IP.BIN boot file: {:?}\n", String::from_utf8_lossy(&ip[0x60..0x70]).trim()));
    if !list_only {
        fs::write(outdir.join("IP.BIN"), &ip)?;
    }

    // ISO 9660 primary volume descriptor
    let pvd = disc.sector(HD_BASE + 16)?;
    if &pvd[1..6] != b"CD001" {
        return Err(format!("no ISO 9660 volume at sector {} (first bytes {:02x?})", HD_BASE + 16, &pvd[0..8]).into());
    }
    let vol_sectors = u32le(&pvd, 80);
    let vol_name = String::from_utf8_lossy(&pvd[40..72]).trim().to_string();
    let root_ext = u32le(&pvd, 156 + 2);
    let root_size = u32le(&pvd, 156 + 10);
    // some dumps store absolute sector numbers in the folder records, some relative to the data area
    let base = if root_ext >= HD_BASE { 0 } else { HD_BASE };
    info.push_str(&format!(
        "\nvolume: {:?}, {} sectors, root folder at {} ({} sector numbers)\n",
        vol_name, vol_sectors, root_ext, if base == 0 { "absolute" } else { "relative" }
    ));

    let mut files = Vec::new();
    walk(&mut disc, base, root_ext, root_size, "", &mut files, 0)?;
    files.sort_by(|a, b| a.path.to_lowercase().cmp(&b.path.to_lowercase()));
    let total: u64 = files.iter().map(|f| f.size as u64).sum();
    info.push_str(&format!("{} files, {} bytes in total\n", files.len(), total));

    let mut flist = String::from("sector\tbytes\tpath\n");
    for f in &files {
        flist.push_str(&format!("{}\t{}\t{}\n", f.lba, f.size, f.path));
    }
    fs::write(outdir.join("file-list.txt"), &flist)?;
    fs::write(outdir.join("disc-info.txt"), &info)?;
    println!("{}", info);

    if list_only {
        println!("(--list: nothing extracted. See file-list.txt)");
        return Ok(());
    }

    let mut done = 0u32;
    let mut failed = 0u32;
    for f in &files {
        let dest = outdir.join(&f.path);
        if let Some(d) = dest.parent() {
            fs::create_dir_all(d)?;
        }
        if let Ok(m) = fs::metadata(&dest) {
            if m.len() == f.size as u64 {
                done += 1;
                continue; // already extracted
            }
        }
        match extract(&mut disc, f, &dest) {
            Ok(()) => {
                done += 1;
                println!("  {:>10}  {}", f.size, f.path);
            }
            Err(e) => {
                failed += 1;
                eprintln!("  FAILED {}: {}", f.path, e);
                let _ = fs::remove_file(&dest);
            }
        }
    }
    println!("\nExtracted {} of {} files ({} failed) into {}", done, files.len(), failed, outdir.display());
    if failed > 0 {
        return Err("some files could not be read".into());
    }
    Ok(())
}

fn extract(disc: &mut Disc, f: &Entry, dest: &Path) -> R<()> {
    let mut out = File::create(dest)?;
    let mut left = f.size as u64;
    let mut lba = f.lba;
    while left > 0 {
        let s = disc.sector(lba)?;
        let n = left.min(2048) as usize;
        out.write_all(&s[..n])?;
        left -= n as u64;
        lba += 1;
    }
    Ok(())
}
