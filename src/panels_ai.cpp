// designElectronics — the AI tab: chat with a command-line AI agent (Claude Code,
// Codex, Gemini or a custom command) that builds circuits in the open design.
#include <algorithm>
#include <cctype>
#include <cmath>
#include <set>
#include <cstdio>

#include "app.h"
#include "partlib.h"

void App::drawRightTabs(Rect r, float y) {
    float s = ui.s, pad = 10 * s;
    const char* names[] = {"Parts", "Layers", "AI"};
    int n = agentsSupported() ? 3 : 2;
    float x = r.x + pad - 6 * s;
    for (int i = 0; i < n; i++) {
        float w = g.textWidth(names[i], 15 * s) + 24 * s;
        if (ui.button(std::string("rtab-") + names[i], Rect(x, y - 6 * s, w, 30 * s), names[i], BTN_TAB, rightTab == i)) rightTab = i;
        x += w;
    }
}

namespace {
size_t u8next(const std::string& s, size_t i) {
    if (i >= s.size()) return s.size();
    i++;
    while (i < s.size() && ((unsigned char)s[i] & 0xC0) == 0x80) i++;
    return i;
}

// Greedy word wrap that keeps every byte of `t` (spaces stay on the line they end), so
// selections copy back exactly the original text. Lines after the first are `indent` narrower.
std::vector<std::pair<size_t, size_t>> wrapRanges(Gfx& g, const std::string& t, float px, float width, FontFace face, float indent) {
    std::vector<std::pair<size_t, size_t>> out;
    size_t n = t.size(), ls = 0;
    if (n == 0) { out.push_back({0, 0}); return out; }
    while (ls < n) {
        float w = out.empty() ? width : width - indent;
        size_t end = ls, j = ls;
        while (j < n) {
            size_t k = j;
            while (k < n && t[k] == ' ') k++;
            while (k < n && t[k] != ' ') k++;
            if (g.textWidth(t.substr(ls, k - ls), px, face) <= w) { end = j = k; continue; }
            if (end > ls) break;
            // one word longer than the line: break it between characters
            size_t c = ls, last = ls;
            while (c < k) {
                size_t nx = u8next(t, c);
                if (g.textWidth(t.substr(ls, nx - ls), px, face) > w && last > ls) break;
                last = c = nx;
            }
            end = std::max(last, u8next(t, ls));
            break;
        }
        while (end < n && t[end] == ' ') end++;
        out.push_back({ls, end});
        ls = end;
    }
    return out;
}

// Markdown inline cleanup: drop emphasis markers and backticks.
std::string inlineMd(const std::string& line) {
    std::string clean;
    for (size_t i = 0; i < line.size(); i++) {
        if ((line[i] == '*' || line[i] == '_') && i + 1 < line.size() && line[i + 1] == line[i]) { i++; continue; }
        if (line[i] == '`') continue;
        clean += line[i];
    }
    return clean;
}

const char* agentName(const std::string& k) {
    return k == "claude" ? "Claude Code" : k == "codex" ? "Codex" : k == "gemini" ? "Gemini" : "Custom";
}

// ---- transcript layout (cached; rebuilt when messages, width or expanded groups change) ----
struct TLine { size_t off, len; float x, y, h, px; FontFace face; uint32_t col; bool onAccent; };
struct TBox { Rect r; uint32_t fill, stroke; float rad; };
struct TItem {
    enum Kind { MSG, TOOLS } kind = MSG;
    Rect r;              // content coordinates
    std::string raw;     // what the copy button copies
    size_t f0 = 0, f1 = 0;  // range in flat (double-click selects it)
    bool user = false;
    // tool group
    size_t group = 0;
    int count = 0, errors = 0;
    bool expandable = false, open = false;
    std::string label;
};
struct TLayout {
    size_t sig = 0;
    std::string flat;    // every selectable character, in reading order
    std::vector<TLine> lines;
    std::vector<TBox> boxes;
    std::vector<TItem> items;
    float total = 0;
};

struct Builder {
    Gfx& g;
    float s, W;
    TLayout& L;
    float y = 0;
    bool blank = false;
    void sep(const char* t) {
        if (!L.flat.empty()) L.flat += blank && std::string(t) == "\n" ? "\n\n" : t;
        blank = false;
    }
    // one paragraph (no newlines); returns the widest line
    float para(const std::string& t, float x, float w, float px, FontFace face, uint32_t col, const char* before, float indent = 0,
               bool center = false, bool onAccent = false) {
        sep(before);
        size_t base = L.flat.size();
        L.flat += t;
        float lh = std::round(px * 1.45f), maxw = 0;
        auto rs = wrapRanges(g, t, px, w, face, indent);
        for (size_t k = 0; k < rs.size(); k++) {
            auto [a, b] = rs[k];
            size_t e = b;
            while (e > a && t[e - 1] == ' ') e--;
            float tw = g.textWidth(t.substr(a, e - a), px, face) + (k ? indent : 0);
            maxw = std::max(maxw, tw);
            float lx = center ? x + (w - tw) / 2 : x + (k ? indent : 0);
            L.lines.push_back({base + a, b - a, lx, y, lh, px, face, col, onAccent});
            y += lh;
        }
        return maxw;
    }
};

// Assistant Markdown → headings, bullets with hanging indent, tables as "a · b", code blocks in mono.
void layoutMarkdown(Builder& B, const std::string& md, float x, float w, const Theme& th) {
    float s = B.s, px = 13.5f * s;
    const char* first = "\n\n";
    auto nextSep = [&]() { const char* r = first; first = "\n"; return r; };
    std::vector<std::string> code;
    bool inCode = false;
    auto flushCode = [&]() {
        B.y += 3 * s;
        size_t box = B.L.boxes.size();
        B.L.boxes.push_back({Rect(x, B.y, w, 0), th.field, th.border, 6 * s});
        B.y += 7 * s;
        for (auto& c : code) {
            std::string t = c;
            for (size_t i = 0; (i = t.find('\t', i)) != std::string::npos;) t.replace(i, 1, "    ");
            B.para(t, x + 9 * s, w - 18 * s, 12 * s, FONT_MONO, th.text, nextSep());
        }
        B.y += 7 * s;
        B.L.boxes[box].r.h = B.y - B.L.boxes[box].r.y;
        B.y += 3 * s;
        code.clear();
    };
    size_t a = 0;
    while (a <= md.size()) {
        size_t e = md.find('\n', a);
        if (e == std::string::npos) e = md.size();
        std::string line = md.substr(a, e - a);
        a = e + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        std::string t = line;
        t.erase(0, std::min(t.size(), t.find_first_not_of(' ')));
        if (t.rfind("```", 0) == 0) {
            if (inCode) flushCode();
            inCode = !inCode;
            continue;
        }
        if (inCode) { code.push_back(line); continue; }
        if (t.empty()) {
            if (!B.L.lines.empty()) { B.y += 6 * s; B.blank = true; }
            continue;
        }
        if (t.find_first_not_of("-*_ ") == std::string::npos && t.size() >= 3) continue;  // horizontal rule
        // tables: drop |---| rules, show rows as "a · b · c"
        if (t[0] == '|') {
            if (t.find_first_not_of("|-: ") == std::string::npos) continue;
            std::string row, cell;
            for (size_t i = 1; i < t.size(); i++) {
                if (t[i] == '|') {
                    size_t b0 = cell.find_first_not_of(' '), b1 = cell.find_last_not_of(' ');
                    if (b0 != std::string::npos) row += (row.empty() ? "" : " · ") + cell.substr(b0, b1 - b0 + 1);
                    cell.clear();
                } else cell += t[i];
            }
            line = t = row;
        }
        float fpx = px;
        uint32_t col = th.text;
        float indent = 0, lead = 0;
        if (t[0] == '#') {
            size_t h = t.find_first_not_of('#');
            if (h == std::string::npos) continue;
            t = t.substr(h);
            t.erase(0, std::min(t.size(), t.find_first_not_of(' ')));
            fpx = (h <= 2 ? 15.5f : 14.5f) * s;
            if (!B.L.lines.empty()) B.y += 4 * s;
            line = t;
        } else if (t.rfind("> ", 0) == 0) {
            line = t.substr(2);
            col = th.textDim;
        } else {
            size_t ind = line.find_first_not_of(' ');
            lead = std::min<size_t>(ind, 8) * 4 * s;  // nested lists
            std::string body = line.substr(ind);
            if (body.size() > 1 && (body[0] == '-' || body[0] == '*' || body[0] == '+') && body[1] == ' ') {
                line = "•  " + body.substr(2);
                indent = B.g.textWidth("•  ", px);
            } else {
                size_t d = 0;
                while (d < body.size() && std::isdigit((unsigned char)body[d])) d++;
                if (d > 0 && d < 4 && d + 1 < body.size() && (body[d] == '.' || body[d] == ')') && body[d + 1] == ' ') {
                    indent = B.g.textWidth(body.substr(0, d + 2), px);
                    line = body;
                } else line = body;
            }
        }
        B.para(inlineMd(line), x + lead, w - lead, fpx, FONT_UI, col, nextSep(), indent);
    }
    if (inCode && !code.empty()) flushCode();  // still streaming
}

void buildLayout(TLayout& L, Gfx& g, const Theme& th, float s, float W, const std::vector<App::ChatMsg>& msgs, const std::set<size_t>& open) {
    using M = App::ChatMsg;
    L.flat.clear();
    L.lines.clear();
    L.boxes.clear();
    L.items.clear();
    Builder B{g, s, W, L};
    float gap = 10 * s, px = 13.5f * s, padX = 12 * s, padY = 9 * s;
    for (size_t i = 0; i < msgs.size(); i++) {
        const M& m = msgs[i];
        if (i) B.y += gap;
        TItem it;
        float y0 = B.y;
        switch (m.role) {
            case M::R_USER: {
                float bw = std::round(W * 0.85f);
                size_t box = L.boxes.size();
                L.boxes.push_back({Rect(), th.accent, 0, 12 * s});
                size_t l0 = L.lines.size();
                B.y += padY;
                it.f0 = L.flat.size() + (L.flat.empty() ? 0 : 2);
                float maxw = 0;
                size_t a = 0;
                const char* sp = "\n\n";
                while (a <= m.text.size()) {
                    size_t e = m.text.find('\n', a);
                    if (e == std::string::npos) e = m.text.size();
                    maxw = std::max(maxw, B.para(m.text.substr(a, e - a), 0, bw - 2 * padX, px, FONT_UI, th.accentText, sp, 0, false, true));
                    sp = "\n";
                    a = e + 1;
                }
                B.y += padY;
                float rw = std::min(bw, maxw + 2 * padX);
                Rect r(W - rw, y0, rw, B.y - y0);
                for (size_t k = l0; k < L.lines.size(); k++) L.lines[k].x += r.x + padX;
                L.boxes[box].r = r;
                it.r = r;
                it.raw = m.text;
                it.user = true;
                break;
            }
            case M::R_ASSISTANT: {
                size_t box = L.boxes.size();
                L.boxes.push_back({Rect(), th.panel2, 0, 12 * s});
                B.y += padY;
                it.f0 = L.flat.size() + (L.flat.empty() ? 0 : 2);
                layoutMarkdown(B, m.text, padX, W - 2 * padX, th);
                B.y += padY;
                it.r = Rect(0, y0, W, B.y - y0);
                L.boxes[box].r = it.r;
                it.raw = m.text;
                break;
            }
            case M::R_ERROR: {
                size_t box = L.boxes.size();
                L.boxes.push_back({Rect(), withAlpha(th.danger, 28), 0, 10 * s});
                B.y += padY;
                it.f0 = L.flat.size() + (L.flat.empty() ? 0 : 2);
                size_t a = 0;
                const char* sp = "\n\n";
                while (a <= m.text.size()) {
                    size_t e = m.text.find('\n', a);
                    if (e == std::string::npos) e = m.text.size();
                    B.para(m.text.substr(a, e - a), padX, W - 2 * padX, px, FONT_UI, th.danger, sp);
                    sp = "\n";
                    a = e + 1;
                }
                B.y += padY;
                it.r = Rect(0, y0, W, B.y - y0);
                L.boxes[box].r = it.r;
                it.raw = m.text;
                break;
            }
            case M::R_INFO:
                it.f0 = L.flat.size() + (L.flat.empty() ? 0 : 2);
                B.para(m.text, 0, W, 11.5f * s, FONT_UI, th.textDim, "\n\n", 0, true);
                it.r = Rect(0, y0, W, B.y - y0);
                break;
            case M::R_TOOL:
            case M::R_TOOL_ERROR: {
                // consecutive tool calls fold into one row
                size_t j = i;
                it.kind = TItem::TOOLS;
                it.group = i;
                std::string last;
                while (j < msgs.size() && (msgs[j].role == M::R_TOOL || msgs[j].role == M::R_TOOL_ERROR)) {
                    if (msgs[j].role == M::R_TOOL) { it.count++; last = msgs[j].text; }
                    else it.errors++;
                    j++;
                }
                it.expandable = it.count > 1 || it.errors > 0;
                it.open = it.expandable && open.count(i);
                it.label = it.count > 1 ? std::to_string(it.count) + " actions" + (it.errors ? " · " + std::to_string(it.errors) + " failed" : "") + "  —  " + last
                                        : last + (it.errors ? "  ·  failed" : "");
                B.y += 26 * s;
                it.f0 = L.flat.size();
                if (it.open) {
                    size_t l0 = L.lines.size();
                    float top = B.y;
                    B.y += 2 * s;
                    for (size_t k = i; k < j; k++) {
                        bool err = msgs[k].role == M::R_TOOL_ERROR;
                        B.para(msgs[k].text, 24 * s + (err ? 12 * s : 0), W - 30 * s - (err ? 12 * s : 0), 12 * s, err ? FONT_MONO : FONT_UI,
                               err ? th.danger : th.textDim, k == i ? "\n\n" : "\n");
                    }
                    B.y += 2 * s;
                    if (L.lines.size() > l0) L.boxes.push_back({Rect(12 * s, top, std::max(1.f, 1.5f * s), B.y - top), th.border, 0, 0});
                }
                it.r = Rect(0, y0, W, B.y - y0);
                i = j - 1;
                break;
            }
        }
        it.f1 = L.flat.size();
        L.items.push_back(it);
    }
    L.total = B.y;
}

std::string transcriptText(const std::vector<App::ChatMsg>& msgs, const std::string& who) {
    using M = App::ChatMsg;
    std::string out;
    M::Role prev = M::R_INFO;
    for (size_t i = 0; i < msgs.size(); i++) {
        auto& m = msgs[i];
        bool tool = m.role == M::R_TOOL || m.role == M::R_TOOL_ERROR;
        bool prevTool = i && (prev == M::R_TOOL || prev == M::R_TOOL_ERROR);
        if (i) out += tool && prevTool ? "\n" : "\n\n";
        switch (m.role) {
            case M::R_USER: out += "You: " + m.text; break;
            case M::R_ASSISTANT: out += who + ": " + m.text; break;
            case M::R_TOOL: out += "  > " + m.text; break;
            case M::R_TOOL_ERROR: out += "  ! " + m.text; break;
            case M::R_ERROR: out += "Error: " + m.text; break;
            case M::R_INFO: out += "(" + m.text + ")"; break;
        }
        prev = m.role;
    }
    return out;
}

TLayout gLayout;
}  // namespace

