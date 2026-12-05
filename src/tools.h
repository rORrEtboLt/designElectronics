// designElectronics — autorouter, design-rule check, simulator, exporters, examples.
#pragma once
#include "arduino.h"
#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "doc.h"

// ---- PCB autorouter (grid A*, two layers with vias) ----
struct RouteResult {
    int routed = 0, failed = 0;
    std::string message;
};
RouteResult autoroute(Document& doc, const Connectivity& conn, bool ripUpAutorouted);

// ---- tidy wiring (tidy.cpp): right-angle runs on the grid, around parts ----
// Re-routes one wire with both ends on pins and marks it tidy; false if no route was found.
bool tidyWire(Document& doc, int wireId);
// Tidies the view's wires (or just `only`); returns how many were re-routed.
int tidyWires(Document& doc, int view, const std::set<int>* only = nullptr);

// ---- design rule check ----
struct DrcIssue {
    Vec2 pos;
    float radius = 30;
    std::string message;
};
std::vector<DrcIssue> runDrc(const Document& doc, const Connectivity& conn);

// ---- transient circuit simulator (see sim.cpp) ----
// Named readings a simulation model reports besides pin voltages: what `measure`
// and specs can read as "PART.name" (M1.rpm, BAT1.current…).
struct SimQuantity { const char* name; const char* unit; const char* what; };
const std::vector<SimQuantity>& simQuantities(const std::string& sim);

struct SimResult {
    bool ran = false;
    std::string message;
    double time = 0;                          // simulated seconds
    std::vector<double> netVoltage;           // per global net
    std::map<int, float> brightness;          // LED part id -> 0..1 (above 1 = overdriven)
    std::map<int, uint32_t> glow;             // RGB LED part id -> mixed colour
    std::map<int, std::vector<float>> segments;  // 7-segment / RGB part id -> per-LED brightness
    std::map<int, std::string> meterText;     // multimeter display
    std::map<int, float> activity;            // motor/buzzer/relay part id -> 0..1
    std::map<int, std::map<std::string, float>> quantities;  // part id -> named readings ("rpm", "thrust"…), see simQuantities
    std::set<int> damaged;                    // parts beyond their ratings (smoke!)
    std::vector<std::string> warnings;
    // boards running a program (part id ->)
    struct Code {
        bool running = false;
        int line = 0;              // line being executed
        int errorLine = 0;         // compile or runtime error (0 = none)
        std::string error;
    };
    std::map<int, Code> code;
    std::map<int, std::string> serial;       // new Serial output during this step
    std::map<int, ard::OledFrame> oled;      // OLED part id -> what the sketch drew on it
};

class Simulator {
public:
    Simulator();
    ~Simulator();
    Simulator(const Simulator&) = delete;
    Simulator& operator=(const Simulator&) = delete;
    void reset();
    void serialInput(int partId, const std::string& text);  // type into a board's Serial port
    // Advance the circuit by `seconds` of simulated time (1 ms steps, capped per call).
    SimResult step(const Document& doc, const Connectivity& conn, const std::set<int>& pressedButtons, double seconds);
    double time = 0;

private:
    struct Impl;
    Impl* impl_;
};

// Compile a board's program without running it (live syntax check). Returns false with the error line/message.
bool checkSketch(const PartInst& part, int& errorLine, std::string& error);

// Convenience: run a fresh simulation for `seconds` and return the final state.
SimResult simulate(const Document& doc, const Connectivity& conn, const std::set<int>& pressedButtons, double seconds = 0.5);

// Forward voltage of an LED colour in the real-time junction model; the SPICE export uses the
// same value so both engines agree at the operating point.
double ledForwardVoltage(const std::string& color);

// ---- exporters ----
bool exportGerberZip(const Document& doc, const Connectivity& conn, const std::string& zipPath, std::string* msg);
std::string exportSvg(const Document& doc, const Connectivity& conn, int view);
std::string exportBomCsv(const Document& doc);
std::string exportNetlistXml(const Document& doc, const Connectivity& conn);
struct SpiceOptions {
    enum Analysis { OP, TRAN, AC, DC } analysis = OP;
    double tstep = 1e-6, tstop = 1e-3;
    double fstart = 1.0, fstop = 1e6;
    int pointsPerDecade = 10;
    std::string dcSource;
    double dcStart = 0, dcStop = 5, dcStep = 0.5;
    bool externalDigital = false;
};
struct SpiceNetlist {
    std::string text;
    std::map<std::string,int> nodeNet;
    struct Ext { std::string srcName; int partId; int pin; double rout; };
    std::vector<Ext> externals;
    std::vector<std::string> skipped, warnings;
};
SpiceNetlist buildSpice(const Document&, const Connectivity&, const SpiceOptions& = SpiceOptions{});
std::string exportSpice(const Document& doc, const Connectivity& conn);
std::string exportSpice(const Document& doc, const Connectivity& conn, const SpiceOptions& options);

// Store-only ZIP writer (no compression library needed).
std::string makeZip(const std::vector<std::pair<std::string, std::string>>& files);

// MCP server: see mcp.h

// ---- example projects ----
struct Example {
    std::string title;
    std::function<void(Document&)> build;
};
const std::vector<Example>& examples();
