// Written for Demon's Souls (nvidia_licence.hpp).
#include "nvidia_licence.hpp"

#include "settings.hpp"
#include "setup_engine.hpp"

#include <cctype>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <memory>
#include <utility>

namespace ui::nvidia {
namespace {

namespace fs = std::filesystem;

// Just enough JSON for the two pin tables: objects, arrays, strings, numbers, true, false and null. Numbers and the
// words are kept as text; nothing here needs them.
struct Json {
    enum class Type { Null, Text, Array, Object } type = Type::Null;
    std::string text;
    std::vector<Json> items;
    std::vector<std::string> names;  // an object's keys, and its values in `values` (a vector of Json: complete by use)
    std::vector<Json> values;

    const Json* get(const std::string& key) const {
        for (size_t i = 0; i < names.size(); ++i)
            if (names[i] == key) return &values[i];
        return nullptr;
    }
    std::string str(const std::string& key) const {
        const Json* j = get(key);
        return j && j->type == Type::Text ? j->text : std::string();
    }
};

class Reader {
public:
    explicit Reader(const std::string& s) : mS(s) {}

    bool parse(Json& out) {
        if (!value(out, 0)) return false;
        space();
        return mAt == mS.size();
    }

private:
    void space() {
        while (mAt < mS.size() && std::isspace(static_cast<unsigned char>(mS[mAt]))) ++mAt;
    }

    bool value(Json& out, int depth) {
        if (depth > 16) return false;
        space();
        if (mAt >= mS.size()) return false;
        const char c = mS[mAt];
        if (c == '{') return object(out, depth);
        if (c == '[') return array(out, depth);
        if (c == '"') {
            out.type = Json::Type::Text;
            return string(out.text);
        }
        const size_t from = mAt;  // a number or true, false, null
        while (mAt < mS.size() && (std::isalnum(static_cast<unsigned char>(mS[mAt])) || mS[mAt] == '-' ||
                                   mS[mAt] == '+' || mS[mAt] == '.'))
            ++mAt;
        if (mAt == from) return false;
        out.type = Json::Type::Null;
        out.text = mS.substr(from, mAt - from);
        return true;
    }

    bool object(Json& out, int depth) {
        out.type = Json::Type::Object;
        ++mAt;  // {
        space();
        if (mAt < mS.size() && mS[mAt] == '}') return ++mAt, true;
        for (;;) {
            space();
            std::string key;
            if (mAt >= mS.size() || mS[mAt] != '"' || !string(key)) return false;
            space();
            if (mAt >= mS.size() || mS[mAt++] != ':') return false;
            Json v;
            if (!value(v, depth + 1)) return false;
            out.names.push_back(std::move(key));
            out.values.push_back(std::move(v));
            space();
            if (mAt >= mS.size()) return false;
            if (mS[mAt] == ',') {
                ++mAt;
                continue;
            }
            return mS[mAt++] == '}';
        }
    }

    bool array(Json& out, int depth) {
        out.type = Json::Type::Array;
        ++mAt;  // [
        space();
        if (mAt < mS.size() && mS[mAt] == ']') return ++mAt, true;
        for (;;) {
            Json v;
            if (!value(v, depth + 1)) return false;
            out.items.push_back(std::move(v));
            space();
            if (mAt >= mS.size()) return false;
            if (mS[mAt] == ',') {
                ++mAt;
                continue;
            }
            return mS[mAt++] == ']';
        }
    }

    static void utf8(std::string& out, unsigned cp) {
        if (cp < 0x80) {
            out += char(cp);
        } else if (cp < 0x800) {
            out += char(0xC0 | (cp >> 6));
            out += char(0x80 | (cp & 0x3F));
        } else {
            out += char(0xE0 | (cp >> 12));
            out += char(0x80 | ((cp >> 6) & 0x3F));
            out += char(0x80 | (cp & 0x3F));
        }
    }