// ---- living specs ----
void App::updateSpecs() {
    if (doc.specs.empty()) { specRes.clear(); specRev = doc.revision; return; }
    bool stale = !(specRev == doc.revision && specRes.size() == doc.specs.size());
    bool stressStale = stressOn && !(stressRev == doc.revision && stressRes.specs.size() == doc.specs.size());
    if (!stale && !stressStale) return;
    Uint64 now = SDL_GetTicks();
    if (!specSeenChange) specSeenChange = now;
    // while something is being dragged the revision changes every frame: re-check a few times a second
    bool first = specRes.size() != doc.specs.size();
    if (stale && (first || now - specSeenChange >= 200)) {
        Connectivity c;
        c.build(doc);
        specRes = checkSpecs(doc, c);
        specRev = doc.revision;
    }
    // the what-if run is ~10× the work: wait for the edit to settle
    if (stressStale && (stressRes.specs.size() != doc.specs.size() || now - specSeenChange >= 600)) {
        stressRes = stressSpecs(doc);
        stressRev = doc.revision;
    }
    if (specRev == doc.revision && (!stressOn || stressRev == doc.revision)) specSeenChange = 0;
}

namespace {
const uint32_t kWarn = rgba(214, 138, 18);
// 0 fail, 1 pass, 2 can't check, 3 passes now but not over tolerances
void specGlyph(Gfx& g, Vec2 c, float r, int state, const Theme& th) {
    uint32_t col = state == 1 ? th.ok : state == 0 ? th.danger : state == 3 ? kWarn : th.textDim;
    g.fillCircle(c, r, col);
    float u = r / 6, w = std::max(1.2f, 1.6f * u);
    uint32_t wh = rgba(255, 255, 255);
    if (state == 1) g.polyline({{c.x - 3 * u, c.y + 0.2f * u}, {c.x - 0.8f * u, c.y + 2.5f * u}, {c.x + 3.2f * u, c.y - 2.4f * u}}, w, wh);
    else if (state == 0) { g.line({c.x - 2.4f * u, c.y - 2.4f * u}, {c.x + 2.4f * u, c.y + 2.4f * u}, w, wh); g.line({c.x + 2.4f * u, c.y - 2.4f * u}, {c.x - 2.4f * u, c.y + 2.4f * u}, w, wh); }
    else if (state == 3) { g.line({c.x, c.y - 3 * u}, {c.x, c.y + 0.8f * u}, w, wh); g.fillCircle({c.x, c.y + 3 * u}, 0.9f * u, wh); }
    else g.line({c.x - 2.5f * u, c.y}, {c.x + 2.5f * u, c.y}, w, wh);
}
std::string fitText(Gfx& g, std::string t, float px, float w) {
    if (g.textWidth(t, px) <= w) return t;
    while (!t.empty() && g.textWidth(t + "…", px) > w) {
        size_t c = t.size() - 1;
        while (c > 0 && ((unsigned char)t[c] & 0xC0) == 0x80) c--;
        t.resize(c);
    }
    return t + "…";
}
// The Add spec sheet speaks in sentences; specs store check names.
const char* kCheckLabels[] = {"blinks at (Hz)", "is on for (% of the time)", "averages", "stays between", "swings by at least", "nothing is overloaded"};
const char* kCheckNames[] = {"frequency", "duty", "mean", "range", "swing", "no_damage"};
std::string gSpecPrefillKey;  // the Add spec sheet prefills limits once per requirement + signal
}  // namespace

