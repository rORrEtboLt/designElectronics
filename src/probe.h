// designElectronics — probes and living specs.
//
// A probe runs the simulator over time and summarises what a signal did: range, average,
// frequency, duty cycle and a small waveform. Specs are requirements stored in the design
// ("LED1 blinks at 1.5–2.5 Hz") that are checked against probes, by the AI that wrote
// them and live in the app whenever the circuit changes.
#pragma once
#include <set>
#include <string>
#include <vector>

#include "doc.h"

struct Trace {
    std::string ref, unit;       // "LED1" (brightness 0–1) or "U1.OUT" / "N3" (volts)
    std::vector<float> v;        // samples, `dt` apart, after the settle time
    double dt = 0.005;
    float min = 0, max = 0, mean = 0;
    double freq = 0;             // Hz, 0 when it doesn't oscillate
    double duty = 0;             // fraction of time above the midpoint
    int cycles = 0;
    std::string wave;            // sparkline, e.g. "▁▁██▁▁██"
};

struct ProbeRun {
    std::vector<Trace> traces;
    std::vector<std::string> damaged, warnings;
};

// Resolve "LED1", "U1.OUT", "U1.pin3" or a net name. Returns false with a helpful error.
bool probeResolve(const Document& doc, const Connectivity& c, const std::string& ref, std::string* err);
// Simulate `seconds` (after `settle` seconds of start-up) and trace every signal.
ProbeRun probe(const Document& doc, const Connectivity& c, const std::vector<std::string>& refs, double seconds, double settle,
               const std::set<int>& pressed = {});

struct SpecResult {
    bool pass = false;
    bool error = false;          // the spec can't be evaluated (unknown signal…)
    std::string measured;        // "1.98 Hz", "0–8.9 V"
    std::string wave;
    std::vector<float> shape;    // ~48 points, 0–1, for drawing the waveform
    double value = 0;            // the number the check compares (Hz, fraction, volts…)
    std::string unit;            // of `value`: " Hz", "%", " V", ""
};
std::string specDescribe(const Spec& s);  // "LED1 frequency 1.5–2.5 Hz"
// Check every spec of the design with one simulation run.
std::vector<SpecResult> checkSpecs(const Document& doc, const Connectivity& c);

// What-if: re-check the specs with part values at the edges of their tolerances (resistors,
// capacitors, inductors, supply voltage), all together in each direction.
struct StressResult {
    std::string axes;                  // "resistors ±5%, capacitors ±20%, supply ±10%"
    int corners = 0;
    struct Per {
        bool holds = true;             // passes at every corner
        double lo = 0, hi = 0;         // range of the measured value over the corners
        std::string unit;
        std::string failsAt;           // first failing corner, e.g. "resistors −5%, capacitors −20%, supply 8.1 V"
        std::string failMeasured;
    };
    std::vector<Per> specs;
};
StressResult stressSpecs(const Document& doc);
std::string fmtValue(double v, const std::string& unit);  // "2.13 Hz"
