#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "config.h"

#include <fstream>
#include <sstream>
#include <cctype>

std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    if (n <= 0) return L"";
    std::wstring w(n, 0);
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
    return w;
}

std::string WideToUtf8(const std::wstring& w) {
    if (w.empty()) return "";
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return "";
    std::string s(n, 0);
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), n, nullptr, nullptr);
    return s;
}

std::string EscapeJsonUtf8(const std::wstring& w) {
    std::string u = WideToUtf8(w);
    std::string out;
    out.reserve(u.size() + 8);
    for (unsigned char c : u) {
        switch (c) {
            case '\"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    sprintf_s(buf, "\\u%04x", c);
                    out += buf;
                } else {
                    out.push_back((char)c);
                }
        }
    }
    return out;
}

namespace {

class JsonReader {
    const std::string& s;
    size_t i = 0;

public:
    explicit JsonReader(const std::string& src) : s(src) {

        if (s.size() >= 3 && (unsigned char)s[0] == 0xEF &&
            (unsigned char)s[1] == 0xBB && (unsigned char)s[2] == 0xBF) {
            i = 3;
        }
    }

    void SkipWs() {
        while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\r' || s[i] == '\n')) i++;
    }

    bool Peek(char c) {
        SkipWs();
        return i < s.size() && s[i] == c;
    }

    bool Consume(char c) {
        SkipWs();
        if (i < s.size() && s[i] == c) { i++; return true; }
        return false;
    }

    bool ReadString(std::wstring& out) {
        SkipWs();
        if (i >= s.size() || s[i] != '\"') return false;
        i++;
        std::string raw;
        while (i < s.size()) {
            char c = s[i++];
            if (c == '\"') {
                out = Utf8ToWide(raw);
                return true;
            }
            if (c == '\\' && i < s.size()) {
                char esc = s[i++];
                switch (esc) {
                    case '\"': raw.push_back('\"'); break;
                    case '\\': raw.push_back('\\'); break;
                    case '/':  raw.push_back('/'); break;
                    case 'b':  raw.push_back('\b'); break;
                    case 'f':  raw.push_back('\f'); break;
                    case 'n':  raw.push_back('\n'); break;
                    case 'r':  raw.push_back('\r'); break;
                    case 't':  raw.push_back('\t'); break;
                    case 'u': {
                        auto readHex4 = [&](unsigned int& val) -> bool {
                            if (i + 4 > s.size()) return false;
                            unsigned int v = 0;
                            for (int k = 0; k < 4; ++k) {
                                char h = s[i++];
                                v <<= 4;
                                if (h >= '0' && h <= '9') v |= (h - '0');
                                else if (h >= 'a' && h <= 'f') v |= (h - 'a' + 10);
                                else if (h >= 'A' && h <= 'F') v |= (h - 'A' + 10);
                                else return false;
                            }
                            val = v;
                            return true;
                        };
                        unsigned int cp = 0;
                        if (readHex4(cp)) {

                            if (cp >= 0xD800 && cp <= 0xDBFF && i + 6 <= s.size() && s[i] == '\\' && s[i + 1] == 'u') {
                                size_t saved = i;
                                i += 2;
                                unsigned int lo = 0;
                                if (readHex4(lo) && lo >= 0xDC00 && lo <= 0xDFFF) {
                                    cp = 0x10000 + (((cp - 0xD800) << 10) | (lo - 0xDC00));
                                } else {
                                    i = saved;
                                }
                            }
                            if (cp < 0x80) {
                                raw.push_back((char)cp);
                            } else if (cp < 0x800) {
                                raw.push_back((char)(0xC0 | (cp >> 6)));
                                raw.push_back((char)(0x80 | (cp & 0x3F)));
                            } else if (cp < 0x10000) {
                                raw.push_back((char)(0xE0 | (cp >> 12)));
                                raw.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
                                raw.push_back((char)(0x80 | (cp & 0x3F)));
                            } else {
                                raw.push_back((char)(0xF0 | (cp >> 18)));
                                raw.push_back((char)(0x80 | ((cp >> 12) & 0x3F)));
                                raw.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
                                raw.push_back((char)(0x80 | (cp & 0x3F)));
                            }
                        }
                        break;
                    }
                    default: raw.push_back(esc); break;
                }
            } else {
                raw.push_back(c);
            }
        }
        return false;
    }

    bool ReadBool(bool& out) {
        SkipWs();
        if (s.compare(i, 4, "true") == 0) { i += 4; out = true; return true; }
        if (s.compare(i, 5, "false") == 0) { i += 5; out = false; return true; }
        return false;
    }

    bool ReadInt(int& out) {
        SkipWs();
        bool neg = false;
        if (i < s.size() && s[i] == '-') { neg = true; i++; }
        size_t start = i;
        int val = 0;
        while (i < s.size() && s[i] >= '0' && s[i] <= '9') {
            val = val * 10 + (s[i] - '0');
            i++;
        }
        if (i == start) return false;
        out = neg ? -val : val;
        return true;
    }