float App::drawSpecsCard(Rect r) {
    updateSpecs();
    float s = ui.s;
    auto& th = ui.th;
    if (doc.specs.empty()) {
        // invite one: a requirement the simulator keeps checking
        bool any = false;
        for (auto& p : doc.parts) if (!p.def->isBreadboard) { any = true; break; }
        if (!any) return 0;
        Rect b(r.x, r.y, r.w, 30 * s);
        bool hot = ui.hovered(b);
        if (ui.button("spec-invite", b, "", BTN_FLAT)) openSpecSheet();
        g.fillRoundRect(b, 8 * s, hot ? th.buttonHover : th.panel2);
        g.strokeRoundRect(b, 8 * s, std::max(1.f, s), withAlpha(th.border, 140));
        g.text({b.x + 12 * s, b.center().y}, "+", 16 * s, th.accent, 0);
        g.text({b.x + 28 * s, b.center().y}, fitText(g, "Add a spec: something the circuit must keep doing", 12.5f * s, b.w - 40 * s), 12.5f * s,
               hot ? th.text : th.textDim, 0);
        ui.tooltip(b, "Like \"LED1 blinks at 1.5–2.5 Hz\". The simulator re-checks it after every change, yours or the AI's.");
        return b.h;
    }
    size_t n = doc.specs.size();
    bool stressReady = stressOn && stressRes.specs.size() == n;
    int pass = 0;
    for (size_t i = 0; i < n; i++) {
        bool ok = i < specRes.size() && specRes[i].pass;
        if (stressReady) ok = ok && stressRes.specs[i].holds;
        if (ok) pass++;
    }
    bool allOk = pass == (int)n;
    float headH = 30 * s, rowH = 26 * s;
    size_t shown = specsOpen ? std::min<size_t>(n, 6) : 0;
    float subH = specsOpen && stressOn ? 18 * s : 0;
    float h = headH + subH + (float)shown * rowH + (n > shown && specsOpen ? 20 * s : 0) + (specsOpen ? 6 * s : 0);
    Rect card(r.x, r.y, r.w, h);
    g.fillRoundRect(card, 10 * s, th.field);
    g.strokeRoundRect(card, 10 * s, std::max(1.f, s), allOk ? withAlpha(th.ok, 120) : withAlpha(stressOn ? kWarn : th.danger, 150));
    // header: [status] Specs ……… [What if?] [+] 3/3 pass [v]
    Rect hr(card.x, card.y, card.w, headH);
    std::string sum = std::to_string(pass) + "/" + std::to_string(n) + (stressOn ? " hold" : " pass");
    float sumW = g.textWidth(sum, 12.5f * s);
    Rect addB(hr.r() - 30 * s - sumW - 30 * s, hr.y + 4 * s, 24 * s, 22 * s);
    float wiW = g.textWidth("What if?", 11.5f * s) + 16 * s;
    Rect wiB(addB.x - wiW - 6 * s, hr.y + 5 * s, wiW, 20 * s);
    bool overCtl = addB.contains(in.mouse) || wiB.contains(in.mouse);
    if (!overCtl && ui.button("spec-head", hr, "", BTN_FLAT)) specsOpen = !specsOpen;
    specGlyph(g, {hr.x + 18 * s, hr.center().y}, 8 * s, allOk ? 1 : stressOn ? 3 : 0, th);
    g.text({hr.x + 32 * s, hr.center().y}, "Specs", 14 * s, th.text, 0);
    float tx = hr.x + 32 * s + g.textWidth("Specs", 14 * s) + 8 * s;
    if (wiB.x - tx > 90 * s) g.text({tx, hr.center().y}, fitText(g, "live-checked by the simulator", 11.5f * s, wiB.x - tx - 6 * s), 11.5f * s, th.textDim, 0);
    if (ui.button("spec-whatif", wiB, "", BTN_FLAT)) { stressOn = !stressOn; stressRev = -1; specsOpen = true; }
    g.fillRoundRect(wiB, 10 * s, stressOn ? kWarn : (ui.hovered(wiB) ? th.buttonHover : th.panel2));
    g.text(wiB.center(), "What if?", 11.5f * s, stressOn ? rgba(255, 255, 255) : th.text, 1);
    ui.tooltip(wiB, "Also check every spec with parts at the edges of their tolerances (resistors ±5%, electrolytic capacitors ±20%, "
                    "battery ±10%): does it still work with the parts you'll actually buy?");
    if (ui.button("spec-add", addB, "", BTN_FLAT)) openSpecSheet();
    g.text(addB.center(), "+", 17 * s, th.accent, 1);
    ui.tooltip(addB, "Add a spec");
    g.text({hr.r() - 30 * s, hr.center().y}, sum, 12.5f * s, allOk ? th.ok : stressOn ? kWarn : th.danger, 2);
    ui.drawIcon(specsOpen ? "chevron" : "chevright", Rect(hr.r() - 24 * s, hr.y + 8 * s, 14 * s, 14 * s), th.textDim);
    if (!specsOpen) return h;
    float y = hr.b();
    if (stressOn) {
        std::string t = !stressReady ? "Checking tolerances…" : stressRes.axes.empty() ? "Nothing here has a tolerance to vary"
                        : "Over " + stressRes.axes + " · " + std::to_string(stressRes.corners) + " cases";
        g.text({card.x + 12 * s, y + 7 * s}, fitText(g, t, 11.5f * s, card.w - 24 * s), 11.5f * s, th.textDim, 0);
        y += subH;
    }
    for (size_t i = 0; i < shown; i++) {
        const Spec& sp = doc.specs[i];
        SpecResult res = i < specRes.size() ? specRes[i] : SpecResult{};
        const StressResult::Per* st = stressReady ? &stressRes.specs[i] : nullptr;
        Rect row(card.x + 4 * s, y, card.w - 8 * s, rowH);
        bool hot = ui.hovered(row);
        if (hot) g.fillRoundRect(row, 6 * s, th.panel2);
        int state = res.error ? 2 : !res.pass ? 0 : (st && !st->holds) ? 3 : 1;
        specGlyph(g, {row.x + 14 * s, row.center().y}, 6.5f * s, state, th);
        Rect wave(row.r() - 54 * s, row.y + 6 * s, 46 * s, rowH - 12 * s);
        if (hot) {
            Rect xb(row.r() - 26 * s, row.y + 3 * s, 20 * s, 20 * s);
            if (ui.button("spec-x-" + std::to_string(i), xb, "", BTN_FLAT)) {
                checkpoint();
                doc.specs.erase(doc.specs.begin() + (long)i);
                changed();
                ui.toast("Spec removed (undo brings it back)");
                return h;
            }
            ui.drawIcon("close", xb.inset(4 * s), th.textDim);
            ui.tooltip(xb, "Remove this spec");
            wave.x -= 24 * s;
        }
        if (!res.shape.empty()) {
            uint32_t wc = withAlpha(state == 1 ? th.ok : state == 3 ? kWarn : th.danger, 200);
            std::vector<Vec2> pts;
            for (size_t k = 0; k < res.shape.size(); k++)
                pts.push_back({wave.x + wave.w * (float)k / (float)(res.shape.size() - 1), wave.b() - wave.h * res.shape[k]});
            g.polyline(pts, std::max(1.f, 1.3f * s), wc);
        }
        float mx = (res.shape.empty() ? wave.r() : wave.x - 8 * s);
        std::string measured = res.measured;
        if (st && sp.check != "no_damage" && !res.error) measured = fmtValue(st->lo, "") + "–" + fmtValue(st->hi, st->unit);
        std::string meas = fitText(g, measured, 12 * s, row.w * 0.4f);
        float mw = g.textWidth(meas, 12 * s);
        g.text({mx, row.center().y}, meas, 12 * s, state == 0 ? th.danger : state == 3 ? kWarn : th.textDim, 2);
        std::string d = fitText(g, specDescribe(sp), 12.5f * s, mx - mw - 10 * s - (row.x + 26 * s));
        g.text({row.x + 26 * s, row.center().y}, d, 12.5f * s, th.text, 0);
        std::string tip = specDescribe(sp) + "\nNow: " + res.measured;
        if (st) tip += st->holds ? "\nHolds over tolerances (" + measured + ")" : "\nBreaks with " + st->failsAt + ": " + st->failMeasured;
        if (!sp.note.empty()) tip += "\nWhy: " + sp.note;
        tip += sp.author == "ai" ? "\nAdded by the AI" : "\nAdded by you";
        ui.tooltip(Rect(row.x, row.y, row.w - 30 * s, row.h), tip);
        y += rowH;
    }
    if (n > shown) g.text({card.x + 30 * s, y + 9 * s}, "+" + std::to_string(n - shown) + " more", 11.5f * s, th.textDim, 0);
    return h;
}

