// designElectronics — probes (signals over time) and living specs. See probe.h.
#include "probe.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <map>

#include "partlib.h"
#include "tools.h"

namespace {

std::string lower(std::string s) {
    for (auto& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

const PartInst* partByLabel(const Document& doc, const std::string& l) {
    for (auto& p : doc.parts) if (p.label == l || std::to_string(p.id) == l) return &p;
    for (auto& p : doc.parts) if (lower(p.label) == lower(l)) return &p;
    return nullptr;
}

int pinByName(const PartInst& p, const std::string& tok) {
    const auto& pins = p.def->pins;
    for (size_t i = 0; i < pins.size(); i++) if (pins[i].id == tok || pins[i].name == tok) return (int)i;
    for (size_t i = 0; i < pins.size(); i++) if (lower(pins[i].id) == lower(tok) || lower(pins[i].name) == lower(tok)) return (int)i;
    for (size_t i = 0; i < pins.size(); i++) {
        std::string n = lower(pins[i].name);
        if (!n.empty() && n[0] == '~') n.erase(0, 1);
        if (n == lower(tok) || n.rfind(lower(tok) + "/", 0) == 0 || n.rfind(lower(tok) + " ", 0) == 0) return (int)i;
    }
    return -1;
}

// What a reference points at: a part's own output (LED brightness, motor activity) or a net's voltage.
struct Target {
    int part = -1;  // part output
    int net = -1;   // net voltage
    std::string qty, unit;  // a named reading of the part ("rpm", "thrust"…)
};

bool resolve(const Document& doc, const Connectivity& c, const std::string& ref, Target& t, std::string* err) {
    size_t dot = ref.find('.');
    if (dot != std::string::npos) {
        const PartInst* p = partByLabel(doc, ref.substr(0, dot));
        if (!p) { if (err) *err = "no part '" + ref.substr(0, dot) + "' in the design"; return false; }
        std::string what = ref.substr(dot + 1);
        for (auto& q : simQuantities(p->def->sim))
            if (lower(what) == q.name) { t.part = p->id; t.qty = q.name; t.unit = q.unit; return true; }
        int pin = pinByName(*p, what);
        if (pin < 0) {
            std::string list;
            for (size_t i = 0; i < p->def->pins.size() && i < 40; i++) list += (i ? ", " : "") + p->def->pins[i].name;
            std::string readings;
            for (auto& q : simQuantities(p->def->sim)) readings += (readings.empty() ? "" : ", ") + p->label + "." + q.name + " (" + q.what + ")";
            if (err) *err = p->label + " has no pin '" + what + "' (pins: " + list + ")" + (readings.empty() ? "" : "; readings: " + readings);
            return false;
        }
        t.net = c.netOf(p->id, pin);
        if (t.net < 0) { if (err) *err = ref + " isn't connected to anything"; return false; }
        return true;
    }
    if (const PartInst* p = partByLabel(doc, ref)) { t.part = p->id; return true; }
    for (int n = 0; n < c.numNets(); n++) if (c.netName(n) == ref) { t.net = n; return true; }
    if (err) *err = "unknown signal '" + ref + "': use a part label (\"LED1\"), a pin (\"U1.OUT\") or a net name";
    return false;
}

std::string sparkline(const std::vector<float>& v, float lo, float hi, int width) {
    static const char* bars[] = {"▁", "▂", "▃", "▄", "▅", "▆", "▇", "█"};
    std::string out;
    if (v.empty()) return out;
    int w = std::min(width, (int)v.size());
    for (int i = 0; i < w; i++) {
        size_t a = v.size() * (size_t)i / (size_t)w, b = std::max(a + 1, v.size() * (size_t)(i + 1) / (size_t)w);
        double sum = 0;
        for (size_t k = a; k < b; k++) sum += v[k];
        double m = sum / (double)(b - a);
        int idx = hi - lo < 1e-6f ? (hi > 0.05f ? 7 : 0) : (int)std::lround((m - lo) / (hi - lo) * 7);
        out += bars[std::clamp(idx, 0, 7)];
    }
    return out;
}

void analyse(Trace& t) {
    if (t.v.empty()) return;
    t.min = *std::min_element(t.v.begin(), t.v.end());
    t.max = *std::max_element(t.v.begin(), t.v.end());
    double sum = 0;
    for (float x : t.v) sum += x;
    t.mean = (float)(sum / (double)t.v.size());
    float range = t.max - t.min;
    float mid = t.min + range / 2;
    size_t above = 0;
    for (float x : t.v) if (x > mid) above++;
    t.duty = range > 0.05f ? (double)above / (double)t.v.size() : (t.mean > 0.05f ? 1 : 0);
    // rising edges with hysteresis
    std::vector<double> rises;
    if (range > 0.05f) {
        float hiT = t.min + range * 0.6f, loT = t.min + range * 0.4f;
        bool high = t.v[0] > mid;
        for (size_t i = 1; i < t.v.size(); i++) {
            if (!high && t.v[i] > hiT) { high = true; rises.push_back((double)i * t.dt); }
            else if (high && t.v[i] < loT) high = false;
        }
    }
    t.cycles = rises.size() >= 2 ? (int)rises.size() - 1 : 0;
    t.freq = t.cycles ? t.cycles / (rises.back() - rises.front()) : 0;
    t.wave = sparkline(t.v, std::min(t.min, 0.f), t.max, 48);
}

std::string fmt(double v, const char* unit) {
    char b[48];
    double a = std::fabs(v);
    snprintf(b, sizeof b, a >= 100 ? "%.0f%s" : a >= 10 ? "%.1f%s" : "%.2f%s", v, unit);
    return b;
}

}  // namespace

bool probeResolve(const Document& doc, const Connectivity& c, const std::string& ref, std::string* err) {
    Target t;
    return resolve(doc, c, ref, t, err);
}

ProbeRun probe(const Document& doc, const Connectivity& c, const std::vector<std::string>& refs, double seconds, double settle,
               const std::set<int>& pressed) {
    ProbeRun run;
    std::vector<Target> targets(refs.size());
    for (size_t i = 0; i < refs.size(); i++) {
        Trace t;
        t.ref = refs[i];
        resolve(doc, c, refs[i], targets[i], nullptr);
        t.unit = targets[i].net >= 0 ? "V" : targets[i].unit;
        run.traces.push_back(t);
    }
    Simulator sim;
    const double dt = 0.004;
    seconds = std::clamp(seconds, 0.05, 30.0);
    settle = std::clamp(settle, 0.0, 10.0);
    std::set<int> damaged;
    std::set<std::string> warnings;
    for (double tt = 0; tt < settle - 1e-9; tt += 0.02) sim.step(doc, c, pressed, std::min(0.02, settle - tt));
    int n = (int)std::lround(seconds / dt);
    for (int k = 0; k < n; k++) {
        SimResult r = sim.step(doc, c, pressed, dt);
        for (int id : r.damaged) damaged.insert(id);
        for (auto& w : r.warnings) warnings.insert(w);
        for (size_t i = 0; i < targets.size(); i++) {
            Trace& t = run.traces[i];
            t.dt = dt;
            const Target& g = targets[i];
            float v = 0;
            if (g.net >= 0) v = g.net < (int)r.netVoltage.size() ? (float)r.netVoltage[(size_t)g.net] : 0;
            else if (!g.qty.empty()) {
                auto it = r.quantities.find(g.part);
                if (it != r.quantities.end()) if (auto q = it->second.find(g.qty); q != it->second.end()) v = q->second;
            } else if (g.part >= 0) {
                if (auto it = r.brightness.find(g.part); it != r.brightness.end()) { v = it->second; if (t.unit.empty()) t.unit = "brightness"; }
                else if (auto a = r.activity.find(g.part); a != r.activity.end()) { v = a->second; if (t.unit.empty()) t.unit = "activity"; }
                else if (auto s = r.segments.find(g.part); s != r.segments.end() && !s->second.empty()) {
                    float m = 0;
                    for (float x : s->second) m = std::max(m, x);
                    v = m;
                    if (t.unit.empty()) t.unit = "brightness";
                }
            }
            t.v.push_back(v);
        }
    }
    for (auto& t : run.traces) {
        if (t.unit.empty()) t.unit = "brightness";
        analyse(t);
    }
    for (int id : damaged) if (const PartInst* p = doc.part(id)) run.damaged.push_back(p->label);
    run.warnings.assign(warnings.begin(), warnings.end());
    return run;
}

std::string specDescribe(const Spec& s) {
    bool volts = s.signal.find('.') != std::string::npos || (s.signal.size() > 1 && s.signal[0] == 'N' && std::isdigit((unsigned char)s.signal[1]));
    const char* vu = volts ? " V" : "";
    auto range = [&](const char* unit, double scale) {
        if (s.hi > 0) return fmt(s.lo * scale, "") + "–" + fmt(s.hi * scale, unit);
        return "≥ " + fmt(s.lo * scale, unit);
    };
    if (s.check == "frequency") return s.signal + " blinks at " + range(" Hz", 1);
    if (s.check == "duty") return s.signal + " is on " + range("%", 100) + " of the time";
    if (s.check == "mean") return s.signal + " averages " + range(vu, 1);
    if (s.check == "range") return s.signal + " stays within " + fmt(s.lo, "") + "–" + fmt(s.hi, vu);
    if (s.check == "swing") return s.signal + " swings by " + range(vu, 1);
    if (s.check == "no_damage") return "No part is overloaded";
    return s.signal + " " + s.check;
}

std::vector<SpecResult> checkSpecs(const Document& doc, const Connectivity& c) {
    std::vector<SpecResult> out(doc.specs.size());
    std::vector<std::string> refs;
    std::map<std::string, size_t> index;
    double seconds = 2;
    for (size_t i = 0; i < doc.specs.size(); i++) {
        const Spec& s = doc.specs[i];
        if (s.check == "no_damage") continue;
        std::string err;
        if (!probeResolve(doc, c, s.signal, &err)) { out[i].error = true; out[i].measured = err; continue; }
        if (!index.count(s.signal)) { index[s.signal] = refs.size(); refs.push_back(s.signal); }
        if (s.check == "frequency" && s.lo > 0) seconds = std::max(seconds, std::min(10.0, 4 / s.lo));  // see a few cycles
    }
    ProbeRun run = probe(doc, c, refs, seconds, 0.5);
    for (size_t i = 0; i < doc.specs.size(); i++) {
        const Spec& s = doc.specs[i];
        SpecResult& r = out[i];
        if (r.error) continue;
        auto inRange = [&](double v) { return v >= s.lo - 1e-9 && (s.hi <= 0 || v <= s.hi + 1e-9); };
        if (s.check == "no_damage") {
            r.pass = run.damaged.empty();
            r.measured = r.pass ? "OK" : "overloaded: ";
            for (size_t k = 0; k < run.damaged.size(); k++) r.measured += (k ? ", " : "") + run.damaged[k];
            continue;
        }
        const Trace& t = run.traces[index[s.signal]];
        std::string unitStr = t.unit == "V" ? " V" : (t.unit.empty() || t.unit == "brightness" || t.unit == "activity") ? "" : (t.unit == "%" ? "%" : " " + t.unit);
        const char* u = unitStr.c_str();
        r.wave = t.wave;
        if (!t.v.empty()) {
            float lo = std::min(t.min, 0.f), hi = std::max(t.max, lo + 1e-3f);
            size_t w = std::min<size_t>(48, t.v.size());
            for (size_t k = 0; k < w; k++) {
                size_t a = t.v.size() * k / w, b = std::max(a + 1, t.v.size() * (k + 1) / w);
                double sum = 0;
                for (size_t q = a; q < b; q++) sum += t.v[q];
                r.shape.push_back(std::clamp((float)((sum / (double)(b - a) - lo) / (hi - lo)), 0.f, 1.f));
            }
        }
        if (s.check == "frequency") {
            r.pass = inRange(t.freq);
            r.value = t.freq; r.unit = " Hz";
            r.measured = t.freq > 0 ? fmt(t.freq, " Hz") : (t.mean > 0.05f ? "steady, not blinking (" + fmt(t.mean, u) + ")" : "off, not blinking");
        } else if (s.check == "duty") {
            r.pass = inRange(t.duty);
            r.value = t.duty * 100; r.unit = "%";
            r.measured = fmt(t.duty * 100, "%");
        } else if (s.check == "mean") {
            r.pass = inRange(t.mean);
            r.value = t.mean; r.unit = u;
            r.measured = fmt(t.mean, u);
        } else if (s.check == "range") {
            r.pass = t.min >= s.lo - 1e-6 && t.max <= s.hi + 1e-6;
            r.value = t.max; r.unit = u;
            r.measured = fmt(t.min, "") + "–" + fmt(t.max, u);
        } else if (s.check == "swing") {
            r.pass = inRange(t.max - t.min);
            r.value = t.max - t.min; r.unit = u;
            r.measured = fmt(t.max - t.min, u);
        } else {
            r.error = true;
            r.measured = "unknown check '" + s.check + "'";
        }
    }
    return out;
}

std::string fmtValue(double v, const std::string& unit) { return fmt(v, unit.c_str()); }

namespace {
double tolerancePct(const PartInst& p, double def) {
    std::string t = p.prop("tolerance");
    for (size_t i = 0; i < t.size(); i++)
        if (std::isdigit((unsigned char)t[i])) return std::clamp(std::atof(t.c_str() + i), 0.01, 80.0);
    return def;
}
std::string pctLabel(const char* what, int dir, double pct) {
    char b[64];
    snprintf(b, sizeof b, "%s %s%.0f%%", what, dir > 0 ? "+" : "−", pct);
    return b;
}
}  // namespace

StressResult stressSpecs(const Document& doc) {
    StressResult out;
    out.specs.resize(doc.specs.size());
    if (doc.specs.empty()) return out;
    // what varies
    double rTol = 0, cTol = 0, lTol = 0, vTol = 0;
    for (auto& p : doc.parts) {
        const std::string& m = p.def->sim;
        if (m == "resistor") rTol = std::max(rTol, tolerancePct(p, 5));
        else if (m == "capacitor") cTol = std::max(cTol, tolerancePct(p, p.type.find("electrolytic") != std::string::npos ? 20 : 10));
        else if (m == "inductor") lTol = std::max(lTol, tolerancePct(p, 10));
        else if (m == "battery") vTol = 10;
    }
    std::vector<std::string> axes;
    auto pct = [](double v) { char b[16]; snprintf(b, sizeof b, "%g%%", v); return std::string(b); };
    if (rTol > 0) axes.push_back("resistors ±" + pct(rTol));
    if (cTol > 0) axes.push_back("capacitors ±" + pct(cTol));
    if (lTol > 0) axes.push_back("inductors ±" + pct(lTol));
    if (vTol > 0) axes.push_back("supply ±" + pct(vTol));
    for (size_t i = 0; i < axes.size(); i++) out.axes += (i ? ", " : "") + axes[i];
    std::vector<int> rD = rTol > 0 ? std::vector<int>{-1, 1} : std::vector<int>{0};
    std::vector<int> cD = cTol > 0 ? std::vector<int>{-1, 1} : std::vector<int>{0};
    std::vector<int> lD = lTol > 0 ? std::vector<int>{-1, 1} : std::vector<int>{0};
    std::vector<int> vD = vTol > 0 ? std::vector<int>{-1, 0, 1} : std::vector<int>{0};
    Connectivity c;
    c.build(doc);  // values don't change the netlist
    bool first = true;
    auto scaled = [](const std::string& v, double def, double f) {
        char b[48];
        snprintf(b, sizeof b, "%.6g", parseSI(v, def) * f);
        return std::string(b);
    };
    for (int rd : rD) for (int cd : cD) for (int ld : lD) for (int vd : vD) {
        Document d = doc;
        std::string label;
        auto addLabel = [&](const std::string& t) { label += (label.empty() ? "" : ", ") + t; };
        if (rd) addLabel(pctLabel("resistors", rd, rTol));
        if (cd) addLabel(pctLabel("capacitors", cd, cTol));
        if (ld) addLabel(pctLabel("inductors", ld, lTol));
        for (auto& p : d.parts) {
            const std::string& m = p.def->sim;
            if (m == "resistor" && rd) p.props["resistance"] = scaled(p.prop("resistance"), 220, 1 + rd * tolerancePct(p, 5) / 100);
            else if (m == "capacitor" && cd) {
                double t = tolerancePct(p, p.type.find("electrolytic") != std::string::npos ? 20 : 10);
                p.props["capacitance"] = scaled(p.prop("capacitance"), 1e-7, 1 + cd * t / 100);
            } else if (m == "inductor" && ld) p.props["inductance"] = scaled(p.prop("inductance"), 1e-3, 1 + ld * tolerancePct(p, 10) / 100);
            else if (m == "battery" && vd) {
                double v = parseSI(p.prop("voltage"), 9) * (1 + vd * vTol / 100);
                p.props["voltage"] = fmt(v, "");
                if (label.find("supply") == std::string::npos) addLabel("supply " + fmt(v, " V"));
            }
        }
        if (label.empty()) label = "nominal";
        auto res = checkSpecs(d, c);
        out.corners++;
        for (size_t i = 0; i < res.size(); i++) {
            auto& per = out.specs[i];
            if (res[i].error) continue;
            if (first || res[i].unit != per.unit) { per.lo = per.hi = res[i].value; per.unit = res[i].unit; }
            per.lo = std::min(per.lo, res[i].value);
            per.hi = std::max(per.hi, res[i].value);
            if (!res[i].pass && per.holds) {
                per.holds = false;
                per.failsAt = label;
                per.failMeasured = res[i].measured;
            }
        }
        first = false;
    }
    return out;
}
