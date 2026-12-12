#include "core/config.h"

#include <windows.h>
#include <shlobj.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <io.h>
#include <map>
#include <sstream>
#include <variant>

namespace snowling {

namespace {

// Minimal self-contained JSON DOM for config.json and state.json
struct JsonValue;
using JsonObject = std::map<std::string, JsonValue>;
using JsonArray  = std::vector<JsonValue>;

struct JsonValue {
    std::variant<std::nullptr_t, bool, double, std::string, JsonArray, JsonObject> data;

    bool IsBool() const   { return std::holds_alternative<bool>(data); }
    bool IsNumber() const { return std::holds_alternative<double>(data); }
    bool IsString() const { return std::holds_alternative<std::string>(data); }
    bool IsArray() const  { return std::holds_alternative<JsonArray>(data); }
    bool IsObject() const { return std::holds_alternative<JsonObject>(data); }
};

constexpr size_t kMaxJsonBytes            = 1024u * 1024u;
constexpr int    kMaxJsonDepth            = 32;
constexpr size_t kMaxJsonStringLen        = 4096u;
constexpr size_t kMaxJsonContainerEntries = 1024u;
constexpr size_t kMaxJsonTotalNodes       = 4096u;

class JsonParser {
public:
    explicit JsonParser(const std::string& src) : m_src(src) {}

    bool Parse(JsonValue& out) {
        if (m_src.size() > kMaxJsonBytes) {
            return false;
        }
        SkipWs();
        if (!ParseValue(out)) {
            return false;
        }
        SkipWs();
        return m_pos == m_src.size();
    }

private:
    void SkipWs() {
        while (m_pos < m_src.size() && std::isspace(static_cast<unsigned char>(m_src[m_pos]))) {
            ++m_pos;
        }
    }

    bool Match(char c) {
        SkipWs();
        if (m_pos < m_src.size() && m_src[m_pos] == c) {
            ++m_pos;
            return true;
        }
        return false;
    }

    bool ParseValue(JsonValue& out) {
        if (m_depth >= kMaxJsonDepth || m_totalNodes >= kMaxJsonTotalNodes) {
            return false;
        }
        ++m_depth;
        ++m_totalNodes;

        struct DepthGuard {
            int& d;
            ~DepthGuard() { --d; }
        } guard{ m_depth };

        SkipWs();
        if (m_pos >= m_src.size()) {
            return false;
        }
        const char c = m_src[m_pos];
        if (c == '{') return ParseObject(out);
        if (c == '[') return ParseArray(out);
        if (c == '"') {
            std::string s;
            if (!ParseString(s)) return false;
            out.data = std::move(s);
            return true;
        }
        if (c == 't' && m_src.compare(m_pos, 4, "true") == 0) {
            m_pos += 4;
            out.data = true;
            return true;
        }
        if (c == 'f' && m_src.compare(m_pos, 5, "false") == 0) {
            m_pos += 5;
            out.data = false;
            return true;
        }
        if (c == 'n' && m_src.compare(m_pos, 4, "null") == 0) {
            m_pos += 4;
            out.data = nullptr;
            return true;
        }
        if (c == '-' || std::isdigit(static_cast<unsigned char>(c))) {
            return ParseNumber(out);
        }
        return false;
    }

