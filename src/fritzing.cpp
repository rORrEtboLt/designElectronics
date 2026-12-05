// designElectronics — Fritzing part import: zip + inflate, a small XML reader,
// SVG -> primitives, .fzp connectors, and matching connectors to a part's pins.
#include "fritzing.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>

#include "doc.h"

namespace {

uint32_t setAlpha(uint32_t c, int a) { return (c & 0xFFFFFF00u) | (uint32_t)std::clamp(a, 0, 255); }

// ===========================================================================
// Inflate (RFC 1951), after zlib's "puff" reference decoder.
// ===========================================================================

struct Inflater {
    const unsigned char* in = nullptr;
    size_t inLen = 0, pos = 0;
    uint32_t bitbuf = 0;
    int bitcnt = 0;
    bool err = false;
    std::string* out = nullptr;

    struct Huff {
        short count[16];
        short symbol[288];
    };

    int bits(int need) {
        uint64_t val = bitbuf;
        while (bitcnt < need) {
            if (pos >= inLen) { err = true; return 0; }
            val |= (uint64_t)in[pos++] << bitcnt;
            bitcnt += 8;
        }
        bitbuf = (uint32_t)(val >> need);
        bitcnt -= need;
        return (int)(val & ((1ull << need) - 1));
    }

    int decode(const Huff& h) {
        int code = 0, first = 0, index = 0;
        for (int len = 1; len <= 15; len++) {
            code |= bits(1);
            if (err) return -1;
            int count = h.count[len];
            if (code - count < first) return h.symbol[index + (code - first)];
            index += count;
            first += count;
            first <<= 1;
            code <<= 1;
        }
        return -1;
    }

    static int construct(Huff& h, const short* length, int n) {
        for (int len = 0; len <= 15; len++) h.count[len] = 0;
        for (int s = 0; s < n; s++) h.count[length[s]]++;
        if (h.count[0] == n) return 0;
        int left = 1;
        for (int len = 1; len <= 15; len++) {
            left <<= 1;
            left -= h.count[len];
            if (left < 0) return left;
        }
        short offs[16];
        offs[1] = 0;
        for (int len = 1; len < 15; len++) offs[len + 1] = (short)(offs[len] + h.count[len]);
        for (int s = 0; s < n; s++)
            if (length[s] != 0) h.symbol[offs[length[s]]++] = (short)s;
        return left;
    }

    bool stored() {
        bitbuf = 0;
        bitcnt = 0;
        if (pos + 4 > inLen) return false;
        unsigned len = in[pos] | (in[pos + 1] << 8);
        unsigned nlen = in[pos + 2] | (in[pos + 3] << 8);
        pos += 4;
        if (len != (~nlen & 0xffff) || pos + len > inLen) return false;
        out->append((const char*)in + pos, len);
        pos += len;
        return true;
    }

    bool codes(const Huff& lencode, const Huff& distcode) {
        static const short lbase[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
        static const short lext[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
        static const short dbase[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
        static const short dext[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
        int symbol;
        do {
            symbol = decode(lencode);
            if (symbol < 0 || err) return false;
            if (symbol < 256) {
                out->push_back((char)symbol);
            } else if (symbol > 256) {
                symbol -= 257;
                if (symbol >= 29) return false;
                int len = lbase[symbol] + bits(lext[symbol]);
                int ds = decode(distcode);
                if (ds < 0 || ds >= 30 || err) return false;
                size_t dist = (size_t)(dbase[ds] + bits(dext[ds]));
                if (err || dist > out->size()) return false;
                size_t from = out->size() - dist;
                for (int i = 0; i < len; i++) out->push_back((*out)[from + (size_t)i]);
            }
        } while (symbol != 256);
        return true;
    }

    bool fixed() {
        static Huff lencode, distcode;
        static bool built = false;
        if (!built) {
            short lengths[288];
            int s = 0;
            for (; s < 144; s++) lengths[s] = 8;
            for (; s < 256; s++) lengths[s] = 9;
            for (; s < 280; s++) lengths[s] = 7;
            for (; s < 288; s++) lengths[s] = 8;
            construct(lencode, lengths, 288);
            for (s = 0; s < 30; s++) lengths[s] = 5;
            construct(distcode, lengths, 30);
            built = true;
        }
        return codes(lencode, distcode);
    }

    bool dynamic() {
        static const short order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
        short lengths[320];
        Huff lencode, distcode;
        int nlen = bits(5) + 257, ndist = bits(5) + 1, ncode = bits(4) + 4;
        if (err || nlen > 286 || ndist > 30) return false;
        int index = 0;
        for (; index < ncode; index++) lengths[order[index]] = (short)bits(3);
        for (; index < 19; index++) lengths[order[index]] = 0;
        if (err || construct(lencode, lengths, 19) != 0) return false;
        index = 0;
        while (index < nlen + ndist) {
            int symbol = decode(lencode);
            if (symbol < 0 || err) return false;
            if (symbol < 16) {
                lengths[index++] = (short)symbol;
            } else {
                short len = 0;
                if (symbol == 16) {
                    if (index == 0) return false;
                    len = lengths[index - 1];
                    symbol = 3 + bits(2);
                } else if (symbol == 17) {
                    symbol = 3 + bits(3);
                } else {
                    symbol = 11 + bits(7);
                }
                if (err || index + symbol > nlen + ndist) return false;
                while (symbol--) lengths[index++] = len;
            }
        }
        if (lengths[256] == 0) return false;
        int e = construct(lencode, lengths, nlen);
        if (e < 0 || (e > 0 && nlen - lencode.count[0] != 1)) return false;
        e = construct(distcode, lengths + nlen, ndist);
        if (e < 0 || (e > 0 && ndist - distcode.count[0] != 1)) return false;
        return codes(lencode, distcode);
    }

    bool run() {
        int last;
        do {
            last = bits(1);
            int type = bits(2);
            if (err) return false;
            bool ok = type == 0 ? stored() : type == 1 ? fixed() : type == 2 ? dynamic() : false;
            if (!ok) return false;
        } while (!last);
        return true;
    }
};

uint32_t rd16(const std::string& d, size_t at) { return (uint32_t)(unsigned char)d[at] | ((uint32_t)(unsigned char)d[at + 1] << 8); }
uint32_t rd32(const std::string& d, size_t at) { return rd16(d, at) | (rd16(d, at + 2) << 16); }

// ===========================================================================
// XML: just enough for .fzp and SVG files
// ===========================================================================

struct XNode {
    std::string tag;
    std::vector<std::pair<std::string, std::string>> attrs;
    std::vector<XNode> kids;
    std::string text;

    std::string local() const { size_t c = tag.find(':'); return c == std::string::npos ? tag : tag.substr(c + 1); }
    const std::string* find(const char* name) const {
        for (auto& a : attrs) if (a.first == name) return &a.second;
        for (auto& a : attrs) {  // xlink:href for href and the like
            size_t c = a.first.find(':');
            if (c != std::string::npos && a.first.compare(c + 1, std::string::npos, name) == 0) return &a.second;
        }
        return nullptr;
    }
    std::string attr(const char* name, const std::string& def = "") const { const std::string* v = find(name); return v ? *v : def; }
    const XNode* child(const char* name) const {
        for (auto& k : kids) if (k.local() == name) return &k;
        return nullptr;
    }
    std::string allText() const {
        std::string s = text;
        for (auto& k : kids) s += k.allText();
        return s;
    }
};

std::string decodeEntities(const std::string& s) {
    if (s.find('&') == std::string::npos) return s;
    std::string o;
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] != '&') { o += s[i]; continue; }
        size_t semi = s.find(';', i);
        if (semi == std::string::npos || semi - i > 10) { o += s[i]; continue; }
        std::string e = s.substr(i + 1, semi - i - 1);
        long cp = -1;
        if (e == "amp") cp = '&';
        else if (e == "lt") cp = '<';
        else if (e == "gt") cp = '>';
        else if (e == "quot") cp = '"';
        else if (e == "apos") cp = '\'';
        else if (e.size() > 1 && e[0] == '#') cp = e[1] == 'x' || e[1] == 'X' ? std::strtol(e.c_str() + 2, nullptr, 16) : std::strtol(e.c_str() + 1, nullptr, 10);
        if (cp < 0) { o += s[i]; continue; }
        if (cp < 0x80) o += (char)cp;
        else if (cp < 0x800) { o += (char)(0xC0 | (cp >> 6)); o += (char)(0x80 | (cp & 0x3F)); }
        else if (cp < 0x10000) { o += (char)(0xE0 | (cp >> 12)); o += (char)(0x80 | ((cp >> 6) & 0x3F)); o += (char)(0x80 | (cp & 0x3F)); }
        else { o += (char)(0xF0 | (cp >> 18)); o += (char)(0x80 | ((cp >> 12) & 0x3F)); o += (char)(0x80 | ((cp >> 6) & 0x3F)); o += (char)(0x80 | (cp & 0x3F)); }
        i = semi;
    }
    return o;
}

struct XmlReader {
    const std::string& s;
    size_t i = 0;
    explicit XmlReader(const std::string& src) : s(src) {}

    void skipMisc() {
        for (;;) {
            if (s.compare(i, 4, "<!--") == 0) { size_t e = s.find("-->", i); i = e == std::string::npos ? s.size() : e + 3; }
            else if (s.compare(i, 2, "<?") == 0) { size_t e = s.find("?>", i); i = e == std::string::npos ? s.size() : e + 2; }
            else if (s.compare(i, 9, "<!DOCTYPE") == 0) {
                int depth = 0;
                for (; i < s.size(); i++) {
                    if (s[i] == '[') depth++;
                    else if (s[i] == ']') depth--;
                    else if (s[i] == '>' && depth <= 0) { i++; break; }
                }
            } else return;
        }
    }