    bool string(std::string& out) {
        ++mAt;  // the opening quote
        out.clear();
        while (mAt < mS.size()) {
            const char c = mS[mAt++];
            if (c == '"') return true;
            if (c != '\\') {
                out += c;
                continue;
            }
            if (mAt >= mS.size()) return false;
            const char e = mS[mAt++];
            switch (e) {
            case 'n': out += '\n'; break;
            case 't': out += '\t'; break;
            case 'r': out += '\r'; break;
            case 'b': out += '\b'; break;
            case 'f': out += '\f'; break;
            case 'u': {
                if (mAt + 4 > mS.size()) return false;
                char* end = nullptr;
                const std::string hex = mS.substr(mAt, 4);
                const unsigned long cp = std::strtoul(hex.c_str(), &end, 16);
                if (end != hex.c_str() + 4) return false;
                utf8(out, unsigned(cp));
                mAt += 4;
                break;
            }
            default: out += e; break;  // " \ /
            }
        }
        return false;
    }

    const std::string& mS;
    size_t mAt = 0;
};

bool read_json(const fs::path& file, Json& out) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return false;
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return Reader(text).parse(out) && out.type == Json::Type::Object;
}

bool sum_ok(const std::string& s) {
    if (s.size() != 64) return false;
    for (char c : s)
        if (!std::isxdigit(static_cast<unsigned char>(c)) || std::isupper(static_cast<unsigned char>(c))) return false;
    return true;
}

}  // namespace

bool read_pins(const fs::path& folder, Pins& out, std::string& why) {
    Json dlss, dlssg;
    if (!read_json(folder / "dlss.json", dlss)) {
        why = "dlss.json is missing or not readable in " + folder.string();
        return false;
    }
    if (!read_json(folder / "dlssg.json", dlssg)) {
        why = "dlssg.json is missing or not readable in " + folder.string();
        return false;
    }
    Pins p;
    // DLSS: the licence is one of the pinned files; its sum is the pinned one.
    const std::string path = dlss.str("licence"), page = dlss.str("page_base"), title = dlss.str("licence_title");
    if (const Json* files = dlss.get("files"); files && files->type == Json::Type::Array)
        for (const Json& f : files->items)
            if (f.str("path") == path) p.dlssSum = f.str("sha256");
    if (!sum_ok(p.dlssSum) || path.empty() || page.empty() || title.empty()) {
        why = "dlss.json has no pinned licence with a name and a page";
        return false;
    }
    p.licences.push_back({title, page + path});
    // DLSS frame generation: the combined texts' sum, and each licence by its title.
    p.dlssgSum = dlssg.str("licence_sha256");
    const std::string pageG = dlssg.str("page_base");
    const Json* list = dlssg.get("licences");
    if (!sum_ok(p.dlssgSum) || pageG.empty() || !list || list->type != Json::Type::Array || list->items.empty()) {
        why = "dlssg.json has no pinned licences with names and pages";
        return false;
    }
    for (const Json& f : list->items) {
        if (f.str("title").empty() || f.str("path").empty()) {
            why = "dlssg.json has a licence with no name or page";
            return false;
        }
        p.licences.push_back({f.str("title"), pageG + f.str("path")});
    }
    out = std::move(p);
    return true;
}

const Pins* pins(std::string& why) {
    static Pins cached;
    static bool have = false;
    if (have) return &cached;
    const fs::path script = setup::engine_script();
    if (script.empty()) {
        why = "setup's files are not beside the program";
        return nullptr;
    }
    if (!read_pins(script.parent_path() / "des_setup", cached, why)) return nullptr;
    have = true;
    return &cached;
}

bool accepted(const Pins& pins, bool frameGeneration) {
    return settings::get(frameGeneration ? "dlssg_licence" : "dlss_licence") ==
           (frameGeneration ? pins.dlssgSum : pins.dlssSum);
}

void accept(const Pins& pins) {
    settings::store("dlss_licence", pins.dlssSum);
    settings::store("dlssg_licence", pins.dlssgSum);
}

}  // namespace ui::nvidia