void App::openSpecSheet(const std::string& signal) {
    specSignal = signal;
    if (specSignal.empty()) {  // a sensible default: the first LED, else the selected part
        for (auto& p : doc.parts) if (p.type.find("led") != std::string::npos) { specSignal = p.label; break; }
        if (specSignal.empty() && selParts.size() == 1)
            if (const PartInst* p = doc.part(*selParts.begin())) specSignal = p->label;
    }
    specCheck = kCheckLabels[0];
    gSpecPrefillKey.clear();
    specMin.clear();
    specMax.clear();
    specNote.clear();
    ui.openSheet("spec", "Add a spec", 520, 470, [this](Rect body) {
        float s = ui.s;
        auto& th = ui.th;
        float y = body.y;
        int ci = 0;
        for (int k = 0; k < 6; k++) if (specCheck == kCheckLabels[k]) ci = k;
        std::string check = kCheckNames[ci];
        bool needSignal = check != "no_damage";
        // signal choices: parts, plus the pins of the selected part
        std::vector<std::string> sigs;
        for (auto& p : doc.parts) if (!p.def->isBreadboard && !p.def->isBoard) sigs.push_back(p.label);
        if (selParts.size() == 1)
            if (const PartInst* p = doc.part(*selParts.begin()))
                for (auto& pin : p->def->pins) sigs.push_back(p->label + "." + pin.name);
        float half = (body.w - 12 * s) / 2;
        g.text({body.x, y + 8 * s}, "Requirement", 13 * s, th.textDim, 0);
        if (needSignal) g.text({body.x + half + 12 * s, y + 8 * s}, "Signal (part, or PART.PIN for a voltage)", 13 * s, th.textDim, 0);
        ui.comboField("spec-check", Rect(body.x, y + 20 * s, half, 34 * s), specCheck, std::vector<std::string>(kCheckLabels, kCheckLabels + 6), false);
        if (needSignal) ui.comboField("spec-sig", Rect(body.x + half + 12 * s, y + 20 * s, half, 34 * s), specSignal, sigs, true);
        y += 66 * s;
        bool twoSided = check == "frequency" || check == "duty" || check == "mean" || check == "range";
        if (check != "no_damage") {
            const char* unit = check == "frequency" ? "Hz" : check == "duty" ? "%" : specSignal.find('.') != std::string::npos ? "V" : "";
            g.text({body.x, y + 8 * s}, std::string(check == "swing" ? "At least" : "From") + (*unit ? std::string(" (") + unit + ")" : ""), 13 * s, th.textDim, 0);
            ui.textField("spec-min", Rect(body.x, y + 20 * s, half, 34 * s), specMin, "", true);
            if (twoSided) {
                g.text({body.x + half + 12 * s, y + 8 * s}, std::string(check == "range" ? "To" : "To (optional)") + (*unit ? std::string(" (") + unit + ")" : ""), 13 * s, th.textDim, 0);
                ui.textField("spec-max", Rect(body.x + half + 12 * s, y + 20 * s, half, 34 * s), specMax, "no limit", true);
            }
            y += 66 * s;
        }
        g.text({body.x, y + 8 * s}, "Why (optional)", 13 * s, th.textDim, 0);
        ui.textField("spec-note", Rect(body.x, y + 20 * s, body.w, 34 * s), specNote, "e.g. the status LED should blink about twice a second", true);
        y += 66 * s;

        // new requirement or signal: prefill limits around what the circuit does right now
        std::string& prefillKey = gSpecPrefillKey;
        std::string pk = check + "|" + specSignal;
        if (pk != prefillKey) {
            prefillKey = pk;
            ensureConn();
            Spec probeSpec;
            probeSpec.check = check;
            probeSpec.signal = needSignal ? specSignal : "circuit";
            std::string e;
            if (check != "no_damage" && probeResolve(doc, conn, probeSpec.signal, &e)) {
                Document d = doc;
                d.specs = {probeSpec};
                Connectivity c;
                c.build(d);
                SpecResult cur = checkSpecs(d, c)[0];
                auto round2 = [](double v) {  // two significant figures
                    if (v <= 0) return std::string("0");
                    double m = std::pow(10.0, std::floor(std::log10(v)) - 1);
                    char b[32];
                    snprintf(b, sizeof b, "%g", std::round(v / m) * m);
                    return std::string(b);
                };
                double v = cur.value;
                if (v > 0) {
                    if (check == "frequency" || check == "mean") { specMin = round2(v * 0.8); specMax = round2(v * 1.2); }
                    else if (check == "duty") { specMin = round2(std::max(0.0, v - 10)); specMax = round2(std::min(100.0, v + 10)); }
                    else if (check == "range") { specMin = "0"; specMax = round2(v * 1.1); }
                    else if (check == "swing") { specMin = round2(v * 0.8); specMax.clear(); }
                }
            }
        }

        // build the spec and preview it against the circuit as it is now
        Spec sp;
        sp.check = check;
        sp.signal = needSignal ? specSignal : "circuit";
        sp.lo = parseSI(specMin, 0);
        sp.hi = parseSI(specMax, 0);
        if (check == "duty") { sp.lo /= 100; sp.hi /= 100; }
        if (!twoSided) sp.hi = 0;
        sp.note = specNote;
        sp.author = "you";
        ensureConn();
        std::string err;
        bool sigOk = !needSignal || probeResolve(doc, conn, sp.signal, &err);
        bool valuesOk = check == "no_damage" || (!specMin.empty() && (check != "range" || sp.hi > sp.lo));
        Rect pv(body.x, y, body.w, 74 * s);
        g.fillRoundRect(pv, 8 * s, th.panel2);
        g.text({pv.x + 12 * s, pv.y + 14 * s}, "Preview", 12 * s, th.textDim, 0);
        if (!sigOk) ui.wrappedText(Rect(pv.x + 12 * s, pv.y + 26 * s, pv.w - 24 * s, 0), err, th.danger, 12.5f * s);
        else {
            static std::string lastKey;
            static SpecResult lastRes;
            std::string key = sp.signal + "|" + sp.check + "|" + specMin + "|" + specMax + "|" + std::to_string(doc.revision);
            if (key != lastKey) {
                Document d = doc;
                d.specs = {sp};
                Connectivity c;
                c.build(d);
                lastRes = checkSpecs(d, c)[0];
                lastKey = key;
            }
            std::string line = specDescribe(sp);
            g.text({pv.x + 12 * s, pv.y + 36 * s}, fitText(g, line, 13.5f * s, pv.w - 24 * s), 13.5f * s, th.text, 0);
            int state = lastRes.error ? 2 : lastRes.pass ? 1 : 0;
            if (valuesOk) {
                specGlyph(g, {pv.x + 18 * s, pv.y + 58 * s}, 6.5f * s, state, th);
                g.text({pv.x + 30 * s, pv.y + 58 * s}, std::string(state == 1 ? "Passes now: " : "Fails now: ") + lastRes.measured, 12.5f * s,
                       state == 1 ? th.ok : th.danger, 0);
            } else g.text({pv.x + 12 * s, pv.y + 58 * s}, "Right now: " + lastRes.measured, 12.5f * s, th.textDim, 0);
            if (!lastRes.shape.empty()) {
                Rect wave(pv.r() - 110 * s, pv.y + 46 * s, 96 * s, 20 * s);
                std::vector<Vec2> pts;
                for (size_t k = 0; k < lastRes.shape.size(); k++)
                    pts.push_back({wave.x + wave.w * (float)k / (float)(lastRes.shape.size() - 1), wave.b() - wave.h * lastRes.shape[k]});
                g.polyline(pts, std::max(1.f, 1.4f * s), th.accent);
            }
        }
        float by = body.b() - 38 * s;
        if (ui.button("spec-ok", Rect(body.r() - 130 * s, by, 130 * s, 38 * s), "Add spec", BTN_PRIMARY, false, sigOk && valuesOk)) {
            checkpoint();
            doc.specs.push_back(sp);
            changed();
            specsOpen = true;
            if (compact) drawerAI = true; else rightTab = 2;
            ui.closeSheet();
            ui.toast("Spec added: the simulator keeps checking it");
        }
        if (ui.button("spec-cancel", Rect(body.r() - 230 * s, by, 90 * s, 38 * s), "Cancel")) ui.closeSheet();
    });
}