    bool ParseString(std::string& out) {
        if (m_pos >= m_src.size() || m_src[m_pos] != '"') {
            return false;
        }
        ++m_pos;
        out.clear();
        while (m_pos < m_src.size()) {
            const unsigned char uc = static_cast<unsigned char>(m_src[m_pos++]);
            const char c = static_cast<char>(uc);
            if (c == '"') {
                return true;
            }
            if (uc < 0x20u) {
                return false; // Reject unescaped control characters per RFC 8259
            }
            if (out.size() >= kMaxJsonStringLen) {
                return false;
            }
            if (c == '\\') {
                if (m_pos >= m_src.size()) return false;
                const char esc = m_src[m_pos++];
                switch (esc) {
                case '"':  out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/':  out.push_back('/'); break;
                case 'b':  out.push_back('\b'); break;
                case 'f':  out.push_back('\f'); break;
                case 'n':  out.push_back('\n'); break;
                case 'r':  out.push_back('\r'); break;
                case 't':  out.push_back('\t'); break;
                case 'u': {
                    if (m_pos + 4 > m_src.size()) return false;
                    unsigned int cp = 0;
                    for (int i = 0; i < 4; ++i) {
                        char h = m_src[m_pos++];
                        cp <<= 4;
                        if (h >= '0' && h <= '9') cp |= (h - '0');
                        else if (h >= 'a' && h <= 'f') cp |= (h - 'a' + 10);
                        else if (h >= 'A' && h <= 'F') cp |= (h - 'A' + 10);
                        else return false;
                    }
                    if (cp < 0x80) {
                        out.push_back(static_cast<char>(cp));
                    } else if (cp < 0x800) {
                        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
                        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                    } else {
                        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
                        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
                        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                    }
                    break;
                }
                default: return false;
                }
            } else {
                out.push_back(c);
            }
        }
        return false;
    }

    bool ParseNumber(JsonValue& out) {
        const char* start = m_src.c_str() + m_pos;
        char* end = nullptr;
        double v = std::strtod(start, &end);
        if (end == start || !std::isfinite(v)) {
            return false;
        }
        m_pos = static_cast<size_t>(end - m_src.c_str());
        out.data = v;
        return true;
    }

    bool ParseArray(JsonValue& out) {
        if (!Match('[')) return false;
        JsonArray arr;
        if (Match(']')) {
            out.data = std::move(arr);
            return true;
        }
        while (true) {
            if (arr.size() >= kMaxJsonContainerEntries) return false;
            JsonValue elem;
            if (!ParseValue(elem)) return false;
            arr.push_back(std::move(elem));
            if (Match(']')) {
                out.data = std::move(arr);
                return true;
            }
            if (!Match(',')) return false;
        }
    }

    bool ParseObject(JsonValue& out) {
        if (!Match('{')) return false;
        JsonObject obj;
        if (Match('}')) {
            out.data = std::move(obj);
            return true;
        }
        while (true) {
            if (obj.size() >= kMaxJsonContainerEntries) return false;
            SkipWs();
            std::string key;
            if (!ParseString(key)) return false;
            if (!Match(':')) return false;
            JsonValue val;
            if (!ParseValue(val)) return false;
            obj[std::move(key)] = std::move(val);
            if (Match('}')) {
                out.data = std::move(obj);
                return true;
            }
            if (!Match(',')) return false;
        }
    }

    const std::string& m_src;
    size_t m_pos = 0;
    int    m_depth = 0;
    size_t m_totalNodes = 0;
};

std::string EscapeJsonString(const std::string& s) {
    std::string out = "\"";
    for (unsigned char c : s) {
        switch (c) {
        case '"':  out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\b': out += "\\b"; break;
        case '\f': out += "\\f"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c < 0x20) {
                char buf[8]{};
                std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                out += buf;
            } else {
                out.push_back(static_cast<char>(c));
            }
            break;
        }
    }
    out.push_back('"');
    return out;
}

std::string WideToUtf8(const std::wstring& w) {
    if (w.empty()) return {};
    int len = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (len <= 0) return {};
    std::string out(static_cast<size_t>(len), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), out.data(), len, nullptr, nullptr);
    return out;
}

std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return {};
    int len = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    if (len <= 0) return {};
    std::wstring out(static_cast<size_t>(len), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), out.data(), len);
    return out;
}

std::wstring GetAppDataSnowlingDir() {
    PWSTR appData = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &appData)) && appData) {
        std::wstring dir = std::wstring(appData) + L"\\Snowling";
        CoTaskMemFree(appData);
        CreateDirectoryW(dir.c_str(), nullptr);
        return dir;
    }
    return {};
}

bool ReadTextFile(const std::wstring& path, std::string& out) {
    FILE* f = nullptr;
    if (_wfopen_s(&f, path.c_str(), L"rb") != 0 || !f) {
        return false;
    }
    const __int64 sz = _filelengthi64(_fileno(f));
    if (sz <= 0 || sz > static_cast<__int64>(kMaxJsonBytes)) {
        fclose(f);
        return false;
    }
    out.resize(static_cast<size_t>(sz));
    size_t readBytes = fread(out.data(), 1, static_cast<size_t>(sz), f);
    bool err = ferror(f) != 0;
    fclose(f);
    if (err || readBytes == 0) {
        out.clear();
        return false;
    }
    out.resize(readBytes);
    return true;
}