    // parses the element at s[i] == '<'
    bool element(XNode& n, int depth) {
        if (depth > 200 || i >= s.size() || s[i] != '<') return false;
        i++;
        size_t st = i;
        while (i < s.size() && !std::isspace((unsigned char)s[i]) && s[i] != '>' && s[i] != '/') i++;
        n.tag = s.substr(st, i - st);
        for (;;) {
            while (i < s.size() && std::isspace((unsigned char)s[i])) i++;
            if (i >= s.size()) return false;
            if (s[i] == '/') { i = s.find('>', i); if (i == std::string::npos) return false; i++; return true; }
            if (s[i] == '>') { i++; break; }
            size_t ns = i;
            while (i < s.size() && s[i] != '=' && !std::isspace((unsigned char)s[i]) && s[i] != '>' && s[i] != '/') i++;
            std::string name = s.substr(ns, i - ns);
            while (i < s.size() && std::isspace((unsigned char)s[i])) i++;
            std::string val;
            if (i < s.size() && s[i] == '=') {
                i++;
                while (i < s.size() && std::isspace((unsigned char)s[i])) i++;
                if (i >= s.size()) return false;
                char q = s[i];
                if (q == '"' || q == '\'') {
                    size_t e = s.find(q, i + 1);
                    if (e == std::string::npos) return false;
                    val = decodeEntities(s.substr(i + 1, e - i - 1));
                    i = e + 1;
                } else {
                    size_t vs = i;
                    while (i < s.size() && !std::isspace((unsigned char)s[i]) && s[i] != '>') i++;
                    val = s.substr(vs, i - vs);
                }
            }
            if (!name.empty()) n.attrs.push_back({name, val});
        }
        // content
        for (;;) {
            if (i >= s.size()) return false;
            if (s.compare(i, 2, "</") == 0) { i = s.find('>', i); if (i == std::string::npos) return false; i++; return true; }
            if (s.compare(i, 9, "<![CDATA[") == 0) {
                size_t e = s.find("]]>", i);
                if (e == std::string::npos) return false;
                n.text += s.substr(i + 9, e - i - 9);
                i = e + 3;
                continue;
            }
            if (s.compare(i, 4, "<!--") == 0 || s.compare(i, 2, "<?") == 0) { skipMisc(); continue; }
            if (s[i] == '<') {
                n.kids.emplace_back();
                if (!element(n.kids.back(), depth + 1)) return false;
                continue;
            }
            size_t e = s.find('<', i);
            if (e == std::string::npos) e = s.size();
            n.text += decodeEntities(s.substr(i, e - i));
            i = e;
        }
    }

    bool parse(XNode& root) {
        if (s.compare(0, 3, "\xEF\xBB\xBF") == 0) i = 3;
        for (;;) {
            while (i < s.size() && std::isspace((unsigned char)s[i])) i++;
            size_t before = i;
            skipMisc();
            if (i == before) break;
        }
        return i < s.size() && element(root, 0);
    }
};

// ===========================================================================
// SVG
// ===========================================================================

std::string trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && std::isspace((unsigned char)s[a])) a++;
    while (b > a && std::isspace((unsigned char)s[b - 1])) b--;
    return s.substr(a, b - a);
}