void App::drawAIPanel(Rect r) {
    float s = ui.s;
    auto& th = ui.th;
    aiPanelDrawn = true;
    g.fillRect(r, th.panel);
    g.fillRect({r.x, r.y, std::max(1.f, s), r.h}, th.border);
    float pad = 10 * s;
    float y = r.y + pad;
    if (compact) {
        g.text({r.x + pad + 2 * s, y + 11 * s}, "AI assistant", 16 * s, th.text, 0);
        if (ui.iconButton("closeai", Rect(r.r() - 40 * s, y - 4 * s, 32 * s, 32 * s), "close", "")) drawerAI = false;
    } else drawRightTabs(r, y);
    y += 32 * s;
    float x = r.x + pad, w = r.w - 2 * pad;

    if (!agentsSupported()) {
        ui.wrappedText(Rect(x, y, w, 0),
                       "The AI assistant drives an AI tool installed on your computer, such as Claude Code. Use the desktop app for it, "
                       "or connect your AI to designElectronics through MCP (see the AI section of the docs).",
                       th.textDim, 13.5f * s);
        return;
    }
    if (!agent) detectAgents();
    bool running = false, detected = false;
    std::map<std::string, std::string> paths;
    std::vector<ChatMsg> msgs = agentMessages(running, detected, paths);
    // the agent just finished and changed the design: show everything it built
    if (agentWasRunning && !running && agentStartRev != doc.revision) for (auto& c : cam) c.valid = false;
    if (running && !agentWasRunning) { agentStartRev = doc.revision; agentStartTicks = SDL_GetTicks(); }
    agentWasRunning = running;
    if (!detected) detectAgents();

    // ---- agent picker ----
    float cx = x;
    for (const char* k : {"claude", "codex", "gemini", "custom"}) {
        bool found = std::string(k) == "custom" || paths.count(k);
        std::string label = agentName(k);
        float bw = g.textWidth(label, 12.5f * s) + 18 * s;
        if (cx + bw > x + w) break;
        if (ui.button(std::string("ai-k-") + k, Rect(cx, y, bw, 26 * s), label, BTN_CHIP, agentKind == k, !running)) agentKind = k;
        if (!found && detected) ui.tooltip(Rect(cx, y, bw, 26 * s), std::string(agentName(k)) + " isn't installed");
        cx += bw + 4 * s;
    }
    y += 34 * s;
    bool ready = agentKind == "custom" ? !agentCustomCommand.empty() : paths.count(agentKind) > 0;

    // ---- setup notes when the chosen agent is missing ----
    if (agentKind == "custom") {
        g.text({x, y + 8 * s}, "Command ({prompt} and {mcp_config} are filled in)", 12 * s, th.textDim, 0);
        ui.textField("ai-custom", Rect(x, y + 18 * s, w, 30 * s), agentCustomCommand, "mytool --mcp-config {mcp_config} -p {prompt}", true);
        y += 56 * s;
    } else if (detected && !ready) {
        std::string how = agentKind == "claude"
            ? "Claude Code isn't installed. In a terminal run:\n  npm install -g @anthropic-ai/claude-code\nthen run  claude  once to sign in, and press Check again."
            : agentKind == "codex" ? "Codex CLI isn't installed. In a terminal run:\n  npm install -g @openai/codex\nthen  codex login, and press Check again."
                                   : "Gemini CLI isn't installed. In a terminal run:\n  npm install -g @google/gemini-cli\nthen run  gemini  once to sign in, and press Check again.";
        float h = ui.wrappedText(Rect(x, y, w, 0), how, th.text, 13 * s);
        y += h + 8 * s;
        if (ui.button("ai-check", Rect(x, y, 110 * s, 30 * s), "Check again")) { agent.reset(); detectAgents(); }
        if (agentKind == "claude" && ui.button("ai-guide", Rect(x + 118 * s, y, 130 * s, 30 * s), "Install guide", BTN_FLAT))
            SDL_OpenURL("https://docs.claude.com/en/docs/claude-code/setup");
        y += 42 * s;
    } else if (!detected) {
        g.text({x, y + 8 * s}, "Looking for AI tools on this computer…", 12.5f * s, th.textDim, 0);
        y += 24 * s;
    }

    // ---- layout of the bottom: input grows with its text (2–8 lines) ----
    float sendW = 64 * s, sendH = 30 * s, lineH = 19 * s;
    int inLines = (int)wrapText(g, agentInput, 14 * s, w - 20 * s - sendW - 4 * s).size();
    float inputH = (float)std::clamp(inLines, 2, 8) * lineH + 18 * s;
    float footH = 24 * s;
    if (float sh = drawSpecsCard(Rect(x, y, w, 0)); sh > 0) y += sh + 8 * s;
    Rect list(x, y, w, std::max(60 * s, r.b() - pad - footH - 6 * s - inputH - 8 * s - y));

    // ---- transcript ----
    g.fillRoundRect(list, 10 * s, th.field);
    g.strokeRoundRect(list, 10 * s, std::max(1.f, s), withAlpha(th.border, 160));
    Rect inner = list.inset(10 * s);
    inner.w -= 4 * s;  // room for the scrollbar
    aiListRect = list;
    TLayout& L = gLayout;
    {
        size_t sig = std::hash<float>{}(inner.w) ^ (std::hash<float>{}(s) << 1) ^ (msgs.size() * 0x9E3779B97F4A7C15ull);
        for (auto& m : msgs) sig = sig * 31 + m.text.size() * 7 + (size_t)m.role;
        if (!msgs.empty()) sig ^= std::hash<std::string>{}(msgs.back().text);
        for (size_t k : aiToolOpen) sig = sig * 131 + k + 1;
        if (sig != L.sig) {
            buildLayout(L, g, th, s, inner.w, msgs, aiToolOpen);
            L.sig = sig;
        }
    }
    float total = L.total + (running ? 34 * s : 0);
    size_t& selA = aiSelA;
    size_t& selB = aiSelB;
    selA = std::min(selA, L.flat.size());
    selB = std::min(selB, L.flat.size());
    if (aiSelAllReq) { selA = 0; selB = L.flat.size(); aiSelAllReq = false; }

    if (msgs.empty()) {
        selA = selB = 0;
        float h = ui.wrappedText(Rect(inner.x, inner.y, inner.w, 0),
                                 std::string("Describe a circuit and ") + agentName(agentKind) +
                                     " builds it here: it picks parts, wires them on the breadboard, writes sketches for boards and runs "
                                     "the simulation to check its work. You can undo anything it does.",
                                 th.textDim, 13 * s);
        float sy = inner.y + h + 12 * s;
        const char* ideas[] = {"Blink a red LED with an ESP32", "A 555 timer that flashes an LED twice a second",
                               "Arduino + 74HC595 driving 8 LEDs as a running light", "Add a pushbutton that turns the LED on",
                               "Make a 50×40 mm PCB for this and autoroute it"};
        for (auto* idea : ideas) {
            Rect b(inner.x, sy, inner.w, 30 * s);
            if (b.b() > inner.b()) break;
            bool hot = ui.hovered(b);
            if (ui.button(std::string("ai-idea-") + idea, b, "", BTN_FLAT, false, ready && !running)) startAgent(idea);
            g.fillRoundRect(b, 6 * s, hot ? withAlpha(th.accent, 30) : th.panel2);
            std::string t = idea;
            while (t.size() > 4 && g.textWidth(t, 12.5f * s) > b.w - 20 * s) { t.resize(t.size() - 4); t += "…"; }
            g.text({b.x + 10 * s, b.center().y}, t, 12.5f * s, ready ? th.text : th.textDim, 0);
            sy += 36 * s;
        }
    } else {
        // follow new output only while the reader is at the bottom
        float cur = ui.scrollPos("ai-chat");
        bool newUser = msgs.size() != agentSeen && msgs.back().role == ChatMsg::R_USER;
        agentSeen = msgs.size();
        // Stick to the bottom only when new output arrives while the reader is there; snapping every
        // frame would swallow the wheel (the snap ran before the wheel and clamped it back).
        bool grew = total > aiPrevTotal + 0.5f;
        bool atBottom = cur >= aiPrevMax - 6 * s;
        if ((grew && atBottom && !aiSelecting && in.wheelY == 0) || newUser) ui.scrollTo("ai-chat", 1e9f);
        aiPrevTotal = total;
        // dragging a selection past the edges scrolls
        if (aiSelecting && in.down) {
            if (in.mouse.y < inner.y) ui.scrollTo("ai-chat", cur - std::min(30 * s, (inner.y - in.mouse.y) * 0.5f + 2 * s));
            else if (in.mouse.y > inner.b()) ui.scrollTo("ai-chat", cur + std::min(30 * s, (in.mouse.y - inner.b()) * 0.5f + 2 * s));
        }

        float oy = ui.beginScroll("ai-chat", inner, total);
        aiPrevMax = std::max(0.f, total - inner.h);
        float top = inner.y + oy;
        auto scr = [&](Rect c) { return Rect(inner.x + c.x, top + c.y, c.w, c.h); };

        // hovered item, its copy button and tool headers: clicks there aren't selections
        int hoverItem = -1;
        for (size_t k = 0; k < L.items.size(); k++)
            if (ui.hovered(scr(L.items[k].r)) && inner.contains(in.mouse)) hoverItem = (int)k;
        auto copyRect = [&](const TItem& it) {
            Rect rr = scr(it.r);
            if (it.user) return Rect(rr.x - 28 * s, rr.y + 2 * s, 24 * s, 24 * s);
            return Rect(rr.r() - 30 * s, rr.y + 4 * s, 26 * s, 26 * s);
        };
        auto headRect = [&](const TItem& it) { Rect rr = scr(it.r); return Rect(rr.x, rr.y, rr.w, 26 * s); };
        bool overControl = false;
        if (hoverItem >= 0) {
            auto& it = L.items[(size_t)hoverItem];
            if (it.kind == TItem::MSG && !it.raw.empty() && copyRect(it).contains(in.mouse)) overControl = true;
            if (it.kind == TItem::TOOLS && it.expandable && headRect(it).contains(in.mouse)) overControl = true;
        }

        // byte offset in L.flat under a point
        auto hit = [&](Vec2 p) -> size_t {
            if (L.lines.empty()) return 0;
            float cy = p.y - top, cxp = p.x - inner.x;
            const TLine* ln = nullptr;
            for (auto& l : L.lines) { if (l.y <= cy) ln = &l; else break; }
            if (!ln) return L.lines[0].off;
            if (cy > ln->y + ln->h) return ln->off + ln->len;
            std::string t = L.flat.substr(ln->off, ln->len);
            size_t pos = 0;
            float prev = 0;
            while (pos < t.size()) {
                size_t n = u8next(t, pos);
                float tw = g.textWidth(t.substr(0, n), ln->px, ln->face);
                if (cxp < ln->x + (prev + tw) / 2) break;
                prev = tw;
                pos = n;
            }
            return ln->off + pos;
        };
        // mouse: drag selects, double-click selects a message, right-click offers copy
        if (!in.touch && ui.hovered(inner) && !overControl) {
            if (in.pressed) {
                size_t p = hit(in.mouse);
                if (in.doubleClick && hoverItem >= 0) { selA = L.items[(size_t)hoverItem].f0; selB = L.items[(size_t)hoverItem].f1; }
                else { if (!in.shift()) selA = p; selB = p; aiSelecting = true; }
            }
            if (in.rightPressed) {
                std::string selText = selA != selB ? L.flat.substr(std::min(selA, selB), (size_t)std::abs((long long)selB - (long long)selA)) : "";
                std::string msgText = hoverItem >= 0 ? L.items[(size_t)hoverItem].raw : "";
                std::string all = transcriptText(msgs, agentName(agentKind));
                std::vector<MenuItem> items;
                auto item = [](const char* label, const char* key, std::function<void()> f, bool enabled = true) {
                    MenuItem m;
                    m.label = label;
                    m.shortcut = key;
                    m.action = std::move(f);
                    m.enabled = enabled;
                    return m;
                };
                items.push_back(item("Copy", "⌘C", [this, selText] { SDL_SetClipboardText(selText.c_str()); ui.toast("Copied"); }, !selText.empty()));
                if (!msgText.empty()) items.push_back(item("Copy message", "", [this, msgText] { SDL_SetClipboardText(msgText.c_str()); ui.toast("Message copied"); }));
                items.push_back(item("Copy whole chat", "", [this, all] { SDL_SetClipboardText(all.c_str()); ui.toast("Chat copied"); }));
                items.push_back(MenuItem::sep());
                items.push_back(item("Select all", "⌘A", [this] { aiSelAllReq = true; }));
                ui.openMenu(Rect(in.mouse.x, in.mouse.y, 1, 1), items);
            }
        }
        if (aiSelecting) {
            if (in.down) selB = hit(in.mouse);
            else aiSelecting = false;
        }
        if (in.pressed && !list.contains(in.mouse) && !ui.blocking() && !in.rightPressed) selA = selB = 0;
        if (in.key(SDLK_ESCAPE) && !ui.editingText()) selA = selB = 0;
        size_t lo = std::min(selA, selB), hi = std::max(selA, selB);

        // backgrounds
        for (auto& b : L.boxes) {
            Rect rr = scr(b.r);
            if (rr.b() < inner.y || rr.y > inner.b()) continue;
            if (b.fill) g.fillRoundRect(rr, b.rad, b.fill);
            if (b.stroke) g.strokeRoundRect(rr, b.rad, std::max(1.f, s), b.stroke);
        }
        // text and selection
        for (auto& l : L.lines) {
            float ly = top + l.y;
            if (ly + l.h < inner.y || ly > inner.b()) continue;
            std::string t = L.flat.substr(l.off, l.len);
            if (lo < hi && lo < l.off + l.len + 1 && hi > l.off) {
                size_t a = std::max(lo, l.off) - l.off, b = std::min(hi, l.off + l.len) - l.off;
                float x0 = g.textWidth(t.substr(0, a), l.px, l.face), x1 = g.textWidth(t.substr(0, b), l.px, l.face);
                if (hi > l.off + l.len) x1 += 4 * s;  // the selection goes on past this line
                g.fillRect({inner.x + l.x + x0, ly, std::max(2 * s, x1 - x0), l.h}, l.onAccent ? rgba(255, 255, 255, 90) : withAlpha(th.accent, 64));
            }
            g.text({inner.x + l.x, ly + l.h / 2}, t, l.px, l.col, 0, l.face);
        }
        // tool rows and copy buttons
        for (size_t k = 0; k < L.items.size(); k++) {
            auto& it = L.items[k];
            Rect rr = scr(it.r);
            if (rr.b() < inner.y || rr.y > inner.b()) continue;
            if (it.kind == TItem::TOOLS) {
                Rect hr = headRect(it);
                bool hot = it.expandable && ui.hovered(hr);
                if (it.expandable && ui.button("ai-tg-" + std::to_string(it.group), hr, "", BTN_FLAT)) {
                    if (aiToolOpen.count(it.group)) aiToolOpen.erase(it.group); else aiToolOpen.insert(it.group);
                    selA = selB = 0;
                }
                if (hot) g.fillRoundRect(hr, 6 * s, th.panel2);
                ui.drawIcon("bolt", Rect(hr.x + 5 * s, hr.y + 6 * s, 14 * s, 14 * s), it.errors ? th.danger : th.accent);
                float rx = hr.r() - (it.expandable ? 22 * s : 4 * s);
                std::string t = it.label;
                while (t.size() > 4 && g.textWidth(t, 12 * s) > rx - hr.x - 26 * s) {
                    size_t c = t.size() - 1;
                    while (c > 0 && ((unsigned char)t[c] & 0xC0) == 0x80) c--;
                    t.resize(c);
                    while (!t.empty() && t.size() >= 4 && t.compare(t.size() - 3, 3, "…") == 0) t.resize(t.size() - 3);
                    t += "…";
                }
                g.text({hr.x + 24 * s, hr.center().y}, t, 12 * s, hot ? th.text : th.textDim, 0);
                if (it.expandable) ui.drawIcon(it.open ? "chevron" : "chevright", Rect(hr.r() - 20 * s, hr.y + 6 * s, 14 * s, 14 * s), th.textDim);
            } else if ((int)k == hoverItem && !it.raw.empty() && !aiSelecting) {
                Rect cb = copyRect(it);
                bool hot = ui.hovered(cb);
                if (ui.button("ai-copy-" + std::to_string(k), cb, "", BTN_FLAT)) {
                    SDL_SetClipboardText(it.raw.c_str());
                    ui.toast(it.user ? "Prompt copied" : "Message copied");
                }
                g.fillRoundRect(cb, 6 * s, hot ? th.buttonHover : th.button);
                g.strokeRoundRect(cb, 6 * s, std::max(1.f, s), th.border);
                ui.drawIcon("copy", cb.inset(5 * s), hot ? th.accent : th.textDim);
                ui.tooltip(cb, "Copy");
            }
        }
        if (running) {
            float wy = top + L.total + 18 * s;
            Uint64 now = SDL_GetTicks();
            for (int d = 0; d < 3; d++) {
                float ph = std::sin((float)now / 180.f - (float)d * 0.9f) * 0.5f + 0.5f;
                g.fillCircle({inner.x + 6 * s + (float)d * 9 * s, wy}, 3 * s, withAlpha(th.accent, 90 + (int)(ph * 165)));
            }
            int secs = (int)((now - agentStartTicks) / 1000);
            std::string el = secs < 60 ? std::to_string(secs) + "s" : std::to_string(secs / 60) + "m " + std::to_string(secs % 60) + "s";
            g.text({inner.x + 34 * s, wy}, std::string(agentName(agentKind)) + " is working  ·  " + el, 12.5f * s, th.textDim, 0);
        }
        ui.endScroll();

        // jump to the latest output when scrolled up
        if (-oy < aiPrevMax - 40 * s) {
            float bw = 110 * s;
            Rect jb(list.center().x - bw / 2, list.b() - 36 * s, bw, 26 * s);
            if (ui.button("ai-latest", jb, "", BTN_FLAT)) ui.scrollTo("ai-chat", 1e9f);
            g.fillRoundRect(jb, 13 * s, ui.hovered(jb) ? mixColor(th.accent, rgba(0, 0, 0), 0.12f) : th.accent);
            ui.drawIcon("chevron", Rect(jb.x + 10 * s, jb.y + 6 * s, 14 * s, 14 * s), th.accentText);
            g.text({jb.x + 30 * s, jb.center().y}, "Latest", 12.5f * s, th.accentText, 0);
        }
    }
    aiSelText = selA != selB ? L.flat.substr(std::min(selA, selB), std::max(selA, selB) - std::min(selA, selB)) : "";

    // ---- input ----
    float iy = list.b() + 8 * s;
    Rect box(x, iy, w, inputH);
    bool enter = ui.textArea("ai-input", box, agentInput,
                             running ? "Working… you can type your next message" : std::string("Message ") + agentName(agentKind) + "…  (Enter sends, Shift+Enter adds a line)",
                             sendW + 4 * s);
    Rect btn(box.r() - sendW - 8 * s, box.b() - sendH - 8 * s, sendW, sendH);
    if (running) {
        if (ui.button("ai-stop", btn, "Stop")) stopAgent();
    } else {
        bool can = ready && agentInput.find_first_not_of(" \t\n") != std::string::npos;
        if ((ui.button("ai-send", btn, "Send", BTN_PRIMARY, false, can) || (enter && can))) {
            std::string p = agentInput;
            agentInput.clear();
            startAgent(p);
        }
    }
    // footer: new chat · copy chat · use another MCP client
    float fy = iy + inputH + 6 * s, fx = x;
    if (!msgs.empty()) {
        float bw = g.textWidth("New chat", 12.5f * s) + 16 * s;
        if (ui.button("ai-new", Rect(fx, fy, bw, footH), "New chat", BTN_FLAT, false, !running)) {
            newAgentChat();
            aiToolOpen.clear();
            selA = selB = 0;
            aiPrevMax = 0;
            aiPrevTotal = 0;
        }
        fx += bw + 2 * s;
        bw = g.textWidth("Copy chat", 12.5f * s) + 16 * s;
        if (ui.button("ai-copyall", Rect(fx, fy, bw, footH), "Copy chat", BTN_FLAT)) {
            SDL_SetClipboardText(transcriptText(msgs, agentName(agentKind)).c_str());
            ui.toast("Chat copied");
        }
        ui.tooltip(Rect(fx, fy, bw, footH), "Copy the whole conversation. Tip: drag over any text to select it, then ⌘C / Ctrl+C.");
        fx += bw + 2 * s;
    }
    std::string mcpLabel = x + w - fx > 210 * s ? "Copy MCP config for other apps" : "MCP config";
    float mw = g.textWidth(mcpLabel, 14 * s) + 16 * s;
    if (ui.button("ai-mcp", Rect(x + w - mw, fy, mw, footH), mcpLabel, BTN_FLAT)) {
        SDL_SetClipboardText(standaloneMcpConfig().c_str());
        ui.toast("MCP config copied — paste it into Claude Desktop, Cursor, Conductor or any MCP client.");
    }
    ui.tooltip(Rect(x + w - mw, fy, mw, footH), "Use designElectronics from Claude Desktop, Cursor or any MCP client");
}
