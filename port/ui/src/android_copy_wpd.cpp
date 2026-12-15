// Written for Demon's Souls (android_copy.hpp): the phone as Windows sees it, through Windows Portable Devices (built
// into Windows, nothing to install). The storage is picked by its type (the phone's own, FIXED_RAM, not the SD card,
// which Windows lists first), else by its description. Measured on a handheld (docs/203 section 9): about 20 ms a file,
// 43 MB/s for a big one. WPD needs a file's size before it writes it. Windows only.
#ifdef _WIN32
#include "android_copy.hpp"

#include "path_utf8.hpp"

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <PortableDeviceApi.h>
#include <PortableDevice.h>
#include <wrl/client.h>

#include <algorithm>
#include <map>

namespace ui::android_copy {

namespace fs = std::filesystem;
using Microsoft::WRL::ComPtr;

namespace {

std::wstring wide(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
    std::wstring w(size_t(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), w.data(), n);
    return w;
}

std::string narrow(const std::wstring& w) {
    return utf8_from_utf16(w.data(), w.size());
}

std::string take(PWSTR s) {  // (and frees it)
    if (!s) return {};
    std::string out = narrow(s);
    CoTaskMemFree(s);
    return out;
}

bool open_device(const std::wstring& id, ComPtr<IPortableDevice>& dev) {
    ComPtr<IPortableDeviceValues> info;
    if (FAILED(CoCreateInstance(CLSID_PortableDeviceValues, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&info))))
        return false;
    info->SetStringValue(WPD_CLIENT_NAME, L"DemonsSoulsRecomp");  // (the technical name: the driver's, not shown)
    info->SetUnsignedIntegerValue(WPD_CLIENT_MAJOR_VERSION, 1);
    info->SetUnsignedIntegerValue(WPD_CLIENT_MINOR_VERSION, 0);
    info->SetUnsignedIntegerValue(WPD_CLIENT_REVISION, 0);
    info->SetUnsignedIntegerValue(WPD_CLIENT_SECURITY_QUALITY_OF_SERVICE, SECURITY_IMPERSONATION);
    info->SetUnsignedIntegerValue(WPD_CLIENT_DESIRED_ACCESS, GENERIC_READ | GENERIC_WRITE);
    if (FAILED(CoCreateInstance(CLSID_PortableDeviceFTM, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dev))))
        return false;
    return SUCCEEDED(dev->Open(id.c_str(), info.Get()));
}

// One of the phone's storages: the ones to choose among.
struct Storage {
    std::wstring id;
    ULONG type = WPD_STORAGE_TYPE_UNDEFINED;
    std::string description;
    ULONGLONG capacity = 0;
};

std::vector<Storage> storages_of(IPortableDevice* dev) {
    std::vector<Storage> out;
    ComPtr<IPortableDeviceContent> content;
    ComPtr<IPortableDeviceProperties> props;
    ComPtr<IEnumPortableDeviceObjectIDs> en;
    if (FAILED(dev->Content(&content)) || FAILED(content->Properties(&props)) ||
        FAILED(content->EnumObjects(0, WPD_DEVICE_OBJECT_ID, nullptr, &en)))
        return out;
    for (;;) {
        PWSTR ids[8] = {};
        DWORD got = 0;
        const HRESULT hr = en->Next(8, ids, &got);
        for (DWORD i = 0; i < got; ++i) {
            ComPtr<IPortableDeviceValues> v;
            if (SUCCEEDED(props->GetValues(ids[i], nullptr, &v)) && v) {
                Storage s;
                s.id = ids[i];
                v->GetUnsignedIntegerValue(WPD_STORAGE_TYPE, &s.type);
                v->GetUnsignedLargeIntegerValue(WPD_STORAGE_CAPACITY, &s.capacity);
                PWSTR d = nullptr;
                if (SUCCEEDED(v->GetStringValue(WPD_STORAGE_DESCRIPTION, &d))) s.description = take(d);
                if (s.description.empty() && SUCCEEDED(v->GetStringValue(WPD_OBJECT_NAME, &d))) s.description = take(d);
                out.push_back(std::move(s));
            }
            CoTaskMemFree(ids[i]);
        }
        if (hr != S_OK || !got) break;
    }
    return out;
}