bool WriteTextFileAtomic(const std::wstring& path, const std::string& content) {
    std::wstring tmpPath = path + L".tmp";
    FILE* f = nullptr;
    if (_wfopen_s(&f, tmpPath.c_str(), L"wb") != 0 || !f) {
        return false;
    }
    size_t written = fwrite(content.data(), 1, content.size(), f);
    bool ok = (written == content.size()) && (fflush(f) == 0);
    fclose(f);
    if (!ok) {
        DeleteFileW(tmpPath.c_str());
        return false;
    }
    if (!MoveFileExW(tmpPath.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(tmpPath.c_str());
        return false;
    }
    return true;
}

void ReadBool(const JsonObject& obj, const char* key, bool& dst) {
    auto it = obj.find(key);
    if (it != obj.end() && it->second.IsBool()) {
        dst = std::get<bool>(it->second.data);
    }
}

void ReadString(const JsonObject& obj, const char* key, std::string& dst) {
    auto it = obj.find(key);
    if (it != obj.end() && it->second.IsString()) {
        dst = std::get<std::string>(it->second.data);
    }
}

} // namespace

bool SnowlingConfig::IsMonitorEnabled(const std::wstring& deviceName) const {
    return std::find(disabledMonitors.begin(), disabledMonitors.end(), deviceName) == disabledMonitors.end();
}

void SnowlingConfig::SetMonitorEnabled(const std::wstring& deviceName, bool enabled) {
    auto it = std::find(disabledMonitors.begin(), disabledMonitors.end(), deviceName);
    if (enabled && it != disabledMonitors.end()) {
        disabledMonitors.erase(it);
    } else if (!enabled && it == disabledMonitors.end()) {
        disabledMonitors.push_back(deviceName);
    }
}

float IntensityToScale(Intensity i) {
    switch (i) {
    case Intensity::Flurry:   return 0.4f;
    case Intensity::Snowfall: return 1.0f;
    case Intensity::Blizzard: return 2.2f;
    default:                  return 1.0f;
    }
}