    void SkipValue() {
        SkipWs();
        if (i >= s.size()) return;
        char c = s[i];
        if (c == '\"') {
            std::wstring dummy;
            ReadString(dummy);
        } else if (c == '{') {
            i++;
            while (i < s.size()) {
                SkipWs();
                if (Consume('}')) return;
                std::wstring k;
                if (!ReadString(k)) return;
                if (!Consume(':')) return;
                SkipValue();
                Consume(',');
            }
        } else if (c == '[') {
            i++;
            while (i < s.size()) {
                SkipWs();
                if (Consume(']')) return;
                SkipValue();
                Consume(',');
            }
        } else {
            while (i < s.size() && s[i] != ',' && s[i] != '}' && s[i] != ']' && !std::isspace((unsigned char)s[i])) {
                i++;
            }
        }
    }

    bool ReadCustomAction(CustomActionConfig& a) {
        if (!Consume('{')) return false;
        while (i < s.size()) {
            if (Consume('}')) return true;
            std::wstring key;
            if (!ReadString(key)) return false;
            if (!Consume(':')) return false;
            if (key == L"id") ReadString(a.id);
            else if (key == L"title") ReadString(a.title);
            else if (key == L"glyph") ReadString(a.glyph);
            else if (key == L"iconDarkPath") ReadString(a.iconDarkPath);
            else if (key == L"iconLightPath") ReadString(a.iconLightPath);
            else if (key == L"actionType") ReadString(a.actionType);
            else if (key == L"target") ReadString(a.target);
            else if (key == L"placement") ReadString(a.placement);
            else if (key == L"folderId") ReadString(a.folderId);
            else if (key == L"folderActionType") ReadString(a.folderActionType);
            else if (key == L"folderActionTitle") ReadString(a.folderActionTitle);
            else if (key == L"webhookMethod") ReadString(a.webhookMethod);
            else if (key == L"webhookHeaders") ReadString(a.webhookHeaders);
            else if (key == L"webhookBody") ReadString(a.webhookBody);
            else if (key == L"webhookOffUrl") ReadString(a.webhookOffUrl);
            else if (key == L"webhookOffMethod") ReadString(a.webhookOffMethod);
            else if (key == L"webhookOffHeaders") ReadString(a.webhookOffHeaders);
            else if (key == L"webhookOffBody") ReadString(a.webhookOffBody);
            else if (key == L"webhookStatusUrl") ReadString(a.webhookStatusUrl);
            else if (key == L"webhookStatusMethod") ReadString(a.webhookStatusMethod);
            else if (key == L"webhookStatusHeaders") ReadString(a.webhookStatusHeaders);
            else if (key == L"webhookStatusBody") ReadString(a.webhookStatusBody);
            else if (key == L"webhookPollIntervalSec") ReadInt(a.webhookPollIntervalSec);
            else if (key == L"webhookMatchType") ReadString(a.webhookMatchType);
            else if (key == L"webhookMatchValue") ReadString(a.webhookMatchValue);
            else if (key == L"monitorSpeed") ReadString(a.monitorSpeed);
            else if (key == L"closeBeforeExecute") ReadBool(a.closeBeforeExecute);
            else if (key == L"runAsAdmin") ReadBool(a.runAsAdmin);
            else if (key == L"enabled") ReadBool(a.enabled);
            else SkipValue();
            Consume(',');
        }
        return false;
    }

    void ParseRoot(HookConfig& cfg) {
        if (!Consume('{')) return;
        while (i < s.size()) {
            if (Consume('}')) return;
            std::wstring key;
            if (!ReadString(key)) return;
            if (!Consume(':')) return;
            if (key == L"enabled") {
                ReadBool(cfg.enabled);
            } else if (key == L"language") {
                ReadString(cfg.language);
            } else if (key == L"hidePager") {
                ReadBool(cfg.hidePager);
            } else if (key == L"rememberScrollPosition") {
                ReadBool(cfg.rememberScrollPosition);
            } else if (key == L"hideDisabledBrightnessSliders") {
                ReadBool(cfg.hideDisabledBrightnessSliders);
            } else if (key == L"maxVisibleRows") {
                ReadInt(cfg.maxVisibleRows);
                if (cfg.maxVisibleRows < 1) cfg.maxVisibleRows = 1;
                if (cfg.maxVisibleRows > 5) cfg.maxVisibleRows = 5;
            } else if (key == L"brightnessMode") {
                ReadString(cfg.brightnessMode);
            } else if (key == L"tileOrder") {
                if (Consume('[')) {
                    while (i < s.size() && !Consume(']')) {
                        std::wstring id;
                        if (ReadString(id)) cfg.tileOrder.push_back(id);
                        else SkipValue();
                        Consume(',');
                    }
                }
            } else if (key == L"hiddenTileIds") {
                if (Consume('[')) {
                    while (i < s.size() && !Consume(']')) {
                        std::wstring id;
                        if (ReadString(id)) cfg.hiddenTileIds.push_back(id);
                        else SkipValue();
                        Consume(',');
                    }
                }
            } else if (key == L"customActions") {
                if (Consume('[')) {
                    while (i < s.size() && !Consume(']')) {
                        CustomActionConfig act;
                        if (ReadCustomAction(act)) cfg.customActions.push_back(std::move(act));
                        else SkipValue();
                        Consume(',');
                    }
                }
            } else {
                SkipValue();
            }
            Consume(',');
        }
    }
};

}

HookConfig LoadHookConfig(const std::wstring& jsonPath) {
    HookConfig cfg;
    std::ifstream ifs(jsonPath, std::ios::binary);
    if (!ifs) return cfg;
    std::ostringstream oss;
    oss << ifs.rdbuf();
    std::string content = oss.str();
    JsonReader reader(content);
    reader.ParseRoot(cfg);
    return cfg;
}