// The phone's own storage: of the internal type; else one called internal; else the first with a size.
const Storage* internal_storage(const std::vector<Storage>& all) {
    for (const Storage& s : all)
        if (s.type == WPD_STORAGE_TYPE_FIXED_RAM) return &s;
    for (const Storage& s : all) {
        std::string d = s.description;
        for (char& c : d) c = char(std::tolower(static_cast<unsigned char>(c)));
        if (d.find("internal") != std::string::npos) return &s;
    }
    for (const Storage& s : all)
        if (s.capacity > 0 && s.type != WPD_STORAGE_TYPE_REMOVABLE_RAM && s.type != WPD_STORAGE_TYPE_REMOVABLE_ROM)
            return &s;
    return nullptr;
}

class WpdTarget : public Target {
public:
    ~WpdTarget() override {
        if (mDev) mDev->Close();
    }
    bool init(ComPtr<IPortableDevice> dev, std::wstring storage) {
        mDev = std::move(dev);
        mStorage = std::move(storage);
        if (FAILED(mDev->Content(&mContent)) || FAILED(mContent->Properties(&mProps)) ||
            FAILED(mContent->Transfer(&mRes)))
            return false;
        if (FAILED(CoCreateInstance(CLSID_PortableDeviceKeyCollection, nullptr, CLSCTX_INPROC_SERVER,
                                    IID_PPV_ARGS(&mKeys))))
            return false;
        mKeys->Add(WPD_OBJECT_ORIGINAL_FILE_NAME);
        mKeys->Add(WPD_OBJECT_NAME);
        mKeys->Add(WPD_OBJECT_SIZE);
        mKeys->Add(WPD_OBJECT_CONTENT_TYPE);
        return true;
    }

    uint64_t free_bytes() override {
        ComPtr<IPortableDeviceValues> v;
        if (FAILED(mProps->GetValues(mStorage.c_str(), nullptr, &v)) || !v) return kUnknown;
        ULONGLONG free = 0;
        if (FAILED(v->GetUnsignedLargeIntegerValue(WPD_STORAGE_FREE_SPACE_IN_BYTES, &free))) return kUnknown;
        return uint64_t(free);
    }

    bool list(const std::string& dir, std::vector<Entry>& out) override {
        std::wstring id;
        out.clear();
        if (!resolve(dir, id)) return false;
        std::vector<Obj> kids;
        if (!children(id, kids)) return false;
        for (Obj& k : kids) {
            if (k.entry.folder) mFolders[join(dir, k.entry.name)] = k.id;
            out.push_back(std::move(k.entry));
        }
        return true;
    }