std::string lower(std::string s) {
    for (auto& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

// numbers in a list: "1.5.5-2e3,4" -> 1.5 .5 -2e3 4
std::vector<float> numbers(const std::string& s) {
    std::vector<float> v;
    const char* p = s.c_str();
    while (*p) {
        if (std::isdigit((unsigned char)*p) || *p == '-' || *p == '+' || *p == '.') {
            char* e = nullptr;
            float f = std::strtof(p, &e);
            if (e == p) { p++; continue; }
            v.push_back(f);
            p = e;
        } else p++;
    }
    return v;
}

float num(const std::string& s, float def = 0) {
    if (s.empty()) return def;
    char* e = nullptr;
    float f = std::strtof(s.c_str(), &e);
    return e == s.c_str() ? def : f;
}

struct Mat {
    float a = 1, b = 0, c = 0, d = 1, e = 0, f = 0;
    Vec2 ap(Vec2 p) const { return {a * p.x + c * p.y + e, b * p.x + d * p.y + f}; }
    Mat operator*(const Mat& o) const {
        Mat r;
        r.a = a * o.a + c * o.b; r.b = b * o.a + d * o.b;
        r.c = a * o.c + c * o.d; r.d = b * o.c + d * o.d;
        r.e = a * o.e + c * o.f + e; r.f = b * o.e + d * o.f + f;
        return r;
    }
    float scale() const { return std::sqrt(std::fabs(a * d - b * c)); }
    bool axisAligned() const { return std::fabs(b) < 1e-4f * scale() && std::fabs(c) < 1e-4f * scale(); }
    bool uniform() const {  // a rotation/uniform scale (circles stay circles)
        float s = scale();
        return std::fabs(std::hypot(a, b) - s) < 1e-3f * s && std::fabs(std::hypot(c, d) - s) < 1e-3f * s && std::fabs(a * c + b * d) < 1e-3f * s * s;
    }
};

Mat parseTransform(const std::string& t) {
    Mat m;
    size_t i = 0;
    while (i < t.size()) {
        size_t open = t.find('(', i);
        if (open == std::string::npos) break;
        size_t close = t.find(')', open);
        if (close == std::string::npos) break;
        std::string name = trim(t.substr(i, open - i));
        while (!name.empty() && (name[0] == ',' || std::isspace((unsigned char)name[0]))) name.erase(0, 1);
        std::vector<float> a = numbers(t.substr(open + 1, close - open - 1));
        Mat o;
        if (name == "matrix" && a.size() >= 6) { o.a = a[0]; o.b = a[1]; o.c = a[2]; o.d = a[3]; o.e = a[4]; o.f = a[5]; }
        else if (name == "translate" && !a.empty()) { o.e = a[0]; o.f = a.size() > 1 ? a[1] : 0; }
        else if (name == "scale" && !a.empty()) { o.a = a[0]; o.d = a.size() > 1 ? a[1] : a[0]; }
        else if (name == "rotate" && !a.empty()) {
            float r = a[0] * (float)M_PI / 180, cs = std::cos(r), sn = std::sin(r);
            o.a = cs; o.b = sn; o.c = -sn; o.d = cs;
            if (a.size() >= 3) {
                Mat t1, t2;
                t1.e = a[1]; t1.f = a[2];
                t2.e = -a[1]; t2.f = -a[2];
                o = t1 * o * t2;
            }
        } else if (name == "skewX" && !a.empty()) o.c = std::tan(a[0] * (float)M_PI / 180);
        else if (name == "skewY" && !a.empty()) o.b = std::tan(a[0] * (float)M_PI / 180);
        m = m * o;
        i = close + 1;
    }
    return m;
}

bool parseColorStr(const std::string& in, uint32_t& out) {
    std::string s = lower(trim(in));
    if (s.empty()) return false;
    if (s[0] == '#') {
        std::string h = s.substr(1);
        if (h.size() == 3) h = {h[0], h[0], h[1], h[1], h[2], h[2]};
        if (h.size() != 6) return false;
        unsigned v = (unsigned)std::strtoul(h.c_str(), nullptr, 16);
        out = rgba((int)(v >> 16) & 255, (int)(v >> 8) & 255, (int)v & 255);
        return true;
    }
    if (s.compare(0, 4, "rgb(") == 0 || s.compare(0, 5, "rgba(") == 0) {
        std::vector<float> n = numbers(s.substr(s.find('(')));
        if (n.size() < 3) return false;
        bool pct = s.find('%') != std::string::npos;
        auto ch = [&](float v) { return std::clamp((int)std::lround(pct ? v * 2.55f : v), 0, 255); };
        out = rgba(ch(n[0]), ch(n[1]), ch(n[2]));
        return true;
    }
    static const std::map<std::string, uint32_t> named = {
        {"black", rgba(0, 0, 0)}, {"white", rgba(255, 255, 255)}, {"red", rgba(255, 0, 0)}, {"green", rgba(0, 128, 0)},
        {"blue", rgba(0, 0, 255)}, {"yellow", rgba(255, 255, 0)}, {"gray", rgba(128, 128, 128)}, {"grey", rgba(128, 128, 128)},
        {"silver", rgba(192, 192, 192)}, {"maroon", rgba(128, 0, 0)}, {"purple", rgba(128, 0, 128)}, {"fuchsia", rgba(255, 0, 255)},
        {"magenta", rgba(255, 0, 255)}, {"lime", rgba(0, 255, 0)}, {"olive", rgba(128, 128, 0)}, {"navy", rgba(0, 0, 128)},
        {"teal", rgba(0, 128, 128)}, {"aqua", rgba(0, 255, 255)}, {"cyan", rgba(0, 255, 255)}, {"orange", rgba(255, 165, 0)},
        {"brown", rgba(165, 42, 42)}, {"pink", rgba(255, 192, 203)}, {"gold", rgba(255, 215, 0)}, {"darkgray", rgba(169, 169, 169)},
        {"darkgrey", rgba(169, 169, 169)}, {"lightgray", rgba(211, 211, 211)}, {"lightgrey", rgba(211, 211, 211)},
        {"dimgray", rgba(105, 105, 105)}, {"darkgreen", rgba(0, 100, 0)}, {"darkred", rgba(139, 0, 0)}, {"darkblue", rgba(0, 0, 139)},
        {"whitesmoke", rgba(245, 245, 245)}, {"ivory", rgba(255, 255, 240)}, {"beige", rgba(245, 245, 220)}, {"tan", rgba(210, 180, 140)},
        {"khaki", rgba(240, 230, 140)}, {"chocolate", rgba(210, 105, 30)}, {"crimson", rgba(220, 20, 60)}, {"goldenrod", rgba(218, 165, 32)},
        {"darkgoldenrod", rgba(184, 134, 11)}, {"gainsboro", rgba(220, 220, 220)}, {"lightblue", rgba(173, 216, 230)},
        {"darkslategray", rgba(47, 79, 79)}, {"slategray", rgba(112, 128, 144)}, {"sienna", rgba(160, 82, 45)}};
    auto it = named.find(s);
    if (it == named.end()) return false;
    out = it->second;
    return true;
}

struct Style {
    std::string fill = "#000000", stroke = "none";
    float fillOp = 1, strokeOp = 1, op = 1, sw = 1, fontSize = 16;
    std::string anchor = "start", fillRule = "nonzero";
    bool hidden = false;
};

struct CssRule { std::string sel; std::vector<std::pair<std::string, std::string>> decls; };

std::vector<std::pair<std::string, std::string>> parseDecls(const std::string& s) {
    std::vector<std::pair<std::string, std::string>> out;
    size_t i = 0;
    while (i < s.size()) {
        size_t semi = s.find(';', i);
        if (semi == std::string::npos) semi = s.size();
        std::string d = s.substr(i, semi - i);
        size_t colon = d.find(':');
        if (colon != std::string::npos) out.push_back({lower(trim(d.substr(0, colon))), trim(d.substr(colon + 1))});
        i = semi + 1;
    }
    return out;
}

struct SvgConv {
    std::vector<Prim> out;
    std::vector<std::string>* warnings = nullptr;
    std::set<std::string> wanted;
    std::map<std::string, std::pair<Vec2, Vec2>> box;  // id -> min, max
    std::vector<std::string> active;  // wanted ids being drawn (their bounds grow)
    std::map<std::string, const XNode*> byId;
    std::map<std::string, uint32_t> gradient;  // id -> average colour (with alpha)
    std::vector<CssRule> css;
    int images = 0, useDepth = 0;

    void index(const XNode& n) {
        std::string id = n.attr("id");
        if (!id.empty()) byId[id] = &n;
        std::string t = n.local();
        if (t == "style") {
            std::string txt = n.allText();
            size_t i = 0;
            for (;;) {
                size_t c0 = txt.find("/*", i);
                if (c0 == std::string::npos) break;
                size_t c1 = txt.find("*/", c0);
                txt.erase(c0, c1 == std::string::npos ? std::string::npos : c1 + 2 - c0);
            }
            while (i < txt.size()) {
                size_t open = txt.find('{', i);
                if (open == std::string::npos) break;
                size_t close = txt.find('}', open);
                if (close == std::string::npos) break;
                auto decls = parseDecls(txt.substr(open + 1, close - open - 1));
                std::string sels = txt.substr(i, open - i);
                size_t j = 0;
                while (j <= sels.size()) {
                    size_t comma = sels.find(',', j);
                    if (comma == std::string::npos) comma = sels.size();
                    std::string sel = trim(sels.substr(j, comma - j));
                    if (!sel.empty()) css.push_back({sel, decls});
                    j = comma + 1;
                }
                i = close + 1;
            }
        }
        for (auto& k : n.kids) index(k);
    }

    // stops of a gradient, following href to the one that defines them
    void stops(const XNode& g, std::vector<uint32_t>& cols, int depth) {
        for (auto& k : g.kids) {
            if (k.local() != "stop") continue;
            std::string c = k.attr("stop-color"), o = k.attr("stop-opacity");
            for (auto& d : parseDecls(k.attr("style"))) {
                if (d.first == "stop-color") c = d.second;
                if (d.first == "stop-opacity") o = d.second;
            }
            uint32_t col;
            if (!parseColorStr(c.empty() ? "black" : c, col)) col = rgba(128, 128, 128);
            cols.push_back(setAlpha(col, (int)std::lround(255 * std::clamp(num(o, 1), 0.f, 1.f))));
        }
        if (cols.empty() && depth < 8) {
            std::string href = g.attr("href");
            if (href.size() > 1 && href[0] == '#') {
                auto it = byId.find(href.substr(1));
                if (it != byId.end()) stops(*it->second, cols, depth + 1);
            }
        }
    }

    void gradients() {
        for (auto& kv : byId) {
            std::string t = kv.second->local();
            if (t != "linearGradient" && t != "radialGradient") continue;
            std::vector<uint32_t> cols;
            stops(*kv.second, cols, 0);
            if (cols.empty()) continue;
            float r = 0, g = 0, b = 0, a = 0;
            for (uint32_t c : cols) { r += (float)((c >> 24) & 255); g += (float)((c >> 16) & 255); b += (float)((c >> 8) & 255); a += (float)(c & 255); }
            float n = (float)cols.size();
            gradient[kv.first] = rgba((int)(r / n), (int)(g / n), (int)(b / n), (int)(a / n));
        }
    }

    bool matches(const std::string& sel, const XNode& n) const {
        // simple selectors only: tag, .class, #id, tag.class
        if (sel.find_first_of(" >+~:[") != std::string::npos) return false;
        std::string s = sel;
        std::string tag, cls, id;
        size_t dot = s.find('.'), hash = s.find('#');
        if (hash != std::string::npos) { id = s.substr(hash + 1); s = s.substr(0, hash); }
        if (dot != std::string::npos && dot < s.size()) { cls = s.substr(dot + 1); s = s.substr(0, dot); }
        tag = s;
        if (!tag.empty() && tag != "*" && tag != n.local()) return false;
        if (!id.empty() && n.attr("id") != id) return false;
        if (!cls.empty()) {
            std::string classes = " " + n.attr("class") + " ";
            for (auto& c : classes) if (std::isspace((unsigned char)c)) c = ' ';
            size_t p = 0;
            std::string want = cls;
            while (p <= want.size()) {  // .a.b needs both
                size_t q = want.find('.', p);
                if (q == std::string::npos) q = want.size();
                if (classes.find(" " + want.substr(p, q - p) + " ") == std::string::npos) return false;
                p = q + 1;
            }
        }
        return !tag.empty() || !cls.empty() || !id.empty();
    }

    void apply(Style& st, const std::string& k, const std::string& v, float& ownOpacity) {
        if (k == "fill") st.fill = v;
        else if (k == "stroke") st.stroke = v;
        else if (k == "fill-opacity") st.fillOp = std::clamp(num(v, 1), 0.f, 1.f);
        else if (k == "stroke-opacity") st.strokeOp = std::clamp(num(v, 1), 0.f, 1.f);
        else if (k == "opacity") ownOpacity = std::clamp(num(v, 1), 0.f, 1.f);
        else if (k == "stroke-width") st.sw = std::max(0.f, num(v, 1));
        else if (k == "font-size") st.fontSize = num(v, st.fontSize);
        else if (k == "text-anchor") st.anchor = trim(v);
        else if (k == "fill-rule") st.fillRule = trim(v);
        else if (k == "display" && trim(v) == "none") st.hidden = true;
        else if (k == "visibility" && (trim(v) == "hidden" || trim(v) == "collapse")) st.hidden = true;
        else if (k == "font") {  // "bold 12px Arial"
            for (auto& f : numbers(v)) { if (f > 0) st.fontSize = f; break; }
        }
    }

    Style styleOf(const XNode& n, const Style& parent) {
        Style st = parent;
        float own = 1;
        static const char* props[] = {"fill", "stroke", "fill-opacity", "stroke-opacity", "opacity", "stroke-width", "font-size",
                                      "text-anchor", "fill-rule", "display", "visibility"};
        for (const char* p : props) if (const std::string* v = n.find(p)) apply(st, p, *v, own);
        for (auto& r : css) if (matches(r.sel, n)) for (auto& d : r.decls) apply(st, d.first, d.second, own);
        for (auto& d : parseDecls(n.attr("style"))) apply(st, d.first, d.second, own);
        st.op = parent.op * own;
        return st;
    }

    // paint: false = none
    bool paint(const std::string& spec, float opacity, uint32_t& col) {
        std::string s = trim(spec);
        if (s.empty() || s == "none" || s == "transparent") return false;
        if (s.compare(0, 4, "url(") == 0) {
            size_t h = s.find('#'), e = s.find(')');
            std::string id = h == std::string::npos ? "" : s.substr(h + 1, e == std::string::npos ? std::string::npos : e - h - 1);
            auto it = gradient.find(trim(id));
            if (it == gradient.end()) {
                // fallback colour after the url, as in "url(#g) #ccc"
                if (e != std::string::npos && parseColorStr(s.substr(e + 1), col)) { col = setAlpha(col, (int)(255 * opacity)); return true; }
                col = setAlpha(rgba(150, 150, 150), (int)(255 * opacity));
                return true;
            }
            col = setAlpha(it->second, (int)((float)(it->second & 255) * opacity));
            return (col & 255) > 0;
        }
        if (s == "currentcolor") s = "black";
        if (!parseColorStr(s, col)) col = rgba(128, 128, 128);
        col = setAlpha(col, (int)std::lround(255 * opacity));
        return (col & 255) > 0;
    }

    void grow(Vec2 p) {  // (Rect::united ignores empty rects, so keep corners)
        for (auto& id : active) {
            auto it = box.find(id);
            if (it == box.end()) box[id] = {p, p};
            else {
                it->second.first = {std::min(it->second.first.x, p.x), std::min(it->second.first.y, p.y)};
                it->second.second = {std::max(it->second.second.x, p.x), std::max(it->second.second.y, p.y)};
            }
        }
    }

    // ---- geometry ----
    using Ring = std::vector<Vec2>;
    struct Shape { std::vector<Ring> rings; std::vector<bool> closed; };

    static int curveSteps(float lenMils) { return std::clamp((int)std::ceil(lenMils / 12.f), 2, 24); }

    void arcTo(Ring& r, Vec2 p0, float rx, float ry, float phi, bool large, bool sweep, Vec2 p1, float sc) {
        if (rx == 0 || ry == 0) { r.push_back(p1); return; }
        rx = std::fabs(rx); ry = std::fabs(ry);
        float cp = std::cos(phi), sp = std::sin(phi);
        float dx = (p0.x - p1.x) / 2, dy = (p0.y - p1.y) / 2;
        float x1 = cp * dx + sp * dy, y1 = -sp * dx + cp * dy;
        float lam = x1 * x1 / (rx * rx) + y1 * y1 / (ry * ry);
        if (lam > 1) { float s = std::sqrt(lam); rx *= s; ry *= s; }
        float num_ = rx * rx * ry * ry - rx * rx * y1 * y1 - ry * ry * x1 * x1;
        float den = rx * rx * y1 * y1 + ry * ry * x1 * x1;
        float co = den > 0 ? std::sqrt(std::max(0.f, num_ / den)) : 0;
        if (large == sweep) co = -co;
        float cx1 = co * rx * y1 / ry, cy1 = -co * ry * x1 / rx;
        Vec2 c((cp * cx1 - sp * cy1) + (p0.x + p1.x) / 2, (sp * cx1 + cp * cy1) + (p0.y + p1.y) / 2);
        auto ang = [](float ux, float uy, float vx, float vy) {
            float a = std::atan2(ux * vy - uy * vx, ux * vx + uy * vy);
            return a;
        };
        float t1 = ang(1, 0, (x1 - cx1) / rx, (y1 - cy1) / ry);
        float dt = ang((x1 - cx1) / rx, (y1 - cy1) / ry, (-x1 - cx1) / rx, (-y1 - cy1) / ry);
        if (!sweep && dt > 0) dt -= 2 * (float)M_PI;
        if (sweep && dt < 0) dt += 2 * (float)M_PI;
        int n = curveSteps(std::fabs(dt) * std::max(rx, ry) * sc) + 2;
        for (int i = 1; i <= n; i++) {
            float t = t1 + dt * (float)i / (float)n;
            float ex = rx * std::cos(t), ey = ry * std::sin(t);
            r.push_back(i == n ? p1 : Vec2(cp * ex - sp * ey + c.x, sp * ex + cp * ey + c.y));
        }
    }

    Shape pathShape(const std::string& d, float sc) {
        Shape sh;
        Ring cur;
        bool curClosed = false;
        Vec2 p, start, lastCtl;
        char prevCmd = 0;
        size_t i = 0;
        auto skip = [&]() { while (i < d.size() && (std::isspace((unsigned char)d[i]) || d[i] == ',')) i++; };
        auto number = [&](float& v) -> bool {
            skip();
            if (i >= d.size()) return false;
            const char* s0 = d.c_str() + i;
            char* e = nullptr;
            v = std::strtof(s0, &e);
            if (e == s0) return false;
            i += (size_t)(e - s0);
            return true;
        };
        auto flag = [&](bool& f) -> bool {
            skip();
            if (i >= d.size() || (d[i] != '0' && d[i] != '1')) return false;
            f = d[i] == '1';
            i++;
            return true;
        };
        float a[7];
        auto readN = [&](int k) { for (int j = 0; j < k; j++) if (!number(a[j])) return false; return true; };
        auto flush = [&]() {
            if (cur.size() >= 2) { sh.rings.push_back(cur); sh.closed.push_back(curClosed); }
            cur.clear();
            curClosed = false;
        };
        char cmd = 0;
        while (i < d.size()) {
            skip();
            if (i >= d.size()) break;
            if (std::isalpha((unsigned char)d[i]) && d[i] != 'e' && d[i] != 'E') cmd = d[i++];
            else if (!cmd) break;
            bool rel = std::islower((unsigned char)cmd) != 0;
            char C = (char)std::toupper((unsigned char)cmd);
            Vec2 base = rel ? p : Vec2();
            if (C == 'Z') {
                if (!cur.empty()) { curClosed = true; p = start; flush(); }
                prevCmd = 'Z';
                cmd = 0;
                continue;
            }
            if (C == 'M') {
                if (!number(a[0]) || !number(a[1])) break;
                flush();
                p = base + Vec2(a[0], a[1]);
                start = p;
                cur.push_back(p);
                cmd = rel ? 'l' : 'L';  // further pairs are lines
                prevCmd = 'M';
                continue;
            }
            if (cur.empty()) cur.push_back(p);
            if (C == 'L') {
                if (!number(a[0]) || !number(a[1])) break;
                p = base + Vec2(a[0], a[1]);
                cur.push_back(p);
            } else if (C == 'H') {
                if (!number(a[0])) break;
                p.x = (rel ? p.x : 0) + a[0];
                cur.push_back(p);
            } else if (C == 'V') {
                if (!number(a[0])) break;
                p.y = (rel ? p.y : 0) + a[0];
                cur.push_back(p);
            } else if (C == 'C' || C == 'S') {
                Vec2 c1, c2, e;
                if (C == 'C') {
                    if (!readN(6)) break;
                    c1 = base + Vec2(a[0], a[1]); c2 = base + Vec2(a[2], a[3]); e = base + Vec2(a[4], a[5]);
                } else {
                    if (!readN(4)) break;
                    c1 = (prevCmd == 'C' || prevCmd == 'S') ? p * 2 - lastCtl : p;
                    c2 = base + Vec2(a[0], a[1]); e = base + Vec2(a[2], a[3]);
                }
                float l = (dist(p, c1) + dist(c1, c2) + dist(c2, e)) * sc;
                int n = curveSteps(l);
                for (int k = 1; k <= n; k++) {
                    float t = (float)k / (float)n, u = 1 - t;
                    cur.push_back(p * (u * u * u) + c1 * (3 * u * u * t) + c2 * (3 * u * t * t) + e * (t * t * t));
                }
                lastCtl = c2;
                p = e;
            } else if (C == 'Q' || C == 'T') {
                Vec2 c1, e;
                if (C == 'Q') {
                    if (!readN(4)) break;
                    c1 = base + Vec2(a[0], a[1]); e = base + Vec2(a[2], a[3]);
                } else {
                    if (!readN(2)) break;
                    c1 = (prevCmd == 'Q' || prevCmd == 'T') ? p * 2 - lastCtl : p;
                    e = base + Vec2(a[0], a[1]);
                }
                int n = curveSteps((dist(p, c1) + dist(c1, e)) * sc);
                for (int k = 1; k <= n; k++) {
                    float t = (float)k / (float)n, u = 1 - t;
                    cur.push_back(p * (u * u) + c1 * (2 * u * t) + e * (t * t));
                }
                lastCtl = c1;
                p = e;
            } else if (C == 'A') {
                bool large = false, sweep = false;
                if (!number(a[0]) || !number(a[1]) || !number(a[2]) || !flag(large) || !flag(sweep) || !number(a[3]) || !number(a[4])) break;
                Vec2 e = base + Vec2(a[3], a[4]);
                arcTo(cur, p, a[0], a[1], a[2] * (float)M_PI / 180, large, sweep, e, sc);
                p = e;
            } else {
                break;  // unknown command
            }
            prevCmd = C;
        }
        flush();
        return sh;
    }

    static Ring ellipseRing(Vec2 c, float rx, float ry, float sc) {
        Ring r;
        int n = std::clamp((int)(std::max(rx, ry) * sc / 6), 16, 64);
        for (int i = 0; i < n; i++) {
            float t = 2 * (float)M_PI * (float)i / (float)n;
            r.push_back(c + Vec2(rx * std::cos(t), ry * std::sin(t)));
        }
        return r;
    }

    // ---- triangulation (rings may nest: holes cut out by even-odd depth) ----
    static float area(const Ring& r) {
        float a = 0;
        for (size_t i = 0; i < r.size(); i++) a += cross(r[i], r[(i + 1) % r.size()]);
        return a / 2;
    }
    static bool inside(const Ring& r, Vec2 p) {
        bool in = false;
        for (size_t i = 0, j = r.size() - 1; i < r.size(); j = i++)
            if ((r[i].y > p.y) != (r[j].y > p.y) && p.x < (r[j].x - r[i].x) * (p.y - r[i].y) / (r[j].y - r[i].y) + r[i].x) in = !in;
        return in;
    }

    static void earClip(const Ring& poly, std::vector<Vec2>& tris) {
        size_t n = poly.size();
        if (n < 3) return;
        std::vector<int> idx(n);
        for (size_t i = 0; i < n; i++) idx[i] = (int)i;
        bool ccw = area(poly) > 0;
        auto convex = [&](Vec2 a, Vec2 b, Vec2 c) { float cr = cross(b - a, c - b); return ccw ? cr > 0 : cr < 0; };
        auto inTri = [&](Vec2 q, Vec2 a, Vec2 b, Vec2 c) {
            float d1 = cross(b - a, q - a), d2 = cross(c - b, q - b), d3 = cross(a - c, q - c);
            return ccw ? (d1 > 0 && d2 > 0 && d3 > 0) : (d1 < 0 && d2 < 0 && d3 < 0);
        };
        size_t i = 0, stall = 0;
        while (idx.size() > 3) {
            size_t m = idx.size();
            size_t ia = (i + m - 1) % m, ib = i % m, ic = (i + 1) % m;
            Vec2 a = poly[(size_t)idx[ia]], b = poly[(size_t)idx[ib]], c = poly[(size_t)idx[ic]];
            bool ear = convex(a, b, c);
            if (ear) {
                for (size_t k = 0; k < m && ear; k++) {
                    if (k == ia || k == ib || k == ic) continue;
                    Vec2 q = poly[(size_t)idx[k]];
                    if (q == a || q == b || q == c) continue;
                    if (inTri(q, a, b, c)) ear = false;
                }
            }
            // degenerate (collinear) corners are dropped without a triangle
            bool flat = std::fabs(cross(b - a, c - b)) < 1e-6f;
            if (ear || flat || stall > m) {
                if (!flat) { tris.push_back(a); tris.push_back(b); tris.push_back(c); }
                idx.erase(idx.begin() + (long)ib);
                stall = 0;
                i = ib == 0 ? 0 : ib - 1;
            } else {
                i = (i + 1) % m;
                stall++;
            }
        }
        if (idx.size() == 3) {
            tris.push_back(poly[(size_t)idx[0]]);
            tris.push_back(poly[(size_t)idx[1]]);
            tris.push_back(poly[(size_t)idx[2]]);
        }
    }

    static void triangulate(std::vector<Ring> rings, std::vector<Vec2>& tris) {
        // clean: no repeated points, no closing duplicate, no slivers
        std::vector<Ring> rs;
        for (auto& r : rings) {
            Ring c;
            for (auto& q : r) if (c.empty() || dist(c.back(), q) > 0.01f) c.push_back(q);
            while (c.size() > 1 && dist(c.front(), c.back()) <= 0.01f) c.pop_back();
            if (c.size() >= 3 && std::fabs(area(c)) > 0.01f) rs.push_back(c);
        }
        size_t n = rs.size();
        std::vector<int> depth(n, 0), parent(n, -1);
        std::vector<float> ar(n);
        for (size_t i = 0; i < n; i++) ar[i] = std::fabs(area(rs[i]));
        for (size_t i = 0; i < n; i++)
            for (size_t j = 0; j < n; j++)
                if (i != j && ar[j] > ar[i] && inside(rs[j], rs[i][0])) depth[i]++;
        for (size_t i = 0; i < n; i++) {
            if (depth[i] % 2 == 0) continue;
            float best = 1e30f;
            for (size_t j = 0; j < n; j++)
                if (depth[j] == depth[i] - 1 && ar[j] > ar[i] && ar[j] < best && inside(rs[j], rs[i][0])) { best = ar[j]; parent[i] = (int)j; }
        }
        for (size_t o = 0; o < n; o++) {
            if (depth[o] % 2) continue;
            Ring poly = rs[o];
            if (area(poly) < 0) std::reverse(poly.begin(), poly.end());
            std::vector<Ring> holes;
            for (size_t h = 0; h < n; h++) if (parent[h] == (int)o) {
                Ring r = rs[h];
                if (area(r) > 0) std::reverse(r.begin(), r.end());
                holes.push_back(r);
            }
            // bridge holes into the outline, rightmost hole first
            std::sort(holes.begin(), holes.end(), [](const Ring& a, const Ring& b) {
                float ma = -1e30f, mb = -1e30f;
                for (auto& q : a) ma = std::max(ma, q.x);
                for (auto& q : b) mb = std::max(mb, q.x);
                return ma > mb;
            });
            for (auto& h : holes) {
                size_t hv = 0;
                for (size_t k = 1; k < h.size(); k++) if (h[k].x > h[hv].x) hv = k;
                Vec2 hp = h[hv];
                size_t ov = 0;
                float bd = 1e30f;
                for (size_t k = 0; k < poly.size(); k++) {
                    Vec2 q = poly[k];
                    float d = dist(q, hp) + (q.x < hp.x ? 1e6f : 0);  // prefer the right side
                    // the bridge must not cross the outline
                    if (d < bd) {
                        bool crosses = false;
                        for (size_t e = 0; e < poly.size() && !crosses; e++) {
                            Vec2 a = poly[e], b = poly[(e + 1) % poly.size()];
                            if (a == q || b == q) continue;
                            if (segsIntersect(hp, q, a, b)) crosses = true;
                        }
                        if (!crosses) { bd = d; ov = k; }
                    }
                }
                Ring merged(poly.begin(), poly.begin() + (long)ov + 1);
                for (size_t k = 0; k <= h.size(); k++) merged.push_back(h[(hv + k) % h.size()]);
                merged.push_back(poly[ov]);
                merged.insert(merged.end(), poly.begin() + (long)ov + 1, poly.end());
                poly.swap(merged);
            }
            earClip(poly, tris);
        }
    }

    void emitFill(const std::vector<Ring>& rings, uint32_t col) {
        std::vector<Vec2> tris;
        triangulate(rings, tris);
        if (tris.empty()) return;
        if (!out.empty() && out.back().kind == Prim::MESH && out.back().fill == col) {
            out.back().pts.insert(out.back().pts.end(), tris.begin(), tris.end());
            return;
        }
        Prim p;
        p.kind = Prim::MESH;
        p.fill = col;
        p.pts = std::move(tris);
        out.push_back(std::move(p));
    }

    void emitStroke(const Shape& sh, uint32_t col, float w) {
        for (size_t k = 0; k < sh.rings.size(); k++) {
            Prim p;
            p.kind = Prim::POLY;
            p.stroke = col;
            p.w = std::max(w, 0.5f);
            p.pts = sh.rings[k];
            if (sh.closed[k] && p.pts.size() > 2) p.pts.push_back(p.pts.front());
            out.push_back(std::move(p));
        }
    }

    // Draws a shape given in user units; `m` maps to mils.
    void drawShape(Shape sh, const Mat& m, const Style& st, bool draw) {
        for (auto& r : sh.rings) for (auto& q : r) { q = m.ap(q); grow(q); }
        if (!draw || st.hidden) return;
        uint32_t col;
        if (paint(st.fill, st.fillOp * st.op, col)) {
            std::vector<Ring> closed;
            for (auto& r : sh.rings) if (r.size() >= 3) closed.push_back(r);
            emitFill(closed, col);
        }
        if (paint(st.stroke, st.strokeOp * st.op, col) && st.sw > 0) emitStroke(sh, col, st.sw * m.scale());
    }

    void node(const XNode& n, const Mat& parentM, const Style& parentSt, bool draw) {
        std::string t = n.local();
        if (t == "defs" || t == "style" || t == "title" || t == "desc" || t == "metadata" || t == "clipPath" || t == "mask" ||
            t == "pattern" || t == "marker" || t == "symbol" || t == "linearGradient" || t == "radialGradient" || t == "filter" ||
            t == "foreignObject" || t == "script")
            return;
        Style st = styleOf(n, parentSt);
        bool drawHere = draw && !st.hidden;
        Mat m = parentM;
        if (const std::string* tr = n.find("transform")) m = parentM * parseTransform(*tr);
        std::string id = n.attr("id");
        bool track = !id.empty() && wanted.count(id);
        if (track) active.push_back(id);
        float sc = m.scale();

        if (t == "g" || t == "svg" || t == "switch" || t == "a") {
            Mat inner = m;
            if (t == "svg" && &n != rootNode) {  // nested <svg x y>
                inner = m * parseTransform("translate(" + n.attr("x", "0") + "," + n.attr("y", "0") + ")");
            }
            for (auto& k : n.kids) node(k, inner, st, drawHere);
        } else if (t == "use") {
            std::string href = n.attr("href");
            auto it = href.size() > 1 ? byId.find(href.substr(1)) : byId.end();
            if (it != byId.end() && useDepth < 8) {
                useDepth++;
                Mat um = m * parseTransform("translate(" + n.attr("x", "0") + "," + n.attr("y", "0") + ")");
                const XNode& ref = *it->second;
                if (ref.local() == "symbol") for (auto& k : ref.kids) node(k, um, st, drawHere);
                else node(ref, um, st, drawHere);
                useDepth--;
            }
        } else if (t == "rect") {
            float x = num(n.attr("x")), y = num(n.attr("y")), w = num(n.attr("width")), h = num(n.attr("height"));
            float rx = num(n.attr("rx"), -1), ry = num(n.attr("ry"), -1);
            if (rx < 0) rx = ry < 0 ? 0 : ry;
            if (ry < 0) ry = rx;
            rx = std::min(rx, w / 2); ry = std::min(ry, h / 2);
            if (w > 0 && h > 0) {
                if (m.axisAligned() && std::fabs(rx - ry) < 1e-3f) {
                    Vec2 a = m.ap({x, y}), b = m.ap({x + w, y + h});
                    grow(a); grow(b);
                    if (drawHere) {
                        uint32_t fc = 0, sc2 = 0;
                        bool f = paint(st.fill, st.fillOp * st.op, fc), s = paint(st.stroke, st.strokeOp * st.op, sc2) && st.sw > 0;
                        if (f || s) {
                            Prim p;
                            p.kind = Prim::RECT;
                            p.a = {std::min(a.x, b.x), std::min(a.y, b.y)};
                            p.b = {std::max(a.x, b.x), std::max(a.y, b.y)};
                            p.r = rx * sc;
                            p.fill = f ? fc : 0;
                            p.stroke = s ? sc2 : 0;
                            p.w = s ? st.sw * sc : 0;
                            out.push_back(p);
                        }
                    }
                } else {
                    Shape sh;
                    Ring r;
                    if (rx <= 0) r = {{x, y}, {x + w, y}, {x + w, y + h}, {x, y + h}};
                    else {
                        auto corner = [&](Vec2 c, float a0) {
                            for (int k = 0; k <= 6; k++) {
                                float a = a0 + (float)M_PI / 2 * (float)k / 6;
                                r.push_back(c + Vec2(rx * std::cos(a), ry * std::sin(a)));
                            }
                        };
                        corner({x + w - rx, y + ry}, -(float)M_PI / 2);
                        corner({x + w - rx, y + h - ry}, 0);
                        corner({x + rx, y + h - ry}, (float)M_PI / 2);
                        corner({x + rx, y + ry}, (float)M_PI);
                    }
                    sh.rings.push_back(r);
                    sh.closed.push_back(true);
                    drawShape(sh, m, st, drawHere);
                }
            }
        } else if (t == "circle" || t == "ellipse") {
            Vec2 c(num(n.attr("cx")), num(n.attr("cy")));
            float rx = t == "circle" ? num(n.attr("r")) : num(n.attr("rx")), ry = t == "circle" ? rx : num(n.attr("ry"));
            if (rx > 0 && ry > 0) {
                if (std::fabs(rx - ry) < 1e-4f && m.uniform()) {
                    Vec2 cc = m.ap(c);
                    float r = rx * sc;
                    grow(cc - Vec2(r, r)); grow(cc + Vec2(r, r));
                    if (drawHere) {
                        uint32_t fc = 0, sc2 = 0;
                        bool f = paint(st.fill, st.fillOp * st.op, fc), s = paint(st.stroke, st.strokeOp * st.op, sc2) && st.sw > 0;
                        if (f || s) {
                            Prim p;
                            p.kind = Prim::CIRCLE;
                            p.a = cc;
                            p.r = r;
                            p.fill = f ? fc : 0;
                            p.stroke = s ? sc2 : 0;
                            p.w = s ? st.sw * sc : 0;
                            out.push_back(p);
                        }
                    }
                } else {
                    Shape sh;
                    sh.rings.push_back(ellipseRing(c, rx, ry, sc));
                    sh.closed.push_back(true);
                    drawShape(sh, m, st, drawHere);
                }
            }
        } else if (t == "line") {
            Shape sh;
            sh.rings.push_back({{num(n.attr("x1")), num(n.attr("y1"))}, {num(n.attr("x2")), num(n.attr("y2"))}});
            sh.closed.push_back(false);
            Style ls = st;
            ls.fill = "none";
            drawShape(sh, m, ls, drawHere);
        } else if (t == "polyline" || t == "polygon") {
            std::vector<float> v = numbers(n.attr("points"));
            Ring r;
            for (size_t k = 0; k + 1 < v.size(); k += 2) r.push_back({v[k], v[k + 1]});
            if (r.size() >= 2) {
                Shape sh;
                sh.rings.push_back(r);
                sh.closed.push_back(t == "polygon");
                drawShape(sh, m, st, drawHere);
            }
        } else if (t == "path") {
            drawShape(pathShape(n.attr("d"), sc), m, st, drawHere);
        } else if (t == "text") {
            text(n, m, st, drawHere);
        } else if (t == "image") {
            images++;
            float x = num(n.attr("x")), y = num(n.attr("y")), w = num(n.attr("width")), h = num(n.attr("height"));
            grow(m.ap({x, y})); grow(m.ap({x + w, y + h}));
        }
        if (track) active.pop_back();
    }

    void text(const XNode& n, const Mat& m, const Style& st, bool draw) {
        std::string s;
        float x = 0, y = 0;
        bool havePos = false;
        Style ts = st;
        auto pos = [&](const XNode& e) {
            std::vector<float> xs = numbers(e.attr("x")), ys = numbers(e.attr("y"));
            if (!xs.empty() || !ys.empty()) {
                if (!xs.empty()) x = xs[0];
                if (!ys.empty()) y = ys[0];
                havePos = true;
            }
        };
        pos(n);
        s = n.text;
        for (auto& k : n.kids) {
            if (k.local() != "tspan") continue;
            if (!havePos || trim(s).empty()) { pos(k); ts = styleOf(k, st); }
            s += k.allText();
        }
        s = trim(s);
        // collapse whitespace
        std::string c;
        for (char ch : s) { if (std::isspace((unsigned char)ch)) { if (!c.empty() && c.back() != ' ') c += ' '; } else c += ch; }
        float size = ts.fontSize * m.scale();
        Vec2 at = m.ap({x, y});
        grow(at);
        if (!draw || ts.hidden || c.empty() || size < 1) return;
        uint32_t col;
        if (!paint(ts.fill, ts.fillOp * ts.op, col)) return;
        Prim p;
        p.kind = Prim::TEXT;
        p.text = c;
        p.size = size;
        p.align = ts.anchor == "middle" ? 1 : ts.anchor == "end" ? 2 : 0;
        // the baseline is given; the app anchors text at its vertical centre
        Vec2 up(-m.c, -m.d);
        up = normalize(up);
        p.a = at + up * (size * 0.35f);
        p.a0 = std::atan2(m.b, m.a) * 180 / (float)M_PI;  // turned text stays turned
        if (std::fabs(p.a0) < 0.5f) p.a0 = 0;
        p.fill = col;
        out.push_back(p);
    }

    const XNode* rootNode = nullptr;
};

// "1.2in" -> mils; unitless/px: Fritzing assumes 90 dpi (72 for Illustrator files)
float lengthMils(const std::string& s, float pxPerInch, bool* hasUnits = nullptr) {
    std::string t = lower(trim(s));
    float v = num(t, 0);
    if (hasUnits) *hasUnits = true;
    if (t.find("in") != std::string::npos) return v * 1000;
    if (t.find("mm") != std::string::npos) return v / 25.4f * 1000;
    if (t.find("cm") != std::string::npos) return v / 2.54f * 1000;
    if (t.find("pt") != std::string::npos) return v / 72 * 1000;
    if (t.find("pc") != std::string::npos) return v / 6 * 1000;
    if (hasUnits) *hasUnits = false;
    return v / pxPerInch * 1000;
}

std::string baseName(const std::string& p) {
    size_t s = p.find_last_of("/\\");
    return s == std::string::npos ? p : p.substr(s + 1);
}

std::string dirName(const std::string& p) {
    size_t s = p.find_last_of("/\\");
    return s == std::string::npos ? std::string(".") : p.substr(0, s);
}

bool endsWithI(const std::string& s, const std::string& suf) {
    return s.size() >= suf.size() && lower(s.substr(s.size() - suf.size())) == lower(suf);
}

std::string stripHtml(const std::string& s) {
    std::string o;
    bool tag = false;
    for (char c : s) {
        if (c == '<') { tag = true; continue; }
        if (c == '>') { tag = false; o += ' '; continue; }
        if (!tag) o += c;
    }
    std::string c;
    for (char ch : decodeEntities(o)) { if (std::isspace((unsigned char)ch)) { if (!c.empty() && c.back() != ' ') c += ' '; } else c += ch; }
    return trim(c);
}

// ---- pin matching ----

std::string normName(const std::string& s) {
    std::string n;
    for (char c : s) if (std::isalnum((unsigned char)c) || c == '+') n += (char)std::toupper((unsigned char)c);
    if (!n.empty() && n[0] == '+') n.erase(0, 1);
    static const std::map<std::string, std::string> alias = {
        {"33V", "3V3"}, {"3V3", "3V3"}, {"VCC33", "3V3"}, {"V33", "3V3"}, {"33", "3V3"},
        {"5V", "5V"}, {"5V0", "5V"}, {"V5", "5V"}, {"VIN", "VIN"}, {"VI", "VIN"},
        {"GND", "GND"}, {"GROUND", "GND"}, {"VSS", "GND"}, {"0V", "GND"}, {"G", "GND"},
        {"RST", "RST"}, {"RESET", "RST"}, {"NRST", "RST"}, {"EN", "EN"}, {"CHPU", "EN"}, {"CHIPPU", "EN"}, {"CHEN", "EN"},
        {"VCC", "VCC"}, {"VDD", "VCC"}};
    auto it = alias.find(n);
    if (it != alias.end()) return it->second;
    // GPIO23 / IO23 / D23 / GP23 / P23 -> #23
    static const char* pre[] = {"GPIO", "IO", "GP", "D", "P"};
    for (const char* p : pre) {
        size_t l = std::strlen(p);
        if (n.size() > l && n.compare(0, l, p) == 0 && std::all_of(n.begin() + (long)l, n.end(), [](char c) { return std::isdigit((unsigned char)c); }))
            return "#" + std::to_string(std::atoi(n.c_str() + l));
    }
    return n;
}

// every name a pin goes by ("D0/RX" -> D0, RX)
std::vector<std::string> pinKeys(const std::string& name, const std::string& id) {
    std::vector<std::string> keys;
    std::string cur;
    auto add = [&](const std::string& s) { std::string k = normName(s); if (!k.empty() && std::find(keys.begin(), keys.end(), k) == keys.end()) keys.push_back(k); };
    for (char c : name + "/") {
        if (c == '/' || c == '|' || c == ',') { if (!cur.empty()) add(cur); cur.clear(); }
        else cur += c;
    }
    if (keys.empty()) add(id);
    return keys;
}

Vec2 rotQ(Vec2 p, int k) {
    switch (((k % 4) + 4) % 4) {
        case 1: return {-p.y, p.x};
        case 2: return {-p.x, -p.y};
        case 3: return {p.y, -p.x};
        default: return p;
    }
}

float median(std::vector<float> v) {
    if (v.empty()) return 0;
    std::sort(v.begin(), v.end());
    return v[v.size() / 2];
}

uint64_t fnv(const std::string& s) {
    uint64_t h = 1469598103934665603ull;
    for (unsigned char c : s) { h ^= c; h *= 1099511628211ull; }
    return h;
}

}  // namespace

// ===========================================================================
// Public API
// ===========================================================================

bool inflateRaw(const std::string& in, std::string& out) {
    Inflater f;
    f.in = (const unsigned char*)in.data();
    f.inLen = in.size();
    f.out = &out;
    return f.run();
}

bool unzipArchive(const std::string& d, std::map<std::string, std::string>& files, std::string* err) {
    if (d.size() < 22) { if (err) *err = "not a zip archive"; return false; }
    size_t eocd = std::string::npos;
    for (size_t i = d.size() - 22 + 1; i-- > 0 && d.size() - i < 70000;)
        if (rd32(d, i) == 0x06054b50) { eocd = i; break; }
    if (eocd == std::string::npos) { if (err) *err = "not a zip archive"; return false; }
    uint32_t count = rd16(d, eocd + 10), cd = rd32(d, eocd + 16);
    size_t p = cd;
    for (uint32_t k = 0; k < count; k++) {
        if (p + 46 > d.size() || rd32(d, p) != 0x02014b50) { if (err) *err = "damaged zip directory"; return false; }
        uint32_t method = rd16(d, p + 10), csize = rd32(d, p + 20), usize = rd32(d, p + 24);
        uint32_t nlen = rd16(d, p + 28), xlen = rd16(d, p + 30), clen = rd16(d, p + 32), off = rd32(d, p + 42);
        if (p + 46 + nlen > d.size()) return false;
        std::string name = d.substr(p + 46, nlen);
        p += 46 + nlen + xlen + clen;
        if (name.empty() || name.back() == '/') continue;
        if ((size_t)off + 30 > d.size() || rd32(d, off) != 0x04034b50) continue;
        size_t data = (size_t)off + 30 + rd16(d, off + 26) + rd16(d, off + 28);
        if (data + csize > d.size() || usize > 64u * 1024 * 1024) continue;
        std::string raw = d.substr(data, csize), outData;
        if (method == 0) outData = raw;
        else if (method == 8) {
            outData.reserve(usize);
            if (!inflateRaw(raw, outData)) { if (err) *err = "could not decompress " + name; return false; }
        } else continue;
        files[name] = outData;
    }
    return true;
}

std::vector<Prim> svgToPrims(const std::string& svg, const std::set<std::string>& ids, std::map<std::string, Rect>& idBounds,
                             std::vector<std::string>* warnings) {
    XNode root;
    XmlReader rd(svg);
    if (!rd.parse(root) || root.local() != "svg") {
        if (warnings) warnings->push_back("the drawing is not a readable SVG file");
        return {};
    }
    SvgConv cv;
    cv.warnings = warnings;
    cv.wanted = ids;
    cv.rootNode = &root;
    cv.index(root);
    cv.gradients();
    float ppi = svg.find("Illustrator") != std::string::npos ? 72.f : 90.f;
    std::vector<float> vb = numbers(root.attr("viewBox"));
    float wM = lengthMils(root.attr("width"), ppi), hM = lengthMils(root.attr("height"), ppi);
    Mat m;
    if (vb.size() >= 4 && vb[2] > 0 && vb[3] > 0) {
        float sx = wM > 0 ? wM / vb[2] : 1000.f / ppi, sy = hM > 0 ? hM / vb[3] : sx;
        if (wM <= 0 && hM > 0) sx = sy;
        m.a = sx; m.d = sy;
        m.e = -vb[0] * sx; m.f = -vb[1] * sy;
    } else {
        m.a = m.d = 1000.f / ppi;
    }
    Style st;
    cv.node(root, m, st, true);
    if (cv.images && warnings) warnings->push_back(std::to_string(cv.images) + " embedded picture(s) left out (only vector drawings are converted)");
    idBounds.clear();
    for (auto& kv : cv.box) idBounds[kv.first] = Rect::fromPoints(kv.second.first, kv.second.second);
    return cv.out;
}

bool parseFritzingPart(const std::map<std::string, std::string>& files, FzPart& fz, std::string* err) {
    const std::string* fzp = nullptr;
    std::string fzpName;
    for (auto& kv : files) if (endsWithI(kv.first, ".fzp")) { fzp = &kv.second; fzpName = kv.first; break; }
    if (!fzp) { if (err) *err = "No Fritzing part description (.fzp) in this file."; return false; }
    XNode mod;
    XmlReader rd(*fzp);
    if (!rd.parse(mod) || mod.local() != "module") { if (err) *err = "The part description (.fzp) could not be read."; return false; }
    fz.moduleId = mod.attr("moduleId");
    auto childText = [&](const char* n) { const XNode* c = mod.child(n); return c ? trim(c->allText()) : std::string(); };
    fz.title = childText("title");
    fz.author = childText("author");
    fz.url = childText("url");
    fz.description = stripHtml(childText("description"));
    std::string label = childText("label");
    if (!label.empty()) fz.label = label;
    if (fz.title.empty()) fz.title = fz.moduleId.empty() ? baseName(fzpName) : fz.moduleId;

    // breadboard artwork
    std::string image;
    if (const XNode* views = mod.child("views"))
        if (const XNode* bv = views->child("breadboardView"))
            if (const XNode* layers = bv->child("layers")) image = layers->attr("image");
    if (image.empty()) { if (err) *err = "This part has no breadboard drawing."; return false; }
    std::string folder = image.find('/') == std::string::npos ? "breadboard" : image.substr(0, image.find('/'));
    std::string file = baseName(image);
    const std::string* svg = nullptr;
    for (auto& kv : files) {  // in a .fzpz: "svg.breadboard.<file>"
        std::string b = baseName(kv.first);
        if (lower(b) == lower("svg." + folder + "." + file) || lower(b) == lower(folder + "." + file)) { svg = &kv.second; break; }
    }
    if (!svg) for (auto& kv : files) if (lower(baseName(kv.first)) == lower(file) || endsWithI(kv.first, "." + file)) { svg = &kv.second; break; }
    if (!svg) { if (err) *err = "The breadboard drawing (" + image + ") is missing from the part."; return false; }

    // connectors
    std::set<std::string> ids;
    std::map<std::string, std::string> svgIdOf;
    if (const XNode* cs = mod.child("connectors")) {
        for (auto& c : cs->kids) {
            if (c.local() != "connector") continue;
            FzConnector fc;
            fc.id = c.attr("id");
            fc.name = c.attr("name", fc.id);
            if (const XNode* d = c.child("description")) fc.description = trim(d->allText());
            if (const XNode* vs = c.child("views"))
                if (const XNode* bv = vs->child("breadboardView"))
                    for (auto& p : bv->kids) {
                        if (p.local() != "p" || p.attr("hybrid") == "yes") continue;
                        std::string sid = p.attr("svgId");
                        if (sid.empty()) continue;
                        if (!svgIdOf.count(fc.id) || p.attr("layer") == "breadboard") svgIdOf[fc.id] = sid;
                    }
            if (svgIdOf.count(fc.id)) ids.insert(svgIdOf[fc.id]);
            if (!fc.id.empty()) fz.conns.push_back(fc);
        }
    }
    if (fz.conns.empty()) { if (err) *err = "This part has no connectors."; return false; }
    if (const XNode* bs = mod.child("buses")) {
        for (auto& b : bs->kids) {
            if (b.local() != "bus") continue;
            std::vector<std::string> m;
            for (auto& nm : b.kids) if (nm.local() == "nodeMember") m.push_back(nm.attr("connectorId"));
            if (m.size() > 1) fz.buses.push_back(m);
        }
    }
    std::map<std::string, Rect> bounds;
    fz.bbGfx = svgToPrims(*svg, ids, bounds, &fz.warnings);
    if (fz.bbGfx.empty()) { if (err) *err = "The breadboard drawing could not be converted."; return false; }
    int missing = 0;
    for (auto& c : fz.conns) {
        auto s = svgIdOf.find(c.id);
        if (s == svgIdOf.end()) { missing++; continue; }
        auto b = bounds.find(s->second);
        if (b == bounds.end()) { missing++; continue; }
        c.bb = b->second.center();
        c.hasBB = true;
    }
    if (missing) fz.warnings.push_back(std::to_string(missing) + " connector(s) have no place in the breadboard drawing");
    return true;
}

bool loadFritzingPart(const std::string& path, FzPart& fz, std::string* err) {
    bool ok = false;
    std::string data = readTextFile(path, &ok);
    if (!ok) { if (err) *err = "Could not read " + path; return false; }
    std::map<std::string, std::string> files;
    if (data.size() >= 4 && data.compare(0, 4, "PK\x03\x04") == 0) {
        if (!unzipArchive(data, files, err)) return false;
    } else {
        // a loose .fzp: its drawing lives in Fritzing's svg/<folder>/breadboard/
        files[baseName(path)] = data;
        XNode mod;
        XmlReader rd(data);
        std::string image;
        if (rd.parse(mod))
            if (const XNode* v = mod.child("views"))
                if (const XNode* bv = v->child("breadboardView"))
                    if (const XNode* l = bv->child("layers")) image = l->attr("image");
        if (!image.empty()) {
            std::string dir = dirName(path);
            const char* roots[] = {"/../svg/core/", "/../svg/contrib/", "/../svg/user/", "/../svg/obsolete/", "/svg/core/", "/svg/", "/"};
            for (const char* r : roots) {
                bool got = false;
                std::string s = readTextFile(dir + r + image, &got);
                if (!got) s = readTextFile(dir + r + baseName(image), &got);
                if (got) { files[baseName(image)] = s; break; }
            }
        }
    }
    fz.file = baseName(path);
    return parseFritzingPart(files, fz, err);
}

PartDef fritzingPartDef(const FzPart& fz) {
    PartDef d;
    std::string id;
    for (char c : fz.moduleId.empty() ? fz.title : fz.moduleId) id += std::isalnum((unsigned char)c) ? (char)std::tolower((unsigned char)c) : '_';
    if (id.size() > 48) { char h[20]; snprintf(h, sizeof h, "%08llx", (unsigned long long)(fnv(id) & 0xffffffffu)); id = id.substr(0, 38) + "_" + h; }
    d.type = "fz_" + id;
    d.title = fz.title;
    d.category = "Custom";
    d.description = fz.description;
    if (!fz.author.empty()) d.description += (d.description.empty() ? "" : " ") + std::string("Fritzing part by ") + fz.author + ".";
    d.description += " Imported from " + fz.file + " — breadboard drawing and connections only (no simulation, no PCB footprint).";
    d.labelPrefix = fz.label;
    d.views = (1u << BB) | (1u << SCH);
    d.gfx[BB] = fz.bbGfx;
    Vec2 lo(1e30f, 1e30f), hi(-1e30f, -1e30f);
    bool any = false;
    for (auto& c : fz.conns) if (c.hasBB) { lo = {std::min(lo.x, c.bb.x), std::min(lo.y, c.bb.y)}; hi = {std::max(hi.x, c.bb.x), std::max(hi.y, c.bb.y)}; any = true; }
    Rect art = any ? Rect::fromPoints(lo, hi) : Rect();
    // connectors without a place in the drawing go in a row underneath
    float rowX = any ? art.x : 0, rowY = (any ? art.b() : 0) + 200;
    // schematic: a box with the pins down both sides
    size_t n = fz.conns.size(), left = (n + 1) / 2, right = n - left;
    float boxW = 600, boxH = (float)std::max(left, right) * 100 + 100;
    for (size_t i = 0; i < n; i++) {
        const FzConnector& c = fz.conns[i];
        PinDef p;
        p.id = c.id;
        p.name = c.name;
        p.pos[BB] = c.hasBB ? c.bb : Vec2(rowX + 100.f * (float)i, rowY);
        bool l = i < left;
        float y = 100.f * (float)(l ? i : i - left) + 100;
        p.pos[SCH] = l ? Vec2(-100, y) : Vec2(boxW + 100, y);
        d.pins.push_back(p);
        Prim ln;
        ln.kind = Prim::LINE;
        ln.a = p.pos[SCH];
        ln.b = l ? Vec2(0, y) : Vec2(boxW, y);
        ln.w = 10;
        ln.stroke = rgba(40, 40, 40);
        d.gfx[SCH].push_back(ln);
        Prim tx;
        tx.kind = Prim::TEXT;
        tx.text = c.name.size() > 10 ? c.name.substr(0, 10) : c.name;
        tx.size = 45;
        tx.align = l ? 0 : 2;
        tx.a = l ? Vec2(25, y) : Vec2(boxW - 25, y);
        tx.fill = rgba(40, 40, 40);
        d.gfx[SCH].push_back(tx);
    }
    Prim box;
    box.kind = Prim::RECT;
    box.a = {0, 0};
    box.b = {boxW, boxH};
    box.w = 12;
    box.stroke = rgba(40, 40, 40);
    box.fill = rgba(255, 255, 240);
    d.gfx[SCH].insert(d.gfx[SCH].begin(), box);
    Prim title;
    title.kind = Prim::TEXT;
    title.text = fz.title.size() > 24 ? fz.title.substr(0, 24) : fz.title;
    title.size = 50;
    title.a = {boxW / 2, boxH + 60};
    title.fill = rgba(40, 40, 120);
    d.gfx[SCH].push_back(title);
    for (auto& b : fz.buses) {
        std::vector<int> bus;
        for (auto& cid : b) { int i = d.pinIndex(cid); if (i >= 0) bus.push_back(i); }
        if (bus.size() > 1) d.buses.push_back(bus);
    }
    d.computeBounds();
    return d;
}

bool makeFritzingSkin(const FzPart& fz, const PartDef& base, PartSkin& out, std::string* report) {
    // our pins and their names
    struct Ours { int idx; std::vector<std::string> keys; Vec2 pos; };
    std::vector<Ours> ours;
    for (size_t i = 0; i < base.pins.size(); i++)
        ours.push_back({(int)i, pinKeys(base.pins[i].name, base.pins[i].id), base.pins[i].pos[BB]});
    std::vector<const FzConnector*> theirs;
    for (auto& c : fz.conns) if (c.hasBB) theirs.push_back(&c);
    if (theirs.empty()) { if (report) *report = "The Fritzing drawing has no connector positions."; return false; }
    std::vector<std::vector<std::string>> theirKeys;
    for (auto* c : theirs) theirKeys.push_back(pinKeys(c->name, c->id));

    auto keyCount = [](const std::vector<std::vector<std::string>>& all, const std::string& k) {
        int n = 0;
        for (auto& ks : all) if (std::find(ks.begin(), ks.end(), k) != ks.end()) n++;
        return n;
    };
    std::vector<std::vector<std::string>> ourKeys;
    for (auto& o : ours) ourKeys.push_back(o.keys);
    // pairs whose name is unique on both sides
    std::vector<std::pair<int, int>> named;  // (ours index, theirs index)
    for (size_t i = 0; i < ours.size(); i++)
        for (auto& k : ours[i].keys) {
            if (keyCount(ourKeys, k) != 1 || keyCount(theirKeys, k) != 1) continue;
            for (size_t j = 0; j < theirs.size(); j++)
                if (std::find(theirKeys[j].begin(), theirKeys[j].end(), k) != theirKeys[j].end()) { named.push_back({(int)i, (int)j}); break; }
            break;
        }

    // best quarter turn and offset: from the named pairs, or by lining up the pin clouds
    int bestRot = 0, bestScore = -1;
    Vec2 bestOff;
    const float tol = 45;
    for (int k = 0; k < 4; k++) {
        std::vector<Vec2> cands;
        if (named.size() >= 2) {
            std::vector<float> dx, dy;
            for (auto& pr : named) {
                Vec2 d = ours[(size_t)pr.first].pos - rotQ(theirs[(size_t)pr.second]->bb, k);
                dx.push_back(d.x); dy.push_back(d.y);
            }
            cands.push_back({median(dx), median(dy)});
        }
        Vec2 olo(1e30f, 1e30f), ohi(-1e30f, -1e30f), tlo = olo, thi = ohi;
        for (auto& o : ours) { olo = {std::min(olo.x, o.pos.x), std::min(olo.y, o.pos.y)}; ohi = {std::max(ohi.x, o.pos.x), std::max(ohi.y, o.pos.y)}; }
        for (auto* t : theirs) { Vec2 q = rotQ(t->bb, k); tlo = {std::min(tlo.x, q.x), std::min(tlo.y, q.y)}; thi = {std::max(thi.x, q.x), std::max(thi.y, q.y)}; }
        cands.push_back((olo + ohi) * 0.5f - (tlo + thi) * 0.5f);
        for (Vec2 off : cands) {
            int score = 0;
            for (auto& o : ours)
                for (auto* t : theirs)
                    if (dist(o.pos, rotQ(t->bb, k) + off) < tol) { score++; break; }
            // agreeing names count double
            for (auto& pr : named)
                if (dist(ours[(size_t)pr.first].pos, rotQ(theirs[(size_t)pr.second]->bb, k) + off) < tol) score++;
            if (score > bestScore) { bestScore = score; bestRot = k; bestOff = off; }
        }
    }
    // snap the offset so a matched pin lands exactly on ours (keeps the 0.1" grid)
    std::vector<int> match(ours.size(), -1);
    std::vector<bool> used(theirs.size(), false);
    auto place = [&](const FzConnector* t) { return rotQ(t->bb, bestRot) + bestOff; };
    for (size_t i = 0; i < ours.size(); i++) {
        float bd = tol;
        int bj = -1;
        for (size_t j = 0; j < theirs.size(); j++) {
            if (used[j]) continue;
            float d = dist(ours[i].pos, place(theirs[j]));
            // a pin with the same name wins over a closer one
            bool same = false;
            for (auto& k : ours[i].keys) if (std::find(theirKeys[j].begin(), theirKeys[j].end(), k) != theirKeys[j].end()) same = true;
            if (same) d *= 0.5f;
            if (d < bd) { bd = d; bj = (int)j; }
        }
        if (bj >= 0) { match[i] = bj; used[(size_t)bj] = true; }
    }
    for (auto& pr : named)  // names that agree but sit elsewhere in the drawing
        if (match[(size_t)pr.first] < 0 && !used[(size_t)pr.second]) { match[(size_t)pr.first] = pr.second; used[(size_t)pr.second] = true; }
    int matched = 0;
    for (int m : match) if (m >= 0) matched++;
    if (matched > 0) {
        for (size_t i = 0; i < ours.size(); i++)
            if (match[i] >= 0) { bestOff += ours[i].pos - place(theirs[(size_t)match[i]]); break; }
    }

    std::string rep;
    std::vector<std::string> unmatched;
    for (size_t i = 0; i < ours.size(); i++) if (match[i] < 0) unmatched.push_back(base.pins[i].name);
    bool enough = matched >= 2 && (float)matched >= 0.75f * (float)ours.size();
    if (!enough) {
        rep = "Only " + std::to_string(matched) + " of " + std::to_string(ours.size()) + " pins of " + base.title +
              " could be matched to connectors of " + fz.title + ", so its look was not changed.";
        if (report) *report = rep;
        return false;
    }

    // the skin: artwork turned and moved onto the part
    out = PartSkin();
    out.forType = base.type;
    out.title = fz.title;
    out.source = fz.file + (fz.url.empty() ? "" : " (" + fz.url + ")");
    out.author = fz.author;
    out.license = "Fritzing part artwork — check its license (Fritzing core parts are CC BY-SA)";
    auto tf = [&](Vec2 p) { return rotQ(p, bestRot) + bestOff; };
    for (Prim p : fz.bbGfx) {
        if (p.kind == Prim::RECT) {
            Vec2 a = tf(p.a), b = tf(p.b);
            p.a = {std::min(a.x, b.x), std::min(a.y, b.y)};
            p.b = {std::max(a.x, b.x), std::max(a.y, b.y)};
        } else {
            p.a = tf(p.a);
            p.b = tf(p.b);
        }
        if (p.kind == Prim::TEXT && bestRot) {
            p.a0 += 90.f * (float)bestRot;
            while (p.a0 > 180) p.a0 -= 360;
        }
        for (auto& q : p.pts) q = tf(q);
        out.gfx.push_back(std::move(p));
    }
    PartDef tmp;
    tmp.gfx[BB] = out.gfx;
    tmp.views = 1u << BB;
    tmp.computeBounds();
    Rect art = tmp.bounds[BB];
    float rowX = snapf(art.x, 100), rowY = snapf(art.b() + 150, 100);
    int extra = 0;
    for (size_t i = 0; i < ours.size(); i++) {
        Vec2 p = match[i] >= 0 ? place(theirs[(size_t)match[i]]) : Vec2(rowX + 100.f * (float)extra++, rowY);
        out.pins[base.pins[i].id] = p;
    }
    std::string sig = fz.moduleId + "|" + fz.title + "|" + base.type + "|" + std::to_string(fz.bbGfx.size()) + "|" + std::to_string(bestRot);
    for (auto& kv : out.pins) sig += kv.first + std::to_string((int)kv.second.x) + "," + std::to_string((int)kv.second.y);
    char h[24];
    snprintf(h, sizeof h, "fz-%016llx", (unsigned long long)fnv(sig));
    out.id = h;

    rep = "Matched " + std::to_string(matched) + " of " + std::to_string(ours.size()) + " pins";
    if (bestRot) rep += " (drawing turned " + std::to_string(bestRot * 90) + "°)";
    rep += ".";
    if (!unmatched.empty()) {
        rep += " Not in the drawing, placed in a row below it: ";
        for (size_t i = 0; i < unmatched.size(); i++) rep += (i ? ", " : "") + unmatched[i];
        rep += ".";
    }
    if (report) *report = rep;
    return true;
}
