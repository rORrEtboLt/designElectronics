// designElectronics — scripted demo recordings for release videos:
//
//   designElectronics --demo SCRIPT.txt OUT.mp4 [--size WxH]
//
// Plays a scene script one frame at a time (pointer glides, clicks, keys,
// captions, title cards, camera moves), draws a visible pointer with click
// ripples, and pipes every frame to ffmpeg (libx264, 1920 px wide, 30 fps).
// A developer tool: needs ffmpeg on the PATH; desktop builds only.
//
// Script: one command per line, "<frame> cmd args" (absolute) or "+<frames> cmd args"
// (after the previous line). '#' starts a comment. Commands:
//   example N            load built-in example N        size W H      window size (points)
//   title Big | small    full-screen title card          notitle       fade it out
//   caption text         lower-third caption             nocaption
//   move pin P K F       glide the pointer to pin K of part P (index in doc.parts) over F frames
//   move part P F        … to the middle of part P       move screen X Y F   … to window point X,Y
//   move world X Y F     … to a design point (mils)
//   down / up / click / rclick                           key NAME [cmd|shift]  (esc enter backspace 0-9 a-z)
//   select P / deselect  fritzing FILE (selected part takes its look)
//   nowires (drop breadboard wires)  nonotes  view bb|sch|pcb      zoom P F (frame part P) / fit F   sim on|off     end
#include "demo.h"

#include <cctype>
#include <cmath>
#include <cstdio>
#include <sstream>

#include "app.h"
#include "logo.h"

#if !defined(SDL_PLATFORM_IOS) && !defined(SDL_PLATFORM_ANDROID) && !defined(__EMSCRIPTEN__)
#define DE_DEMO 1
#endif
#ifdef _WIN32
#define popen _popen
#define pclose _pclose
#define DE_PIPE_MODE "wb"
#else
#define DE_PIPE_MODE "w"
#endif