    bool make_folder(const std::string& dir) override {
        std::wstring id;
        if (resolve(dir, id)) return true;
        const auto [parent, leaf] = split(dir);
        std::wstring parentId;
        if (!resolve(parent, parentId)) return false;
        ComPtr<IPortableDeviceValues> v;
        if (FAILED(CoCreateInstance(CLSID_PortableDeviceValues, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&v))))
            return false;
        const std::wstring name = wide(leaf);
        v->SetStringValue(WPD_OBJECT_PARENT_ID, parentId.c_str());
        v->SetStringValue(WPD_OBJECT_NAME, name.c_str());
        v->SetStringValue(WPD_OBJECT_ORIGINAL_FILE_NAME, name.c_str());
        v->SetGuidValue(WPD_OBJECT_CONTENT_TYPE, WPD_CONTENT_TYPE_FOLDER);
        PWSTR made = nullptr;
        if (FAILED(mContent->CreateObjectWithPropertiesOnly(v.Get(), &made))) return false;
        mFolders[dir] = made;
        CoTaskMemFree(made);
        return true;
    }

    bool remove_file(const std::string& path) override {
        Obj o;
        if (!find(path, o) || o.entry.folder) return false;
        return remove_id(o.id);
    }

    bool put(const std::string& path, const fs::path& src, uint64_t size,
             const std::function<bool(uint64_t)>& step) override {
        const auto [parent, leaf] = split(path);
        std::wstring parentId;
        if (!resolve(parent, parentId)) return false;
        HANDLE file = CreateFileW(src.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                  FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
        if (file == INVALID_HANDLE_VALUE) return false;
        struct Closer {
            HANDLE h;
            ~Closer() { CloseHandle(h); }
        } closer{file};

        ComPtr<IPortableDeviceValues> v;
        if (FAILED(CoCreateInstance(CLSID_PortableDeviceValues, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&v))))
            return false;
        const std::wstring name = wide(leaf);
        v->SetStringValue(WPD_OBJECT_PARENT_ID, parentId.c_str());
        v->SetUnsignedLargeIntegerValue(WPD_OBJECT_SIZE, size);
        v->SetStringValue(WPD_OBJECT_NAME, name.c_str());
        v->SetStringValue(WPD_OBJECT_ORIGINAL_FILE_NAME, name.c_str());
        v->SetGuidValue(WPD_OBJECT_CONTENT_TYPE, WPD_CONTENT_TYPE_GENERIC_FILE);
        v->SetGuidValue(WPD_OBJECT_FORMAT, WPD_OBJECT_FORMAT_UNSPECIFIED);
        ComPtr<IStream> out;
        DWORD optimal = 0;
        if (FAILED(mContent->CreateObjectWithPropertiesAndData(v.Get(), &out, &optimal, nullptr))) return false;
        std::vector<BYTE> buf(std::clamp<DWORD>(optimal, 64u << 10, 4u << 20));
        uint64_t left = size;
        bool ok = true;
        while (left && ok) {
            DWORD want = DWORD(std::min<uint64_t>(left, buf.size())), read = 0;
            if (!ReadFile(file, buf.data(), want, &read, nullptr) || read != want) {
                ok = false;
                break;
            }
            ULONG wrote = 0;
            if (FAILED(out->Write(buf.data(), read, &wrote)) || wrote != read) {
                ok = false;
                break;
            }
            left -= read;
            if (!step(read)) ok = false;
        }
        if (ok) ok = SUCCEEDED(out->Commit(STGC_DEFAULT));
        else out->Revert();
        return ok;
    }

    bool read_head(const std::string& path, Head& head) override {
        Obj o;
        if (!find(path, o) || o.entry.folder) return false;
        ComPtr<IStream> stream;
        DWORD optimal = 0;
        if (FAILED(mRes->GetStream(o.id.c_str(), WPD_RESOURCE_DEFAULT, STGM_READ, &optimal, &stream))) return false;
        ULONG got = 0;
        return SUCCEEDED(stream->Read(head.data(), ULONG(head.size()), &got)) && got == head.size();
    }

private:
    struct Obj {
        std::wstring id;
        Entry entry;
    };

    static std::string join(const std::string& dir, const std::string& name) {
        return dir.empty() ? name : dir + "/" + name;
    }
    static std::pair<std::string, std::string> split(const std::string& path) {
        const size_t slash = path.rfind('/');
        if (slash == std::string::npos) return {"", path};
        return {path.substr(0, slash), path.substr(slash + 1)};
    }

    bool children(const std::wstring& parent, std::vector<Obj>& out) {
        ComPtr<IEnumPortableDeviceObjectIDs> en;
        if (FAILED(mContent->EnumObjects(0, parent.c_str(), nullptr, &en))) return false;
        for (;;) {
            PWSTR ids[32] = {};
            DWORD got = 0;
            const HRESULT hr = en->Next(32, ids, &got);
            for (DWORD i = 0; i < got; ++i) {
                ComPtr<IPortableDeviceValues> v;
                if (SUCCEEDED(mProps->GetValues(ids[i], nullptr, &v)) && v) {
                    Obj o;
                    o.id = ids[i];
                    PWSTR n = nullptr;
                    if (SUCCEEDED(v->GetStringValue(WPD_OBJECT_ORIGINAL_FILE_NAME, &n)) ||
                        SUCCEEDED(v->GetStringValue(WPD_OBJECT_NAME, &n)))
                        o.entry.name = take(n);
                    ULONGLONG size = 0;
                    v->GetUnsignedLargeIntegerValue(WPD_OBJECT_SIZE, &size);
                    o.entry.size = size;
                    GUID type{};
                    v->GetGuidValue(WPD_OBJECT_CONTENT_TYPE, &type);
                    o.entry.folder = type == WPD_CONTENT_TYPE_FOLDER || type == WPD_CONTENT_TYPE_FUNCTIONAL_OBJECT;
                    out.push_back(std::move(o));
                }
                CoTaskMemFree(ids[i]);
            }
            if (hr != S_OK || !got) break;
        }
        return true;
    }

    // The folder's object, from its path (the storage's root: "").
    bool resolve(const std::string& dir, std::wstring& id) {
        if (dir.empty()) {
            id = mStorage;
            return true;
        }
        if (auto it = mFolders.find(dir); it != mFolders.end()) {
            id = it->second;
            return true;
        }
        const auto [parent, leaf] = split(dir);
        std::wstring parentId;
        if (!resolve(parent, parentId)) return false;
        std::vector<Obj> kids;
        if (!children(parentId, kids)) return false;
        for (const Obj& k : kids)
            if (k.entry.folder && k.entry.name == leaf) {
                mFolders[dir] = k.id;
                id = k.id;
                return true;
            }
        return false;
    }

    bool find(const std::string& path, Obj& found) {
        const auto [parent, leaf] = split(path);
        std::wstring parentId;
        if (!resolve(parent, parentId)) return false;
        std::vector<Obj> kids;
        if (!children(parentId, kids)) return false;
        for (Obj& k : kids)
            if (k.entry.name == leaf) {
                found = std::move(k);
                return true;
            }
        return false;
    }

    bool remove_id(const std::wstring& id) {
        ComPtr<IPortableDevicePropVariantCollection> c;
        if (FAILED(CoCreateInstance(CLSID_PortableDevicePropVariantCollection, nullptr, CLSCTX_INPROC_SERVER,
                                    IID_PPV_ARGS(&c))))
            return false;
        PROPVARIANT pv;
        PropVariantInit(&pv);
        pv.vt = VT_LPWSTR;
        pv.pwszVal = const_cast<LPWSTR>(id.c_str());
        c->Add(&pv);
        ComPtr<IPortableDevicePropVariantCollection> results;
        return SUCCEEDED(mContent->Delete(PORTABLE_DEVICE_DELETE_NO_RECURSION, c.Get(), &results));
    }

    ComPtr<IPortableDevice> mDev;
    ComPtr<IPortableDeviceContent> mContent;
    ComPtr<IPortableDeviceProperties> mProps;
    ComPtr<IPortableDeviceResources> mRes;
    ComPtr<IPortableDeviceKeyCollection> mKeys;
    std::wstring mStorage;
    std::map<std::string, std::wstring> mFolders;  // path -> object id
};

