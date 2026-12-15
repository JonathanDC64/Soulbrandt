// The game's own files when PS3_VFS_ROOT names a game pack (docs/203 s12): on the phone the app points it at game-1.pack,
// and a path below it ("<pack>/PS3_GAME/USRDIR/...") is no real file, so the runtime reads it from the pack
// (ps3recomp include/ps3emu/vfs_pack.h). Every place of the port that reads the game's files itself asks owns() first:
//
//   if (gamevfs::owns(path)) { the pack's way (is_file, read_all, list, open) } else { the code as it was }
//
// owns() is false everywhere but Android (there is no pack elsewhere), and then nothing else here is reached; those
// builds do not even name the runtime's calls, so a program that links only this file's users (the checks in
// ui/tests) needs nothing from the runtime.
#pragma once

#include <cstdint>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

#if defined(__ANDROID__)
#include <cstdlib>
#include <sys/stat.h>
extern "C" {
int ps3_vfs_pack_active(void);
int ps3_vfs_pack_owns(const char* path);
FILE* ps3_vfs_fopen(const char* path, const char* mode);
int ps3_vfs_stat(const char* path, struct stat* st);
int ps3_vfs_fstat(FILE* f, struct stat* st);
typedef struct ps3_vfs_dir ps3_vfs_dir;
ps3_vfs_dir* ps3_vfs_opendir(const char* path);
const char* ps3_vfs_readdir(ps3_vfs_dir* d, int* is_dir);
void ps3_vfs_closedir(ps3_vfs_dir* d);
void* ps3_vfs_read_all(const char* path, size_t* size);
}
#endif

namespace gamevfs {

struct Entry {
    std::string name;
    bool dir = false;
};

#if defined(__ANDROID__)

inline bool owns(const char* path) { return path && *path && ps3_vfs_pack_owns(path) != 0; }

/// A regular file of the pack: its size (and its date, Unix seconds, when asked).
inline bool is_file(const char* path, uint64_t* size = nullptr, int64_t* mtime = nullptr)
{
    struct stat st;
    if (ps3_vfs_stat(path, &st) != 0 || !S_ISREG(st.st_mode)) return false;
    if (size) *size = uint64_t(st.st_size);
    if (mtime) *mtime = int64_t(st.st_mtime);
    return true;
}

inline bool is_dir(const char* path)
{
    struct stat st;
    return ps3_vfs_stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

/// The whole file, or false when it is not there.
inline bool read_all(const char* path, std::string& out)
{
    size_t n = 0;
    void* p = ps3_vfs_read_all(path, &n);
    if (!p) return false;
    out.assign(static_cast<const char*>(p), n);
    std::free(p);
    return true;
}

/// The files and folders directly in a folder of the pack (in the pack's order); false when it is not one.
inline bool list(const char* path, std::vector<Entry>& out)
{
    ps3_vfs_dir* d = ps3_vfs_opendir(path);
    if (!d) return false;
    int is_dir = 0;
    while (const char* name = ps3_vfs_readdir(d, &is_dir)) out.push_back({name, is_dir != 0});
    ps3_vfs_closedir(d);
    return true;
}

/// A real FILE* (fread, fseek, ftell, fclose as ever) on a file of the pack.
inline FILE* open(const char* path, const char* mode = "rb") { return ps3_vfs_fopen(path, mode); }

#else

inline bool owns(const char*) { return false; }
inline bool is_file(const char*, uint64_t* = nullptr, int64_t* = nullptr) { return false; }
inline bool is_dir(const char*) { return false; }
inline bool read_all(const char*, std::string&) { return false; }
inline bool list(const char*, std::vector<Entry>&) { return false; }
inline FILE* open(const char*, const char* = "rb") { return nullptr; }

#endif

inline bool owns(const std::string& path) { return owns(path.c_str()); }
inline bool is_file(const std::string& p, uint64_t* s = nullptr, int64_t* m = nullptr) { return is_file(p.c_str(), s, m); }
inline bool is_dir(const std::string& p) { return is_dir(p.c_str()); }
inline bool read_all(const std::string& p, std::string& out) { return read_all(p.c_str(), out); }
inline bool list(const std::string& p, std::vector<Entry>& out) { return list(p.c_str(), out); }
inline FILE* open(const std::string& p, const char* mode = "rb") { return open(p.c_str(), mode); }

}  // namespace gamevfs
