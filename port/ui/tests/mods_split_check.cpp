// mods_split.cpp on its own (docs/184 stage 3a): the texture pack's hash against ps3recomp's fixed values, and made-up
// mod files split against made-up disc files: a BND3 of a TPF, packed as a DCX or not, and a TPF alone. The stand-in
// must be the mod texture's own smaller levels, the store's DDS the full texture under the stand-in's name, and
// textures no bigger than the disc's, cube maps and unknown formats left as they are. And a start as des_vram.cpp
// makes it: two mods change different entries of one equipment piece, the merge gives the merged piece, and the split
// then splits the merged piece's big texture, ahead of it in PS3_VFS_MODS, without splitting the mods' copies again.
//
// Runs in a made-up folder under the system's temporary folder, removed at the end. Prints one line a case and
// "mods_split_check: N passed, M failed"; exit 1 on a failure. The same on every platform (CI runs it on Windows and
// Linux, host.yml). Built on demand: cmake --build <build> --target mods_split_check.
#include "mods.hpp"
#include "mods_split.hpp"
#include "report.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <system_error>
#include <vector>

#include <stb_image.h>

#ifdef _WIN32
#include <process.h>
#define getpid _getpid
#else
#include <unistd.h>
#endif

namespace fs = std::filesystem;
using Bytes = std::vector<std::uint8_t>;

// The process's environment, for the case that runs a start.
static void set_env(const char* name, const char* value) {
#ifdef _WIN32
    _putenv_s(name, value);
#else
    if (*value) setenv(name, value, 1);
    else unsetenv(name);
#endif
}

// boot_main.cpp's and report.cpp's, for mods_split.cpp, mods_merge.cpp and mods.cpp. The runtime's PS3_VFS_MODS (which
// the next step of a start reads, as in the game) and RSX_TEXTURE_PACK: what the starts gave it.
static std::string g_vfsMods, g_pack;
extern "C" void ps3_setenv(const char* name, const char* value) {
    if (std::strcmp(name, "PS3_VFS_MODS") == 0) {
        g_vfsMods = value ? value : "";
        set_env(name, g_vfsMods.c_str());
    } else if (std::strcmp(name, "RSX_TEXTURE_PACK") == 0) {
        g_pack = value ? value : "";
    }
}
// des_ui.h's hooks, as des_vram.cpp calls them.
extern "C" void des_ui_mods_merge(void);
extern "C" void des_ui_mods_split(void);
namespace ui::report {
const std::filesystem::path& data_dir() {
    static const std::filesystem::path none;
    return none;
}
}  // namespace ui::report

namespace {

int g_passed = 0, g_failed = 0;

void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    (ok ? g_passed : g_failed)++;
}

void add32(Bytes& b, std::uint32_t v) {
    for (int s = 24; s >= 0; s -= 8) b.push_back(std::uint8_t(v >> s));
}
std::uint32_t be32(const Bytes& b, std::size_t at) {
    return std::uint32_t(b[at]) << 24 | std::uint32_t(b[at + 1]) << 16 | std::uint32_t(b[at + 2]) << 8 | b[at + 3];
}

struct Tex {
    std::string name;
    std::uint8_t fmt, cube, mips;
    std::uint32_t w, h;
    Bytes data;
};

// A whole chain of made-up bytes: each level's bytes are its level number, then a running count.
Bytes chain(std::uint32_t w, std::uint32_t h, unsigned block, unsigned* levels) {
    Bytes d;
    unsigned l = 0;
    for (;; l++) {
        const std::size_t n = std::size_t((w + 3) / 4) * ((h + 3) / 4) * block;
        for (std::size_t i = 0; i < n; i++) d.push_back(std::uint8_t(l * 40 + i));
        if (w == 1 && h == 1) break;
        w = w > 1 ? w / 2 : 1;
        h = h > 1 ? h / 2 : 1;
    }
    *levels = l + 1;
    return d;
}