bool ParseConfigJson(const std::string& json, SnowlingConfig& outCfg) {
    SnowlingConfig def{};
    JsonValue root;
    JsonParser parser(json);
    if (!parser.Parse(root) || !root.IsObject()) {
        outCfg = def;
        return false;
    }
    const auto& obj = std::get<JsonObject>(root.data);

    auto itVer = obj.find("version");
    if (itVer != obj.end() && itVer->second.IsNumber()) {
        int v = static_cast<int>(std::get<double>(itVer->second.data));
        if (v < 1 || v > 10) {
            outCfg = def;
            return false;
        }
        def.version = v;
    }

    std::string s;
    if (ReadString(obj, "intensity", s), !s.empty()) {
        if (s == "Flurry") def.intensity = Intensity::Flurry;
        else if (s == "Snowfall") def.intensity = Intensity::Snowfall;
        else if (s == "Blizzard") def.intensity = Intensity::Blizzard;
    }
    s.clear();
    if (ReadString(obj, "quality", s), !s.empty()) {
        if (s == "Auto") def.quality = QualityMode::Auto;
        else if (s == "Low") def.quality = QualityMode::Low;
        else if (s == "Med") def.quality = QualityMode::Med;
        else if (s == "High") def.quality = QualityMode::High;
    }
    auto itFps = obj.find("fpsCap");
    if (itFps != obj.end()) {
        if (itFps->second.IsString()) {
            const auto& fs = std::get<std::string>(itFps->second.data);
            if (fs == "Auto") def.fpsCap = FpsCapMode::Auto;
        } else if (itFps->second.IsNumber()) {
            int f = static_cast<int>(std::get<double>(itFps->second.data));
            if (f == 30) def.fpsCap = FpsCapMode::Fps30;
            else if (f == 60) def.fpsCap = FpsCapMode::Fps60;
        }
    }
    s.clear();
    if (ReadString(obj, "snowmanAnchor", s), !s.empty()) {
        if (s == "Left") def.snowmanAnchor = SnowmanAnchor::Left;
        else if (s == "NearTray") def.snowmanAnchor = SnowmanAnchor::NearTray;
        else if (s == "Random") def.snowmanAnchor = SnowmanAnchor::Random;
    }

    ReadBool(obj, "windowSnow", def.windowSnow);
    ReadBool(obj, "snowman", def.snowman);
    ReadBool(obj, "frost", def.frost);
    ReadBool(obj, "icicles", def.icicles);
    ReadBool(obj, "gusts", def.gusts);
    ReadBool(obj, "cursorSwirl", def.cursorSwirl);
    ReadBool(obj, "poof", def.poof);
    ReadBool(obj, "sparkles", def.sparkles);
    ReadBool(obj, "slowMelt", def.slowMelt);
    ReadBool(obj, "bird", def.bird);
    ReadBool(obj, "startWithWindows", def.startWithWindows);
    ReadBool(obj, "debugHud", def.debugHud);
    ReadBool(obj, "debugOutlines", def.debugOutlines);

    auto itAcc = obj.find("accumulationMinutesTo60Pct");
    if (itAcc != obj.end() && itAcc->second.IsNumber()) {
        float m = static_cast<float>(std::get<double>(itAcc->second.data));
        def.accumulationMinutesTo60Pct = std::clamp(m, 1.0f, 60.0f);
    }

    auto itDis = obj.find("disabledMonitors");
    if (itDis != obj.end() && itDis->second.IsArray()) {
        const auto& arr = std::get<JsonArray>(itDis->second.data);
        for (size_t i = 0; i < arr.size() && def.disabledMonitors.size() < 64u; ++i) {
            if (arr[i].IsString()) {
                const auto& sMon = std::get<std::string>(arr[i].data);
                if (!sMon.empty() && sMon.size() <= 128u) {
                    def.disabledMonitors.push_back(Utf8ToWide(sMon));
                }
            }
        }
    }

    outCfg = std::move(def);
    return true;
}

std::string SerializeConfigJson(const SnowlingConfig& cfg) {
    const char* intStr = cfg.intensity == Intensity::Flurry ? "Flurry" :
                         (cfg.intensity == Intensity::Blizzard ? "Blizzard" : "Snowfall");
    const char* qualStr = cfg.quality == QualityMode::Low ? "Low" :
                          (cfg.quality == QualityMode::Med ? "Med" :
                          (cfg.quality == QualityMode::High ? "High" : "Auto"));
    const char* ancStr = cfg.snowmanAnchor == SnowmanAnchor::NearTray ? "NearTray" :
                         (cfg.snowmanAnchor == SnowmanAnchor::Random ? "Random" : "Left");

    std::ostringstream ss;
    ss << "{\n";
    ss << "  \"version\": " << cfg.version << ",\n";
    ss << "  \"intensity\": \"" << intStr << "\",\n";
    ss << "  \"quality\": \"" << qualStr << "\",\n";
    if (cfg.fpsCap == FpsCapMode::Fps30) ss << "  \"fpsCap\": 30,\n";
    else if (cfg.fpsCap == FpsCapMode::Fps60) ss << "  \"fpsCap\": 60,\n";
    else ss << "  \"fpsCap\": \"Auto\",\n";
    ss << "  \"snowmanAnchor\": \"" << ancStr << "\",\n";
    ss << "  \"windowSnow\": " << (cfg.windowSnow ? "true" : "false") << ",\n";
    ss << "  \"snowman\": " << (cfg.snowman ? "true" : "false") << ",\n";
    ss << "  \"frost\": " << (cfg.frost ? "true" : "false") << ",\n";
    ss << "  \"icicles\": " << (cfg.icicles ? "true" : "false") << ",\n";
    ss << "  \"gusts\": " << (cfg.gusts ? "true" : "false") << ",\n";
    ss << "  \"cursorSwirl\": " << (cfg.cursorSwirl ? "true" : "false") << ",\n";
    ss << "  \"poof\": " << (cfg.poof ? "true" : "false") << ",\n";
    ss << "  \"sparkles\": " << (cfg.sparkles ? "true" : "false") << ",\n";
    ss << "  \"slowMelt\": " << (cfg.slowMelt ? "true" : "false") << ",\n";
    ss << "  \"bird\": " << (cfg.bird ? "true" : "false") << ",\n";
    ss << "  \"startWithWindows\": " << (cfg.startWithWindows ? "true" : "false") << ",\n";
    ss << "  \"debugHud\": " << (cfg.debugHud ? "true" : "false") << ",\n";
    ss << "  \"debugOutlines\": " << (cfg.debugOutlines ? "true" : "false") << ",\n";
    ss << "  \"accumulationMinutesTo60Pct\": " << cfg.accumulationMinutesTo60Pct << ",\n";
    ss << "  \"disabledMonitors\": [";
    for (size_t i = 0; i < cfg.disabledMonitors.size(); ++i) {
        if (i > 0) ss << ", ";
        ss << EscapeJsonString(WideToUtf8(cfg.disabledMonitors[i]));
    }
    ss << "]\n";
    ss << "}\n";
    return ss.str();
}