namespace {

struct Cmd {
    int frame = 0;
    std::string name;
    std::vector<std::string> args;
    std::string rest;  // text after the command name
};

struct Glide {
    Vec2 from, to;  // window points
    int start = 0, frames = 0;
    bool active = false;
};

struct CamGlide {
    Camera from, to;
    int start = 0, frames = 0;
    bool active = false;
};

struct Demo {
    std::vector<Cmd> cmds;
    size_t next = 0;
    std::string out;
    int frame = -1, endFrame = 1 << 30;
    int w = 1600, h = 900;
    FILE* pipe = nullptr;
    int outW = 1920, outH = 1080;
    std::vector<uint8_t> buf;
    Uint64 nextTick = 0;
    // overlay state
    Vec2 mouse{800, 450};
    bool down = false;
    Glide glide;
    CamGlide camGlide;
    std::string caption, title, subtitle;
    float captionA = 0, titleA = 0;
    bool captionOn = false, titleOn = false;
    std::vector<std::pair<Vec2, int>> ripples;  // where, frame
    bool started = false;
} g_demo;

bool g_active = false;

float ease(float t) { t = std::clamp(t, 0.f, 1.f); return t * t * (3 - 2 * t); }

float density(App* app) { return app->win ? SDL_GetWindowPixelDensity(app->win) : 1.f; }

void send(App* app, SDL_Event& e) { app->event(e); }

void motion(App* app, Vec2 p) {
    SDL_Event e{};
    e.type = SDL_EVENT_MOUSE_MOTION;
    e.motion.windowID = SDL_GetWindowID(app->win);
    e.motion.x = p.x;
    e.motion.y = p.y;
    e.motion.state = g_demo.down ? SDL_BUTTON_LMASK : 0;
    send(app, e);
}

void button(App* app, bool down, int which) {
    SDL_Event e{};
    e.type = down ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
    e.button.windowID = SDL_GetWindowID(app->win);
    e.button.button = (Uint8)which;
    e.button.down = down;
    e.button.clicks = 1;
    e.button.x = g_demo.mouse.x;
    e.button.y = g_demo.mouse.y;
    send(app, e);
}

SDL_Keycode keyOf(const std::string& k) {
    if (k == "esc") return SDLK_ESCAPE;
    if (k == "enter") return SDLK_RETURN;
    if (k == "backspace") return SDLK_BACKSPACE;
    if (k == "delete") return SDLK_DELETE;
    if (k.size() == 1) return (SDL_Keycode)std::tolower((unsigned char)k[0]);
    return 0;
}

Vec2 worldToPoints(App* app, Vec2 w) { return app->toScreen(w) / density(app); }

void startGlide(Vec2 to, int frames) {
    g_demo.glide = {g_demo.mouse, to, g_demo.frame, std::max(1, frames), true};
}

void startCam(App* app, Camera to, int frames) {
    g_demo.camGlide = {app->cam[app->view], to, g_demo.frame, std::max(1, frames), true};
}

Camera framing(App* app, Rect r) {
    Camera c;
    Rect vp = app->rCanvas;
    c.zoom = std::min(vp.w / r.w, vp.h / r.h);
    c.pan = vp.center() - r.center() * c.zoom;
    c.valid = true;
    return c;
}

// A part by type name ("breadboard", "esp32_devkit") or index into doc.parts.
size_t partRef(App* app, const std::string& r) {
    if (!r.empty() && std::isdigit((unsigned char)r[0])) return (size_t)std::atoi(r.c_str());
    for (size_t i = 0; i < app->doc.parts.size(); i++)
        if (app->doc.parts[i].type == r) return i;
    printf("demo: no part %s\n", r.c_str());
    return app->doc.parts.size();
}

void run(App* app, const Cmd& c) {
    auto num = [&](size_t i, float d = 0) { return i < c.args.size() ? (float)std::atof(c.args[i].c_str()) : d; };
    const std::string& n = c.name;
    if (n == "example") {
        app->doc.clear();
        examples()[(size_t)num(0)].build(app->doc);
        app->doc.syncWireEnds();
        app->doc.touch();
        app->savedRevision = app->doc.revision;
        app->undoStack.clear();
        app->selParts.clear(); app->selWires.clear(); app->selNotes.clear();
        app->view = BB;
        for (auto& cm : app->cam) cm.valid = false;
        app->simOn = false;
        app->filePath.clear();
    } else if (n == "nowires") {  // start from bare parts, to wire them up on camera
        std::vector<Wire> keep;
        for (auto& w : app->doc.wires) if (w.view != BB) keep.push_back(w);
        app->doc.wires = keep;
        app->doc.touch();
    } else if (n == "nonotes") {  // hide the example's sticky notes for a cleaner shot
        app->doc.notes.clear();
        app->doc.touch();
    } else if (n == "size") {
        SDL_SetWindowSize(app->win, (int)num(0), (int)num(1));
    } else if (n == "title") {
        size_t bar = c.rest.find('|');
        g_demo.title = bar == std::string::npos ? c.rest : c.rest.substr(0, bar);
        g_demo.subtitle = bar == std::string::npos ? "" : c.rest.substr(bar + 1);
        while (!g_demo.title.empty() && g_demo.title.back() == ' ') g_demo.title.pop_back();
        while (!g_demo.subtitle.empty() && g_demo.subtitle[0] == ' ') g_demo.subtitle.erase(0, 1);
        g_demo.titleOn = true;
    } else if (n == "notitle") {
        g_demo.titleOn = false;
    } else if (n == "caption") {
        g_demo.caption = c.rest;
        g_demo.captionOn = true;
        g_demo.captionA = std::min(g_demo.captionA, 0.35f);  // quick re-fade for a new line
    } else if (n == "nocaption") {
        g_demo.captionOn = false;
    } else if (n == "move") {
        std::string what = c.args.empty() ? "" : c.args[0];
        Vec2 to = g_demo.mouse;
        int frames = 20;
        if (what == "pin" && c.args.size() >= 4) {  // pin by index, id or name ("j20", "GPIO2")
            size_t pi = partRef(app, c.args[1]);
            if (pi < app->doc.parts.size()) {
                const PartInst& p = app->doc.parts[pi];
                int k = -1;
                for (size_t i = 0; i < p.def->pins.size(); i++)
                    if (p.def->pins[i].id == c.args[2] || p.def->pins[i].name == c.args[2]) { k = (int)i; break; }
                if (k < 0 && std::isdigit((unsigned char)c.args[2][0])) k = (int)num(2);
                if (k >= 0 && k < (int)p.def->pins.size()) to = worldToPoints(app, p.pinPos(k, app->view));
                else printf("demo: no pin %s on part %zu\n", c.args[2].c_str(), pi);
            }
            frames = (int)num(3);
        } else if (what == "part" && c.args.size() >= 3) {
            size_t pi = partRef(app, c.args[1]);
            if (pi < app->doc.parts.size()) to = worldToPoints(app, app->doc.parts[pi].worldBounds(app->view).center());
            frames = (int)num(2);
        } else if (what == "screen" && c.args.size() >= 4) {
            to = {num(1), num(2)};
            frames = (int)num(3);
        } else if (what == "world" && c.args.size() >= 4) {
            to = worldToPoints(app, {num(1), num(2)});
            frames = (int)num(3);
        }
        startGlide(to, frames);
    } else if (n == "down") {
        g_demo.down = true;
        button(app, true, SDL_BUTTON_LEFT);
        g_demo.ripples.push_back({g_demo.mouse, g_demo.frame});
    } else if (n == "up") {
        g_demo.down = false;
        button(app, false, SDL_BUTTON_LEFT);
    } else if (n == "click") {
        button(app, true, SDL_BUTTON_LEFT);
        button(app, false, SDL_BUTTON_LEFT);
        g_demo.ripples.push_back({g_demo.mouse, g_demo.frame});
    } else if (n == "rclick") {
        button(app, true, SDL_BUTTON_RIGHT);
        button(app, false, SDL_BUTTON_RIGHT);
        g_demo.ripples.push_back({g_demo.mouse, g_demo.frame});
    } else if (n == "key") {
        SDL_Event e{};
        e.type = SDL_EVENT_KEY_DOWN;
        e.key.windowID = SDL_GetWindowID(app->win);
        e.key.key = keyOf(c.args.empty() ? "" : c.args[0]);
        e.key.mod = 0;
        for (size_t i = 1; i < c.args.size(); i++) {
            if (c.args[i] == "cmd") e.key.mod |= SDL_KMOD_GUI;
            if (c.args[i] == "shift") e.key.mod |= SDL_KMOD_SHIFT;
        }
        e.key.down = true;
        send(app, e);
        SDL_Event u = e;
        u.type = SDL_EVENT_KEY_UP;
        u.key.down = false;
        u.key.mod = 0;
        send(app, u);
    } else if (n == "select") {
        size_t pi = partRef(app, c.args.empty() ? "" : c.args[0]);
        if (pi < app->doc.parts.size()) { app->selParts = {app->doc.parts[pi].id}; app->selWires.clear(); app->selNotes.clear(); }
    } else if (n == "deselect") {
        app->selParts.clear(); app->selWires.clear(); app->selNotes.clear();
    } else if (n == "fritzing") {
        app->fritzingAsLook = !app->selParts.empty();
        app->importFritzing(c.rest);
    } else if (n == "view") {
        std::string v = c.args.empty() ? "bb" : c.args[0];
        app->setView(v == "sch" ? SCH : v == "pcb" ? PCB : BB);
    } else if (n == "zoom" && c.args.size() >= 2) {  // zoom P[+Q…] F [margin]: frame those parts
        float x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f;
        std::string list = c.args[0] + "+";
        for (size_t a = 0, b; (b = list.find('+', a)) != std::string::npos; a = b + 1) {
            size_t pi = partRef(app, list.substr(a, b - a));
            if (pi >= app->doc.parts.size()) continue;
            Rect q = app->doc.parts[pi].worldBounds(app->view);
            x0 = std::min(x0, q.x); y0 = std::min(y0, q.y); x1 = std::max(x1, q.r()); y1 = std::max(y1, q.b());
        }
        if (x1 > x0) {
            Rect r(x0, y0, x1 - x0, y1 - y0);
            float m = num(2, 0.35f);
            r = Rect(r.x - r.w * m, r.y - r.h * m, r.w * (1 + 2 * m), r.h * (1 + 2 * m));
            startCam(app, framing(app, r), (int)num(1));
        }
    } else if (n == "frame" && c.args.size() >= 5) {  // frame X Y W H F: glide the camera to a design rectangle (mils)
        startCam(app, framing(app, Rect(num(0), num(1), num(2), num(3))), (int)num(4));
    } else if (n == "fit") {
        Camera saved = app->cam[app->view];
        app->fitView(app->view, app->rCanvas);
        Camera goal = app->cam[app->view];
        app->cam[app->view] = saved;
        startCam(app, goal, (int)num(0, 20));
    } else if (n == "sim") {
        bool on = c.args.empty() || c.args[0] == "on";
        if (on != app->simOn) app->toggleSim();
    } else if (n == "end") {
        g_demo.endFrame = g_demo.frame;
    } else {
        printf("demo: unknown command '%s'\n", n.c_str());
    }
}

void drawOverlay(App* app) {
    Gfx& g = app->g;
    float s = app->ui.s, d = density(app);
    int W = 0, H = 0;
    SDL_GetCurrentRenderOutputSize(app->ren, &W, &H);
    // caption: top of the canvas, clear of the routing hint bar
    if (g_demo.captionA > 0.01f && !g_demo.caption.empty()) {
        float px = 21 * s;
        float tw = g.textWidth(g_demo.caption, px) + 56 * s;
        float a = g_demo.captionA;
        Rect r(app->rCanvas.center().x - tw / 2, app->rCanvas.y + 22 * s - (1 - a) * 12 * s, tw, 54 * s);
        g.fillRoundRect(Rect(r.x, r.y + 3 * s, r.w, r.h), 27 * s, rgba(0, 0, 0, (int)(60 * a)));
        g.fillRoundRect(r, 27 * s, rgba(22, 26, 36, (int)(238 * a)));
        g.fillCircle({r.x + 26 * s, r.center().y}, 5 * s, rgba(70, 150, 255, (int)(255 * a)));
        g.text({r.x + 40 * s, r.center().y}, g_demo.caption, px, rgba(255, 255, 255, (int)(255 * a)), 0);
    }
    // pointer and click ripples
    for (auto& rp : g_demo.ripples) {
        float t = (float)(g_demo.frame - rp.second) / 14.f;
        if (t < 0 || t > 1) continue;
        Vec2 c = rp.first * d;
        g.strokeCircle(c, (8 + 26 * t) * s, 3 * s, rgba(70, 150, 255, (int)(220 * (1 - t))));
        g.fillCircle(c, (8 + 26 * t) * s, rgba(70, 150, 255, (int)(50 * (1 - t))));
    }
    if (!g_demo.titleOn && g_demo.titleA < 0.99f) {
        Vec2 p = g_demo.mouse * d;
        float k = 1.15f * s;
        std::vector<Vec2> arrow = {{0, 0}, {0, 21}, {5, 16}, {9, 25}, {12.5f, 23.5f}, {8.5f, 15}, {15, 15}};
        std::vector<Vec2> pts, shadow;
        for (auto& q : arrow) { pts.push_back(p + q * k); shadow.push_back(p + q * k + Vec2(1.5f, 2.5f) * s); }
        g.fillPoly(shadow, rgba(0, 0, 0, 70));
        g.fillPoly(pts, rgba(255, 255, 255));
        g.polyline(pts, 1.6f * s, rgba(20, 20, 24), true);
    }
    // title card
    if (g_demo.titleA > 0.01f) {
        float a = g_demo.titleA;
        g.fillRect(Rect(0, 0, (float)W, (float)H), rgba(13, 17, 27, (int)(255 * a)));
        g.radialGlow({W * 0.5f, H * 0.40f}, H * 0.55f, rgba(40, 110, 255, (int)(70 * a)));
        float L = H * 0.17f;
        Rect lr(W * 0.5f - L / 2, H * 0.40f - L - H * 0.04f, L, L);
        drawLogo(g, lr, a);
        g.text({W * 0.5f, H * 0.52f}, g_demo.title, H * 0.068f, rgba(255, 255, 255, (int)(255 * a)), 1);
        if (!g_demo.subtitle.empty()) g.text({W * 0.5f, H * 0.62f}, g_demo.subtitle, H * 0.034f, rgba(170, 190, 225, (int)(255 * a)), 1);
    }
}

void writeFrame(SDL_Surface* s) {
    if (!g_demo.pipe) return;
    SDL_Surface* c = SDL_ConvertSurface(s, SDL_PIXELFORMAT_RGBA32);
    if (!c) return;
    int ow = g_demo.outW, oh = g_demo.outH;
    g_demo.buf.assign((size_t)ow * oh * 4, 0);
    double rx = (double)c->w / ow, ry = (double)c->h / oh;
    const uint8_t* src = (const uint8_t*)c->pixels;
    for (int y = 0; y < oh; y++) {
        int y0 = (int)(y * ry), y1 = std::max(y0 + 1, std::min(c->h, (int)((y + 1) * ry)));
        for (int x = 0; x < ow; x++) {
            int x0 = (int)(x * rx), x1 = std::max(x0 + 1, std::min(c->w, (int)((x + 1) * rx)));
            unsigned acc[3] = {0, 0, 0}, n = 0;
            for (int yy = y0; yy < y1; yy++)
                for (int xx = x0; xx < x1; xx++, n++) {
                    const uint8_t* p = src + (size_t)yy * c->pitch + (size_t)xx * 4;
                    acc[0] += p[0]; acc[1] += p[1]; acc[2] += p[2];
                }
            uint8_t* o = &g_demo.buf[((size_t)y * ow + x) * 4];
            o[0] = (uint8_t)(acc[0] / n); o[1] = (uint8_t)(acc[1] / n); o[2] = (uint8_t)(acc[2] / n); o[3] = 255;
        }
    }
    SDL_DestroySurface(c);
    fwrite(g_demo.buf.data(), 1, g_demo.buf.size(), g_demo.pipe);
}

}  // namespace