Bytes tpf(const std::vector<Tex>& tex) {
    Bytes o = {'T', 'P', 'F', 0};
    std::size_t total = 0, names = 0;
    for (const Tex& t : tex) {
        total += t.data.size();
        names += t.name.size() + 1;
    }
    add32(o, std::uint32_t(total));
    add32(o, std::uint32_t(tex.size()));
    add32(o, 0x00020300);
    std::size_t at = (0x10 + tex.size() * 0x20 + names + 0x7F) & ~std::size_t(0x7F), noff = 0x10 + tex.size() * 0x20;
    std::vector<std::size_t> where;
    for (const Tex& t : tex) {
        at = (at + 0x7F) & ~std::size_t(0x7F);
        where.push_back(at);
        add32(o, std::uint32_t(at));
        add32(o, std::uint32_t(t.data.size()));
        add32(o, std::uint32_t(t.fmt) << 24 | std::uint32_t(t.cube) << 16 | std::uint32_t(t.mips) << 8);
        add32(o, t.w << 16 | t.h);
        add32(o, 0);
        add32(o, 0);
        add32(o, std::uint32_t(noff));
        add32(o, 0);
        noff += t.name.size() + 1;
        at += t.data.size();
    }
    for (const Tex& t : tex) {
        o.insert(o.end(), t.name.begin(), t.name.end());
        o.push_back(0);
    }
    for (std::size_t i = 0; i < tex.size(); i++) {
        o.resize(where[i], 0);
        o.insert(o.end(), tex[i].data.begin(), tex[i].data.end());
    }
    return o;
}

Bytes bnd(const std::vector<std::pair<std::string, Bytes>>& files) {
    Bytes o = {'B', 'N', 'D', '3', '0', '7', 'D', '7', 'R', '6', 0, 0, 0x2E, 0, 0, 0};
    std::size_t names = 0;
    for (const auto& f : files) names += f.first.size() + 1;
    const std::size_t hend = (0x20 + files.size() * 0x18 + names + 0xF) & ~std::size_t(0xF);
    add32(o, std::uint32_t(files.size()));
    add32(o, std::uint32_t(hend));
    add32(o, 0);
    add32(o, 0);
    std::size_t noff = 0x20 + files.size() * 0x18, at = hend;
    std::uint32_t id = 100;
    for (const auto& f : files) {
        for (std::uint32_t v : {0x40u, std::uint32_t(f.second.size()), std::uint32_t(at), id++, std::uint32_t(noff),
                                std::uint32_t(f.second.size())})
            add32(o, v);
        noff += f.first.size() + 1;
        at += f.second.size();
    }
    for (const auto& f : files) {
        o.insert(o.end(), f.first.begin(), f.first.end());
        o.push_back(0);
    }
    o.resize(hend, 0);
    for (const auto& f : files) o.insert(o.end(), f.second.begin(), f.second.end());
    return o;
}

// An EDGE DCX of one stored chunk (what the disc's files are, but not compressed).
Bytes edge(const Bytes& plain) {
    Bytes o = {'D', 'C', 'X', 0};
    for (std::uint32_t v : {0x10000u, 0x18u, 0x24u, 0x24u, 0x50u}) add32(o, v);
    o.insert(o.end(), {'D', 'C', 'S', 0});
    add32(o, std::uint32_t(plain.size()));
    add32(o, std::uint32_t(plain.size()));
    o.insert(o.end(), {'D', 'C', 'P', 0, 'E', 'D', 'G', 'E'});
    for (std::uint32_t v : {0x20u, 0x09000000u, 0x10000u, 0u, 0u, 0x00100100u}) add32(o, v);
    o.insert(o.end(), {'D', 'C', 'A', 0});
    add32(o, 0x3C);   // the data, from "DCA\0": its header and the chunk table
    o.insert(o.end(), {'E', 'g', 'd', 'T'});
    add32(o, 0x00010100);
    add32(o, 0x24);    // the table's offset from "EgdT"
    add32(o, 0x10);    // bytes an entry
    add32(o, 0x10000);
    add32(o, std::uint32_t(plain.size()));
    add32(o, 0x34);
    add32(o, 1);       // chunks
    add32(o, 0);
    // (0x4C + 0x24 = 0x70: the table)
    o.resize(0x70, 0);
    add32(o, 0);
    add32(o, 0);                              // offset from the data
    add32(o, std::uint32_t(plain.size()));    // size
    add32(o, 0);                              // stored
    o.resize(0x44 + 0x3C, 0);
    o.insert(o.end(), plain.begin(), plain.end());
    return o;
}

bool write(const fs::path& p, const Bytes& b) {
    std::error_code ec;
    fs::create_directories(p.parent_path(), ec);
    std::ofstream f(p, std::ios::binary);
    return bool(f.write(reinterpret_cast<const char*>(b.data()), std::streamsize(b.size())));
}
Bytes read(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    return Bytes(std::istreambuf_iterator<char>(f), {});
}

// A DFLT DCX's plain bytes ("" when it isn't one).
Bytes undflt(const Bytes& b) {
    if (b.size() < 0x4C || std::memcmp(b.data(), "DCX\0", 4) || std::memcmp(&b[0x28], "DFLT", 4)) return {};
    Bytes out(be32(b, 0x1C));
    const std::size_t at = 0x44 + be32(b, 0x48);
    const int got = stbi_zlib_decode_buffer(reinterpret_cast<char*>(out.data()), int(out.size()),
                                            reinterpret_cast<const char*>(&b[at]), int(b.size() - at));
    return got == int(out.size()) ? out : Bytes();
}