class WpdBackend : public Backend {
public:
    Found find() override {
        Found found;
        ComPtr<IPortableDeviceManager> mgr;
        if (FAILED(CoCreateInstance(CLSID_PortableDeviceManager, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&mgr)))) {
            found.problem = Problem::NoPhone;
            return found;
        }
        mgr->RefreshDeviceList();
        DWORD n = 0;
        mgr->GetDevices(nullptr, &n);
        std::vector<PWSTR> ids(n);
        if (n) mgr->GetDevices(ids.data(), &n);
        bool anyDevice = false;
        std::map<std::string, int> seen;
        for (DWORD i = 0; i < n; ++i) {
            anyDevice = true;
            DWORD len = 0;
            mgr->GetDeviceFriendlyName(ids[i], nullptr, &len);
            std::wstring name(len, L'\0');
            if (len) mgr->GetDeviceFriendlyName(ids[i], name.data(), &len);
            name.resize(len ? len - 1 : 0);
            ComPtr<IPortableDevice> dev;
            if (open_device(ids[i], dev)) {
                const std::vector<Storage> all = storages_of(dev.Get());
                if (const Storage* s = internal_storage(all)) {
                    std::string shown = narrow(name);
                    if (shown.empty()) shown = "Phone";
                    if (const int count = ++seen[shown]; count > 1) shown += " (" + std::to_string(count) + ")";
                    found.phones.push_back({narrow(ids[i]) + "\n" + narrow(s->id), shown});
                }
                dev->Close();
            }
        }
        for (DWORD i = 0; i < n; ++i) CoTaskMemFree(ids[i]);
        if (found.phones.empty()) found.problem = anyDevice ? Problem::NoStorage : Problem::NoPhone;
        return found;
    }

    std::unique_ptr<Target> open(const std::string& id) override {
        const size_t nl = id.find('\n');
        if (nl == std::string::npos) return nullptr;
        ComPtr<IPortableDevice> dev;
        if (!open_device(wide(id.substr(0, nl)), dev)) return nullptr;
        auto target = std::make_unique<WpdTarget>();
        if (!target->init(std::move(dev), wide(id.substr(nl + 1)))) return nullptr;
        return target;
    }
};

}  // namespace

std::unique_ptr<Backend> system_backend() {
    return std::make_unique<WpdBackend>();
}

}  // namespace ui::android_copy
#endif  // _WIN32
