/*
 * des_light_table.cpp: the table "Light shadows" (RSX_LIGHT_SHADOWS, docs/194 item 16) reads, from the game's own
 * shader archive.
 *
 * The renderer finds a point light's place and strength in a lit fragment program through the program's inline
 * constants, which the archive lists: each .fpo entry starts with a 0x20-byte header (be32 magic 0xFF0F0F11, be32
 * the Cg binary's offset in the entry, be32 >> 16 the number of pairs) and then pairs of be32: the engine
 * constant's id and the byte offset of its inline constant in the program's microcode. A program with point
 * lights has two pairs of id 0x70+n and two of id 0x74+n for each of its lights n = 0..N-1 (N up to 4). One row
 * per such program goes to the renderer (rsxc_light_row_make, rsxc_light_table_set), once, at every start; it is
 * one file read of the game folder's ds_flver.shaderbnd (a mod's copy is not read). A missing or malformed archive gives
 * none, and the knob then does nothing.
 */
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

extern "C" const char* ppu_vfs_root;

extern "C" {
typedef struct rsxc_light_row { uint32_t hash; uint8_t n; uint8_t k[4][4]; } rsxc_light_row;
int rsxc_light_row_make(const uint8_t* ucode, uint32_t usz, int n, const uint32_t (*offs)[4], rsxc_light_row* out);
void rsxc_light_table_set(const rsxc_light_row* rows, uint32_t n);
}

namespace {

#ifdef _WIN32
constexpr char kSep = '\\';
#else
constexpr char kSep = '/';
#endif

uint32_t be32(const uint8_t* p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }

bool read_file(const std::string& path, std::vector<uint8_t>& out)
{
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    std::fseek(f, 0, SEEK_END);
    const long n = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    out.resize(n > 0 ? size_t(n) : 0);
    const bool ok = n > 0 && std::fread(out.data(), 1, out.size(), f) == out.size();
    std::fclose(f);
    return ok;
}

/* A Cg binary's fragment microcode (sce_fp_rsx 0x1B5C), as des_pso_predict.cpp's cg_ucode. */
bool cg_fp_ucode(const uint8_t* cg, size_t n, const uint8_t** uc, uint32_t* usz)
{
    if (n < 32) return false;
    const uint32_t profile = be32(cg), total = be32(cg + 8), prog = be32(cg + 20), sz = be32(cg + 24),
                   uoff = be32(cg + 28);
    if (profile != 0x1B5Cu || total > n || uoff > total || sz > total - uoff || uint64_t(prog) + 24 > total || !sz)
        return false;
    *uc = cg + uoff;
    *usz = sz;
    return true;
}

bool ends_with_fpo(const char* name, size_t len)
{
    return len >= 4 && (name[len - 4] == '.') && (name[len - 3] | 0x20) == 'f' && (name[len - 2] | 0x20) == 'p' &&
           (name[len - 1] | 0x20) == 'o';
}

/* One fragment program entry's row; false when it has no point lights, or not the layout this reads. */
bool light_row(const uint8_t* e, size_t size, rsxc_light_row* row)
{
    if (size < 0x20 || be32(e) != 0xFF0F0F11u) return false;
    const uint32_t cg_off = be32(e + 4), pairs = be32(e + 8) >> 16;
    if (cg_off >= size || pairs > (size - 0x20) / 8) return false;
    uint32_t offs[4][4] = {};
    int have[4][2] = {};   /* per light: the pairs of id 0x70+n and of 0x74+n so far */
    int lights = 0;
    for (uint32_t i = 0; i < pairs; i++) {
        const uint32_t id = be32(e + 0x20 + size_t(i) * 8), at = be32(e + 0x24 + size_t(i) * 8);
        if (id < 0x70 || id > 0x77) continue;
        const int n = int(id & 3), hi = int(id >> 2) & 1;   /* 0x70..0x73 -> hi 0, 0x74..0x77 -> hi 1 */
        if (have[n][hi] >= 2) return false;
        offs[n][hi * 2 + have[n][hi]++] = at;
        if (n + 1 > lights) lights = n + 1;
    }
    if (!lights) return false;
    for (int n = 0; n < 4; n++) {
        const bool used = have[n][0] || have[n][1];
        if (n < lights ? (have[n][0] != 2 || have[n][1] != 2) : used) return false;   /* 0..N-1, two and two */
    }
    const uint8_t* uc;
    uint32_t usz;
    if (!cg_fp_ucode(e + cg_off, size - cg_off, &uc, &usz)) return false;
    return rsxc_light_row_make(uc, usz, lights, offs, row) != 0;
}

}  // namespace

/* At every start, before the game draws (ps3_title_prework). */
extern "C" void des_light_table_init(void)
{
    const char* root = ppu_vfs_root;
    if (!root || !root[0]) return;
    const std::string path =
        std::string(root) + kSep + "PS3_GAME" + kSep + "USRDIR" + kSep + "shader" + kSep + "ds_flver.shaderbnd";
    std::vector<uint8_t> b;
    if (!read_file(path, b) || b.size() < 0x20 || std::memcmp(b.data(), "BND3", 4) != 0) {
        std::fprintf(stderr, "[des] light table: no readable ds_flver.shaderbnd; light shadows have no lights\n");
        return;
    }
    std::vector<rsxc_light_row> rows;
    uint32_t programs = 0;
    const uint32_t count = be32(&b[0x10]);
    for (uint32_t i = 0; i < count; i++) {
        const size_t o = 0x20 + size_t(i) * 0x18;
        if (o + 0x18 > b.size()) break;
        const uint32_t size = be32(&b[o + 4]), off = be32(&b[o + 8]), name_off = be32(&b[o + 16]);
        if (off > b.size() || size > b.size() - off || name_off >= b.size()) continue;
        const char* n = reinterpret_cast<const char*>(&b[name_off]);
        if (!ends_with_fpo(n, strnlen(n, b.size() - name_off))) continue;
        programs++;
        rsxc_light_row row;
        std::memset(&row, 0, sizeof row);
        if (light_row(&b[off], size, &row)) rows.push_back(row);
    }
    rsxc_light_table_set(rows.data(), uint32_t(rows.size()));
    std::fprintf(stderr, "[des] light table: %u programs, %zu with point lights\n", programs, rows.size());
}