// The TPF's textures: name -> (w, h, mips, bytes).
struct Got {
    std::uint32_t w, h;
    unsigned mips;
    Bytes data;
};
bool tpf_get(const Bytes& t, const std::string& name, Got& g) {
    if (t.size() < 16 || std::memcmp(t.data(), "TPF\0", 4)) return false;
    for (std::uint32_t i = 0; i < be32(t, 8); i++) {
        const std::size_t e = 0x10 + i * 0x20;
        if (std::strcmp(reinterpret_cast<const char*>(&t[be32(t, e + 24)]), name.c_str())) continue;
        g.w = be32(t, e + 12) >> 16;
        g.h = be32(t, e + 12) & 0xFFFF;
        g.mips = t[e + 10];
        g.data.assign(t.begin() + be32(t, e), t.begin() + be32(t, e) + be32(t, e + 4));
        return true;
    }
    return false;
}
// The BND3's file of this name.
Bytes bnd_get(const Bytes& b, const std::string& name) {
    if (b.size() < 0x20 || std::memcmp(b.data(), "BND3", 4)) return {};
    for (std::uint32_t i = 0; i < be32(b, 0x10); i++) {
        const std::size_t e = 0x20 + i * 0x18;
        if (std::strcmp(reinterpret_cast<const char*>(&b[be32(b, e + 16)]), name.c_str())) continue;
        return Bytes(b.begin() + be32(b, e + 8), b.begin() + be32(b, e + 8) + be32(b, e + 4));
    }
    return {};
}

}  // namespace