bool ParseStateJson(const std::string& json, SnowmanPersistState& outState) {
    SnowmanPersistState st{};
    JsonValue root;
    JsonParser parser(json);
    if (!parser.Parse(root) || !root.IsObject()) {
        outState = st;
        return false;
    }
    const auto& obj = std::get<JsonObject>(root.data);
    auto itVer = obj.find("version");
    if (itVer != obj.end() && itVer->second.IsNumber()) {
        double vd = std::get<double>(itVer->second.data);
        if (!std::isfinite(vd) || vd < 1.0 || vd > 10.0) {
            outState = st;
            return false;
        }
        st.version = static_cast<int>(vd);
    }
    ReadBool(obj, "exists", st.exists);
    auto itX = obj.find("xDip");
    if (itX != obj.end() && itX->second.IsNumber()) {
        double xd = std::get<double>(itX->second.data);
        if (std::isfinite(xd)) {
            st.xDip = std::clamp(static_cast<float>(xd), 0.0f, 32768.0f);
        }
    }
    std::string mon;
    ReadString(obj, "monitorDevice", mon);
    if (mon.size() <= 128u) {
        st.monitorDevice = Utf8ToWide(mon);
    }
    outState = std::move(st);
    return true;
}

std::string SerializeStateJson(const SnowmanPersistState& state) {
    std::ostringstream ss;
    ss << "{\n";
    ss << "  \"version\": " << state.version << ",\n";
    ss << "  \"exists\": " << (state.exists ? "true" : "false") << ",\n";
    ss << "  \"xDip\": " << state.xDip << ",\n";
    ss << "  \"monitorDevice\": " << EscapeJsonString(WideToUtf8(state.monitorDevice)) << "\n";
    ss << "}\n";
    return ss.str();
}

bool LoadConfigFromDisk(SnowlingConfig& outCfg) {
    outCfg = SnowlingConfig{};
    std::wstring dir = GetAppDataSnowlingDir();
    if (dir.empty()) return false;
    std::string json;
    if (!ReadTextFile(dir + L"\\config.json", json)) {
        return false;
    }
    return ParseConfigJson(json, outCfg);
}

bool SaveConfigToDisk(const SnowlingConfig& cfg) {
    std::wstring dir = GetAppDataSnowlingDir();
    if (dir.empty()) return false;
    return WriteTextFileAtomic(dir + L"\\config.json", SerializeConfigJson(cfg));
}

bool LoadStateFromDisk(SnowmanPersistState& outState) {
    outState = SnowmanPersistState{};
    std::wstring dir = GetAppDataSnowlingDir();
    if (dir.empty()) return false;
    std::string json;
    if (!ReadTextFile(dir + L"\\state.json", json)) {
        return false;
    }
    return ParseStateJson(json, outState);
}

bool SaveStateToDisk(const SnowmanPersistState& state) {
    std::wstring dir = GetAppDataSnowlingDir();
    if (dir.empty()) return false;
    return WriteTextFileAtomic(dir + L"\\state.json", SerializeStateJson(state));
}

} // namespace snowling