bool demoLoad(const std::string& scriptPath, const std::string& out, int w, int h, std::string* err) {
#ifndef DE_DEMO
    (void)scriptPath; (void)out; (void)w; (void)h;
    if (err) *err = "demo recording is a desktop-only tool";
    return false;
#else
    bool ok = false;
    std::string text = readTextFile(scriptPath, &ok);
    if (!ok) { if (err) *err = "cannot read " + scriptPath; return false; }
    std::istringstream in(text);
    std::string line;
    int last = 0;
    while (std::getline(in, line)) {
        size_t hash = line.find('#');
        if (hash != std::string::npos && line.compare(0, 8, "caption ") != 0) line = line.substr(0, hash);
        std::istringstream ls(line);
        std::string when;
        if (!(ls >> when)) continue;
        Cmd c;
        c.frame = when[0] == '+' ? last + std::atoi(when.c_str() + 1) : std::atoi(when.c_str());
        last = c.frame;
        ls >> c.name;
        std::getline(ls, c.rest);
        while (!c.rest.empty() && c.rest[0] == ' ') c.rest.erase(0, 1);
        std::istringstream as(c.rest);
        std::string a;
        while (as >> a) c.args.push_back(a);
        g_demo.cmds.push_back(c);
    }
    g_demo.out = out;
    if (w > 0) { g_demo.w = w; g_demo.h = h; }
    g_active = true;
    return true;
#endif
}