int main() {
    using namespace ui::mods_split;
    // The hash: ps3recomp's test_rsx_texture_pack values.
    {
        const char* s = "abcdefghij";
        std::uint8_t b[17];
        for (int i = 0; i < 17; i++) b[i] = std::uint8_t(i);
        check(pack_hash(reinterpret_cast<const std::uint8_t*>(s), 10) == 0x5863c88a89a6cc27ull &&
                  pack_hash(b, 8) == 0x7dbe1314660d4435ull && pack_hash(b, 17) == 0x078b04d295ee8cf4ull,
              "the hash gives ps3recomp's values");
    }

    const fs::path root = fs::temp_directory_path() / ("mods_split_check_" + std::to_string(getpid()));
    std::error_code ec;
    fs::remove_all(root, ec);
    const fs::path store = root / "store";

    // The mod: a 64x32 DXT5 (bigger), a 16x16 DXT1 (the disc's size), a 64x64 cube (bigger, but a cube), a 32x32
    // format 10 (bigger, but not DXT) and a 32x32 DXT1 the disc doesn't have.
    unsigned lv5, lv1, lvc, lvn;
    const Bytes big = chain(64, 32, 16, &lv5), same = chain(16, 16, 8, &lv1), cube = chain(64, 64, 8, &lvc);
    const Bytes newer = chain(32, 32, 8, &lvn);
    const Tex modTex[] = {{"tex_a", 5, 0, std::uint8_t(lv5), 64, 32, big},
                          {"tex_b", 0, 0, std::uint8_t(lv1), 16, 16, same},
                          {"tex_c", 0, 1, std::uint8_t(lvc), 64, 64, cube},
                          {"tex_d", 10, 0, 1, 32, 32, Bytes(32 * 32 * 4, 7)},
                          {"tex_e", 0, 0, std::uint8_t(lvn), 32, 32, newer}};
    unsigned l;
    const Tex discTex[] = {{"tex_a", 5, 0, 3, 16, 16, chain(16, 16, 16, &l)},
                           {"tex_b", 0, 0, 5, 16, 16, chain(16, 16, 8, &l)},
                           {"tex_c", 0, 1, 4, 16, 16, chain(16, 16, 8, &l)},
                           {"tex_d", 10, 0, 1, 16, 16, Bytes(16 * 16 * 4, 3)}};
    const Bytes modTpf = tpf({modTex[0], modTex[1], modTex[2], modTex[3], modTex[4]});
    const Bytes discTpf = tpf({discTex[0], discTex[1], discTex[2], discTex[3]});
    const Bytes flver(100, 0x5A);
    write(root / "mod/parts/x.partsbnd.dcx", edge(bnd({{"x.flver", flver}, {"x.tpf", modTpf}})));
    write(root / "disc/parts/x.partsbnd.dcx", edge(bnd({{"x.flver", flver}, {"x.tpf", discTpf}})));
    write(root / "mod/map/t.tpf", modTpf);
    write(root / "disc/map/t.tpf", discTpf);
    write(root / "mod/parts/y.partsbnd.dcx", edge(bnd({{"y.tpf", tpf({modTex[1]})}})));
    write(root / "disc/parts/y.partsbnd.dcx", edge(bnd({{"y.tpf", tpf({discTex[1]})}})));

    // A BND3 in a DCX
    Bytes out;
    std::vector<std::string> names;
    const bool split = split_file(root / "mod/parts/x.partsbnd.dcx", root / "disc/parts/x.partsbnd.dcx", store, out,
                                  names);
    check(split, "a parts file with a bigger texture is split");
    const Bytes plain = undflt(out);
    check(!plain.empty(), "its stand-in file is a DFLT DCX");
    check(bnd_get(plain, "x.flver") == flver, "the archive's other files are as they were");
    Got a{}, b{}, c{}, d{}, e{};
    const Bytes t = bnd_get(plain, "x.tpf");
    check(tpf_get(t, "tex_a", a) && a.w == 16 && a.h == 8 && a.mips == lv5 - 2,
          "the bigger texture is the disc's size (64x32 to 16x8, two levels fewer)");
    const std::size_t drop = 16 * 8 * 16 + 8 * 4 * 16;   // (64x32 and 32x16, in 4x4 blocks of 16 bytes)
    check(a.data == Bytes(big.begin() + std::ptrdiff_t(drop), big.end()), "its bytes are the mod's own smaller levels");
    check(tpf_get(t, "tex_b", b) && b.w == 16 && b.data == same, "a texture of the disc's size is left as it is");
    check(tpf_get(t, "tex_c", c) && c.w == 64 && c.data == cube, "a cube map is left as it is");
    check(tpf_get(t, "tex_d", d) && d.w == 32, "a texture that isn't DXT is left as it is");
    check(tpf_get(t, "tex_e", e) && e.w == 32 && e.data == newer, "a texture the disc's file doesn't have is left");

    char name[96];
    std::snprintf(name, sizeof name, "16x8_88_%016llx.dds",
                  static_cast<unsigned long long>(pack_hash(a.data.data(), 4 * 2 * 16)));
    check(names.size() == 1 && names[0] == name, "the store's file is named after the stand-in's level 0");
    const Bytes dds = read(store / name);
    check(dds.size() == 128 + big.size() && std::memcmp(dds.data(), "DDS ", 4) == 0 &&
              std::memcmp(&dds[84], "DXT5", 4) == 0 && dds[12] == 32 && dds[16] == 64 && dds[28] == lv5 &&
              Bytes(dds.begin() + 128, dds.end()) == big,
          "the store's DDS is the mod's full texture (64x32 DXT5, every level)");

    // The archive written again as the game's are: each entry at a 16-byte boundary (x.flver is 100 bytes long, so
    // x.tpf after it would not be).
    {
        auto be = [&](std::size_t at) {
            return (std::uint32_t(plain[at]) << 24) | (std::uint32_t(plain[at + 1]) << 16) |
                   (std::uint32_t(plain[at + 2]) << 8) | plain[at + 3];
        };
        bool aligned = plain.size() >= 0x20 && be(0x10) == 2;
        for (std::uint32_t i = 0; aligned && i < 2; i++) aligned = be(0x20 + i * 0x18 + 8) % 16 == 0;
        check(aligned, "the stand-in archive's entries start at 16-byte boundaries");
    }

    // A store file that is there already is written again (a mod that changed only its texture's top level keeps
    // the stand-in, so the name).
    {
        write(store / name, Bytes(16, 0xEE));
        Bytes again;
        std::vector<std::string> n2;
        check(split_file(root / "mod/parts/x.partsbnd.dcx", root / "disc/parts/x.partsbnd.dcx", store, again, n2) &&
                  read(store / name) == dds,
              "a store file that is there already is written again");
    }

    // A mod file that can't be read: not split, nothing written.
    {
        Bytes none;
        std::vector<std::string> n3;
        check(!split_file(root / "mod/parts/gone.partsbnd.dcx", root / "disc/parts/x.partsbnd.dcx", store, none, n3) &&
                  none.empty(),
              "a mod file that can't be read is not split");
    }

    // A TPF alone, not a DCX
    out.clear();
    check(split_file(root / "mod/map/t.tpf", root / "disc/map/t.tpf", store, out, names) && tpf_get(out, "tex_a", a) &&
              a.w == 16 && a.h == 8,
          "a TPF alone is split, and stays a TPF");

    // Nothing bigger
    out.clear();
    check(!split_file(root / "mod/parts/y.partsbnd.dcx", root / "disc/parts/y.partsbnd.dcx", store, out, names),
          "a file with nothing bigger than the disc's is not split");

    // A start: the merge, then the split, as des_vram.cpp runs them. The disc's equipment piece has two TPF entries;
    // mod A's copy has a bigger texture in one, mod B's a changed texture (the disc's size) in the other.
    {
        const fs::path t = root / "start", game = t / "game", usr = game / "PS3_GAME" / "USRDIR";
        const fs::path splitDir = t / "split", mergeDir = t / "merged";
        const char* rel = "parts/x.partsbnd.dcx";
        Bytes discB = chain(16, 16, 8, &l), modB = discB;
        modB[3] ^= 0x55;
        const Tex tA = {"tex_a", 5, 0, std::uint8_t(lv5), 64, 32, big}, tB = {"tex_b", 0, 0, 5, 16, 16, modB};
        const Bytes discA = tpf({discTex[0]}), discBt = tpf({discTex[1]});
        auto piece = [&](const Bytes& a, const Bytes& b) {
            return edge(bnd({{"x.flver", flver}, {"a.tpf", a}, {"b.tpf", b}}));
        };
        write(usr / rel, piece(discA, discBt));
        write(t / "A" / rel, piece(tpf({tA}), discBt));
        write(t / "B" / rel, piece(discA, tpf({tB})));
        auto start = [&]() {
            set_env("PS3_VFS_ROOT", ui::mods::utf8(game).c_str());
            set_env("PS3_VFS_MODS", (ui::mods::utf8(t / "A") + "|" + ui::mods::utf8(t / "B")).c_str());
            set_env("DES_MODS_MERGE_DIR", ui::mods::utf8(mergeDir).c_str());
            set_env("DES_MODS_SPLIT_DIR", ui::mods::utf8(splitDir).c_str());
            g_vfsMods.clear();
            g_pack.clear();
            ui::mods::apply(ui::report::data_dir());
            des_ui_mods_merge();
            des_ui_mods_split();
        };
        auto same_place = [](const std::string& a, const fs::path& b) {
            std::error_code e;
            return !a.empty() && fs::equivalent(fs::path(a), b, e);
        };
        auto listed = [&]() {   // the lines of the split's list.txt that name the piece, and the first one
            std::ifstream f(splitDir / "list.txt", std::ios::binary);
            std::string line, first;
            std::size_t n = 0;
            while (std::getline(f, line))
                if (line.find("x.partsbnd.dcx") != std::string::npos && n++ == 0) first = line;
            return std::make_pair(n, first);
        };
        for (int round = 0; round < 2; round++) {   // (the second start reads list.txt)
            start();
            std::vector<std::string> parts;
            for (std::size_t at = 0, e; at <= g_vfsMods.size(); at = e + 1) {
                e = g_vfsMods.find('|', at);
                if (e == std::string::npos) e = g_vfsMods.size();
                parts.push_back(g_vfsMods.substr(at, e - at));
            }
            check(parts.size() == 4 && same_place(parts[0], splitDir / "files") &&
                      same_place(parts[1], mergeDir / "files"),
                  "a start: the split's folder first in PS3_VFS_MODS, then the merged files', then the mods");
            const Bytes got = undflt(read(splitDir / "files" / rel));
            Got ga{}, gb{};
            check(!got.empty() && tpf_get(bnd_get(got, "a.tpf"), "tex_a", ga) && ga.w == 16 && ga.h == 8,
                  "a start: the merged piece's bigger texture (mod A's) is a stand-in at the disc's size");
            check(!got.empty() && tpf_get(bnd_get(got, "b.tpf"), "tex_b", gb) && gb.data == modB,
                  "a start: the stand-in piece still has mod B's change (the merge's result is kept)");
            std::size_t stored = 0;
            for (const auto& f : fs::directory_iterator(splitDir / "store", ec)) stored += f.path().extension() == ".dds";
            check(stored == 1 && same_place(g_pack, splitDir / "store"),
                  "a start: the full texture is in the store, which is the texture pack");
            const auto [n, line] = listed();
            check(n == 1 && line.find("merged") != std::string::npos,
                  "a start: the piece is read once, from the merged folder, not again from mod A's copy");
        }
    }

    fs::remove_all(root, ec);
    std::printf("mods_split_check: %d passed, %d failed\n", g_passed, g_failed);
    return g_failed ? 1 : 0;
}
