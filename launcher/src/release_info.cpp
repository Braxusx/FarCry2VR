#include "updates.h"
#define JSMN_STATIC
#define JSMN_STRICT
#include "../third_party/jsmn/jsmn.h"
#include <array>
#include <charconv>
#include <string_view>
#include <vector>

namespace fc2::updates {
namespace {
constexpr std::uint32_t MaxPackage = 256 * 1024 * 1024;
using Parts = std::array<unsigned, 4>;

bool ParseVersion(std::string_view value, Parts& parts) {
    parts = {};
    if (value.empty() || value.size() > 43) return false;
    for (unsigned i = 0; i < parts.size(); ++i) {
        const auto dot = value.find('.');
        const auto digits = value.substr(0, dot);
        if (digits.empty() || (digits.size() > 1 && digits.front() == '0')) return false;
        auto end = digits.data() + digits.size();
        auto result = std::from_chars(digits.data(), end, parts[i]);
        if (result.ec != std::errc{} || result.ptr != end) return false;
        if (dot == value.npos) return i >= 1;
        value.remove_prefix(dot + 1);
    }
    return false;
}
struct Json {
    const std::string& source;
    std::vector<jsmntok_t> tokens;
    explicit Json(const std::string& json) : source(json) {
        if (json.empty() || json.size() > MaxMetadata) return;
        jsmn_parser parser;
        jsmn_init(&parser);
        const int count = jsmn_parse(&parser, json.data(), json.size(), nullptr, 0);
        if (count < 1 || count > 65536) return;
        tokens.resize(count);
        jsmn_init(&parser);
        if (jsmn_parse(&parser, json.data(), json.size(), tokens.data(), count) != count ||
            tokens[0].type != JSMN_OBJECT || Next(0) != count) tokens.clear();
    }
    int Next(int i) const {
        const int end = tokens[i++].end;
        while (i < int(tokens.size()) && tokens[i].start < end) ++i;
        return i;
    }
    std::string_view Value(int i, jsmntype_t type) const {
        if (i < 0 || i >= int(tokens.size()) || tokens[i].type != type) return {};
        return std::string_view(source).substr(tokens[i].start, tokens[i].end - tokens[i].start);
    }
    int Field(int obj, std::string_view key) const {
        if (obj < 0 || tokens[obj].type != JSMN_OBJECT) return -1;
        int found = -1;
        for (int i = obj + 1, end = Next(obj); i < end;) {
            const auto name = Value(i++, JSMN_STRING);
            if (i >= end) return -1;
            if (name == key) {
                if (found >= 0) return -1;
                found = i;
            }
            i = Next(i);
        }
        return found;
    }
};

// GitHub returns UTF-8 JSON. Decode only the display text, independently of
// the validated asset fields used for downloading and installing.
std::string DecodeText(std::string_view raw) {
    std::string result;
    for (size_t i=0;i<raw.size();++i) {
        char c=raw[i];
        if (c!='\\') { result+=c; continue; }
        if (++i==raw.size()) return {};
        switch (raw[i]) {
        case '"': case '/': case '\\': result+=raw[i]; break;
        case 'r': case 'n': result+='\n'; break;
        case 'b': case 'f': case 't': result+=' '; break;
        case 'u': {
            auto unit=[&](unsigned& v) {
                if (raw.size()-i<=4) return false;
                const char* digits=raw.data()+i+1;
                auto parsed=std::from_chars(digits,digits+4,v,16);
                i+=4;
                return parsed.ec==std::errc{} && parsed.ptr==digits+4;
            };
            unsigned code=0;
            if (!unit(code)) return {};
            if (code>=0xd800 && code<=0xdbff) {
                if (raw.substr(i+1,2)!="\\u") return {};
                i+=2; unsigned low=0;
                if (!unit(low) || low<0xdc00 || low>0xdfff) return {};
                code=0x10000+((code-0xd800)<<10)+(low-0xdc00);
            } else if (code>=0xdc00 && code<=0xdfff) return {};
            if (code<0x80) result+=code<32?' ':char(code);
            else {
                if (code>0xffff) { result+=char(0xf0|(code>>18)); result+=char(0x80|((code>>12)&63)); }
                else if (code>0x7ff) result+=char(0xe0|(code>>12));
                else result+=char(0xc0|(code>>6));
                if (code>0x7ff) result+=char(0x80|((code>>6)&63));
                result+=char(0x80|(code&63));
            }
            break;
        }
        default: return {};
        }
    }
    return result;
}

std::string FirstReleaseNote(const std::string& body) {
    std::string_view lines=body;
    while (!lines.empty()) {
        const auto end=lines.find('\n');
        auto line=lines.substr(0,end);
        lines=end==lines.npos ? std::string_view{} : lines.substr(end+1);
        const auto start=line.find_first_not_of(" \t\r");
        if (start==line.npos) continue;
        line.remove_prefix(start);
        if (line.front()=='#' || line.front()=='<' || line.front()=='|' || line.front()=='[') continue;
        if (line.substr(0,2)=="- " || line.substr(0,2)=="* ") line.remove_prefix(2);
        if (line.substr(0,3)=="---" || line.find("://")!=line.npos) continue;
        std::string text;
        for (char c:line) {
            if (c=='*' || c=='\x60' || c=='\r') continue;
            text+=c;
            if (text.size()>=384 && c==' ') break;
        }
        const auto last=text.find_last_not_of(" \t");
        if (last!=text.npos) { text.resize(last+1); return text; }
    }
    return {};
}
}

std::string AssetPath(const std::string& v) {
    return std::string(Repo) + "/releases/download/v" + v + "/FarCry2VR-Launcher_" + v + ".exe";
}

bool ValidVersion(const std::string& version) { Parts parts; return ParseVersion(version, parts); }
bool Newer(const std::string& candidate, const std::string& current) {
    Parts next, previous;
    return ParseVersion(candidate, next) && ParseVersion(current, previous) && next > previous;
}
std::string Available(const std::string& installed, const std::string& bundled, const Release& latest) {
    const auto& best = Newer(latest.version, bundled) ? latest.version : bundled;
    if (best == installed && Newer(best, bundled)) return best;
    return Newer(best, installed.empty() ? bundled : installed) ? best : std::string{};
}
bool ParseRelease(const std::string& json, Release& release) {
    Json doc(json);
    if (doc.tokens.empty() || doc.Value(doc.Field(0, "draft"), JSMN_PRIMITIVE) != "false" ||
        doc.Value(doc.Field(0, "prerelease"), JSMN_PRIMITIVE) != "false") return false;
    const auto tag = doc.Value(doc.Field(0, "tag_name"), JSMN_STRING);
    if (tag.empty() || tag.front() != 'v') return false;
    std::string version(tag.substr(1));
    if (!ValidVersion(version)) return false;
    const int assets = doc.Field(0, "assets");
    if (assets < 0 || doc.tokens[assets].type != JSMN_ARRAY) return false;
    const auto name = "FarCry2VR-Launcher_" + version + ".exe";
    Release match;
    for (int i = assets + 1, end = doc.Next(assets); i < end; i = doc.Next(i)) {
        if (doc.Value(doc.Field(i, "name"), JSMN_STRING) != name) continue;
        if (!match.version.empty() || doc.Value(doc.Field(i, "browser_download_url"), JSMN_STRING) !=
            "https://github.com" + AssetPath(version)) return false;
        auto digest = doc.Value(doc.Field(i, "digest"), JSMN_STRING);
        if (digest.size() != 71 || digest.substr(0, 7) != "sha256:") return false;
        digest.remove_prefix(7);
        if (digest.find_first_not_of("0123456789abcdef") != digest.npos) return false;
        auto size = doc.Value(doc.Field(i, "size"), JSMN_PRIMITIVE);
        if (size.empty()) return false;
        auto parsed = std::from_chars(size.data(), size.data() + size.size(), match.size);
        if (parsed.ec != std::errc{} || parsed.ptr != size.data() + size.size() || !match.size || match.size > MaxPackage) return false;
        match.version = version; match.digest = digest;
    }
    if (match.version.empty()) return false;
    match.summary=FirstReleaseNote(DecodeText(doc.Value(doc.Field(0,"body"),JSMN_STRING)));
    match.metadata = json;
    release = std::move(match);
    return true;
}
}