bool demoActive() { return g_active; }

bool demoFrame(App* app) {
#ifndef DE_DEMO
    (void)app;
    return false;
#else
    Demo& D = g_demo;
    if (!D.started) {
        D.started = true;
        SDL_SetWindowSize(app->win, D.w, D.h);
        app->overlayDraw = [app]() { drawOverlay(app); };
        app->frameTap = [](SDL_Surface* s) { writeFrame(s); };
        std::string cmd = "ffmpeg -loglevel error -y -f rawvideo -pix_fmt rgba -s " + std::to_string(D.outW) + "x" + std::to_string(D.outH) +
                          " -r 30 -i - -c:v libx264 -preset slow -crf 17 -pix_fmt yuv420p -movflags +faststart \"" + D.out + "\"";
        D.pipe = popen(cmd.c_str(), DE_PIPE_MODE);
        if (!D.pipe) { printf("demo: could not start ffmpeg\n"); return false; }
        D.mouse = {(float)D.w / 2, (float)D.h / 2};
        D.nextTick = SDL_GetTicksNS();
    }
    D.frame++;
    while (D.next < D.cmds.size() && D.cmds[D.next].frame <= D.frame) run(app, D.cmds[D.next++]);
    // pointer glide
    if (D.glide.active) {
        float t = (float)(D.frame - D.glide.start) / (float)D.glide.frames;
        D.mouse = lerp(D.glide.from, D.glide.to, ease(t));
        motion(app, D.mouse);
        if (t >= 1) D.glide.active = false;
    }
    if (D.camGlide.active) {
        float t = ease((float)(D.frame - D.camGlide.start) / (float)D.camGlide.frames);
        Camera& c = app->cam[app->view];
        Vec2 a = (app->rCanvas.center() - D.camGlide.from.pan) / D.camGlide.from.zoom;
        Vec2 b = (app->rCanvas.center() - D.camGlide.to.pan) / D.camGlide.to.zoom;
        c.zoom = std::exp(std::log(D.camGlide.from.zoom) + (std::log(D.camGlide.to.zoom) - std::log(D.camGlide.from.zoom)) * t);
        c.pan = app->rCanvas.center() - lerp(a, b, t) * c.zoom;
        c.valid = true;
        if (t >= 1) D.camGlide.active = false;
    }
    auto fade = [](float& a, bool on, float step) { a = std::clamp(a + (on ? step : -step), 0.f, 1.f); };
    fade(D.captionA, D.captionOn, 1.f / 8);
    fade(D.titleA, D.titleOn, 1.f / 12);
    if (D.frame > D.endFrame || (D.next >= D.cmds.size() && D.frame > (D.cmds.empty() ? 0 : D.cmds.back().frame) + 30)) {
        app->frameTap = nullptr;
        app->overlayDraw = nullptr;
        if (D.pipe) pclose(D.pipe);
        D.pipe = nullptr;
        printf("demo: %d frames (%.1f s) -> %s\n", D.frame, D.frame / 30.0, D.out.c_str());
        return false;
    }
    // real-time pacing, so simulation runs at its own speed in the video
    D.nextTick += 1000000000ull / 30;
    Uint64 now = SDL_GetTicksNS();
    if (D.nextTick > now) SDL_DelayPrecise(D.nextTick - now);
    else D.nextTick = now;
    return true;
#endif
}
