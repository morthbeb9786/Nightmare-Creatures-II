// vmu.h: a Dreamcast VMU (memory card) image kept in a file: 256 blocks of 512 bytes, the standard .vmu layout, so the files also
// work with other VMU tools. Block 255 is the root block, 254 the FAT, 253..241 the directory, 0..199 hold file data.
// This file is our own code and contains nothing from any game.
#pragma once
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include <filesystem>
#include <algorithm>

struct VmuFile { char name[13]; uint8_t type, copyprot; uint16_t first, blocks, header; uint8_t date[8]; };

class Vmu {
public:
    uint8_t blk[256][512];
    std::string path;
    bool open(const std::string& p) {
        path = p;
        std::error_code ec; std::filesystem::create_directories(std::filesystem::path(p).parent_path(), ec);
        FILE* f = fopen(p.c_str(), "rb");
        if (f) { size_t n = fread(blk, 1, sizeof blk, f); fclose(f); if (n == sizeof blk && blk[255][0] == 0x55) return true; }
        format(); return save();
    }
    bool save() const { FILE* f = fopen(path.c_str(), "wb"); if (!f) return false; fwrite(blk, 1, sizeof blk, f); fclose(f); return true; }
    void format() {
        memset(blk, 0, sizeof blk);
        uint8_t* r = blk[255]; memset(r, 0x55, 16);
        r[0x30] = 0x20; r[0x31] = 0x25; r[0x32] = 1; r[0x33] = 1;                // creation date, BCD (any valid date will do)
        put16(r + 0x46, 254); put16(r + 0x48, 1); put16(r + 0x4a, 253); put16(r + 0x4c, 13); put16(r + 0x4e, 0); put16(r + 0x50, 200);
        for (int i = 0; i < 256; i++) fat(i, 0xfffc);
        fat(255, 0xfffa); fat(254, 0xfffa);
        for (int b = 253; b > 241; b--) fat(b, (uint16_t)(b - 1));
        fat(241, 0xfffa);
    }
    uint16_t fat(int i) const { return (uint16_t)(blk[254][2 * i] | (blk[254][2 * i + 1] << 8)); }
    void fat(int i, uint16_t v) { blk[254][2 * i] = (uint8_t)v; blk[254][2 * i + 1] = (uint8_t)(v >> 8); }
    int free_blocks() const { int n = 0; for (int i = 0; i < 200; i++) if (fat(i) == 0xfffc) n++; return n; }
    // directory: 13 blocks of 16 entries of 32 bytes, walking the chain from 253
    uint8_t* entry(int idx) { int b = 253 - idx / 16; return blk[b] + 32 * (idx % 16); }
    std::vector<VmuFile> list() {
        std::vector<VmuFile> v;
        for (int i = 0; i < 208; i++) { uint8_t* e = entry(i); if (e[0] == 0) continue; v.push_back(decode(e)); }
        return v;
    }
    bool find(const char* name, VmuFile* out = nullptr, int* idx = nullptr) {
        for (int i = 0; i < 208; i++) { uint8_t* e = entry(i); if (e[0] == 0) continue; VmuFile f = decode(e); if (!strncmp(f.name, name, 12)) { if (out) *out = f; if (idx) *idx = i; return true; } }
        return false;
    }
    // creates a file of `blocks` blocks (not necessarily contiguous); returns the directory index or -1
    int create(const char* name, int blocks, uint8_t type = 0x33, uint16_t header = 1) {
        if (blocks < 1 || blocks > free_blocks()) return -1;
        int slot = -1; for (int i = 0; i < 208; i++) if (entry(i)[0] == 0) { slot = i; break; }
        if (slot < 0) return -1;
        std::vector<int> got; for (int i = 199; i >= 0 && (int)got.size() < blocks; i--) if (fat(i) == 0xfffc) got.push_back(i);   // the real console fills from the top
        for (size_t k = 0; k < got.size(); k++) fat(got[k], k + 1 < got.size() ? (uint16_t)got[k + 1] : 0xfffa);
        uint8_t* e = entry(slot); memset(e, 0, 32);
        e[0] = type; e[1] = 0; put16(e + 2, (uint16_t)got[0]);
        memset(e + 4, ' ', 12); memcpy(e + 4, name, strnlen(name, 12));
        e[16] = 0x20; e[17] = 0x25; e[18] = 1; e[19] = 1; put16(e + 24, (uint16_t)blocks); put16(e + 26, header);
        for (int b : got) memset(blk[b], 0, 512);
        return slot;
    }
    std::vector<int> chain(int first) const { std::vector<int> c; for (int b = first, n = 0; b < 200 && n < 256; n++) { c.push_back(b); uint16_t nx = fat(b); if (nx == 0xfffa || nx == 0xfffc) break; b = nx; } return c; }
    void remove(int idx) { uint8_t* e = entry(idx); for (int b : chain(e[2] | (e[3] << 8))) fat(b, 0xfffc); memset(e, 0, 32); }
    // byte access to a file's data (offset in bytes, following the chain)
    size_t read(int idx, size_t off, void* dst, size_t n) { auto c = chain(entry(idx)[2] | (entry(idx)[3] << 8)); size_t done = 0; while (done < n && (off + done) / 512 < c.size()) { size_t p = off + done; size_t k = std::min<size_t>(512 - p % 512, n - done); memcpy((uint8_t*)dst + done, blk[c[p / 512]] + p % 512, k); done += k; } return done; }
    size_t write(int idx, size_t off, const void* src, size_t n) { auto c = chain(entry(idx)[2] | (entry(idx)[3] << 8)); size_t done = 0; while (done < n && (off + done) / 512 < c.size()) { size_t p = off + done; size_t k = std::min<size_t>(512 - p % 512, n - done); memcpy(blk[c[p / 512]] + p % 512, (const uint8_t*)src + done, k); done += k; } return done; }
private:
    static void put16(uint8_t* p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
    static VmuFile decode(const uint8_t* e) { VmuFile f; memset(&f, 0, sizeof f); f.type = e[0]; f.copyprot = e[1]; f.first = (uint16_t)(e[2] | (e[3] << 8)); memcpy(f.name, e + 4, 12); f.name[12] = 0;
        for (int i = 11; i >= 0 && f.name[i] == ' '; i--) f.name[i] = 0; memcpy(f.date, e + 16, 8); f.blocks = (uint16_t)(e[24] | (e[25] << 8)); f.header = (uint16_t)(e[26] | (e[27] << 8)); return f; }
};
