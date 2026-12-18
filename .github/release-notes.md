Free, open-source electronics design for desktop and phone: breadboard, schematic and PCB views, live simulation, Gerber export, version history and an MCP server for AI assistants.

📖 **Documentation:** https://rorretbolt.github.io/designElectronics/ · 🌐 **Try it in your browser:** https://rorretbolt.github.io/designElectronics/#app

## What's new in 0.3.1

- **Fixed:** a newly placed part could connect itself to an unrelated part, with a ratsnest line that couldn't be removed ([#11](https://github.com/rORrEtboLt/designElectronics/issues/11)). In the views you aren't working in, new parts now go to an empty spot, clear of the breadboard and other parts. If an older design already has a stray line, open Breadboard or PCB view and drag the part off whatever it is sitting on.

## What's new in 0.3.0

**Wiring**
- Click a pin to start a wire, click to add corners, click a pin to finish. Wires run at right angles and snap to the nearest pin, which shows its name.
- Ground wires start black, supply wires red; 0–9 recolours selected wires (resistor colour code).
- Drag a straight run to slide it; middle-click a wire to add or remove a bend point. Tidy right-angle routing around parts in every view.

**Drawing and pictures**
- Rectangles, lines, circles, text and text boxes on the canvas, with stroke widths and dashed lines. Paste, drop or insert PNG, JPEG, GIF, BMP, WebP, PSD or SVG pictures.
- Notes and drawings take a place in the layer stack between parts. Markup never reaches the netlist, simulation or Gerbers.

**Parts**
- Import a `.fzpz` part file as a new part, or give an existing part its breadboard drawing while it keeps its simulation, schematic and footprint.
- Personal part library: custom parts are available in every design.
- New: 74HC03, CD40192, HG5532, drone parts (LiPo, ESC, brushless motor, flight-controller chips), SMD packages.

**Layers and stack**
- Reorder and group parts; notes and drawings have their own rows with a hide toggle.

**Tools and settings**
- Tools ▸ Resistor Color Code calculator, also in the Inspector.
- Tools ▸ Simulation: start, restart and a details sheet. Optional ngspice analysis on desktop.
- View ▸ Settings: change 16 shortcuts and the mouse buttons, and the interface text size (12–20 pt).
- Tap Space to rotate a part in the schematic. Tooltips wrap.

**AI**
- MCP attaches to the design open in the app, so changes appear live and can be undone.
- Living specs and what-if checks over tolerances; `look` returns a picture of a view; the AI chat scrolls and no longer freezes.

**Other**
- Help ▸ About ▸ Licences lists every third-party component and its licence.
- Windows builds ship the SDL runtime files; SPICE export fixes; phone fixes for dragging parts and editing text.
- Drawing tools, Settings, the stack and more were contributed by [LeonhardtHUST](https://github.com/LeonhardtHUST).

## What's new in 0.2.1

- **AI tab — build circuits by chatting.** Describe a circuit and the AI tool you already have (**Claude Code**; Codex and Gemini CLI experimental; or any custom command) builds it live in the open design: parts, breadboard placement, wiring, Arduino sketches and a simulation check. Every change is undoable, the agent may only use designElectronics' tools, and it runs on your own AI account.

## What's new in 0.2

- **Program your boards.** Write an Arduino sketch for an Uno, ESP32, Pico, STM32 and more. It runs in the simulator with the executing line highlighted and a Serial Monitor, and uploads to the real board through arduino-cli / Arduino IDE 2.
- **Videos and GIFs for social media.** File ▸ Export ▸ Video or GIF records the running circuit as Reels/Shorts/TikTok (9:16), Instagram posts (4:5), square or YouTube (16:9), including a tour through breadboard, schematic and PCB.
- **Embed circuits in blogs.** File ▸ Embed in a Website gives you an `<iframe>`; readers can switch views and run the simulation. The design travels inside the link — nothing is uploaded.
- **Web app.** The whole editor also runs in the browser.
- **Layers panel**, **version history with optional GitHub sync**, an **MCP server for AI assistants**, 20 more boards (Raspberry Pi 5/4/3/Zero, Arduino Mega/Due/Uno R4…), true-to-size parts and many simulator fixes.

## Download

| System | File |
| --- | --- |
| macOS 11+ (Apple Silicon and Intel) | `designElectronics-macOS.zip` |
| Windows 10/11 (64-bit) | `designElectronics-Windows-x64.zip` |
| Linux x86_64 (glibc 2.35+, X11 or Wayland) | `designElectronics-Linux-x86_64.tar.gz` |

## First launch

These builds aren't code-signed yet, so your system will ask before opening them the first time.

- **macOS:** unzip, move `designElectronics.app` to Applications, then **right-click ▸ Open ▸ Open**. If macOS says the app is damaged, run `xattr -dr com.apple.quarantine /Applications/designElectronics.app` once.
- **Windows:** unzip and run `designElectronics.exe`. If SmartScreen appears, click **More info ▸ Run anyway**. Keep the `assets` folder next to the exe.
- **Linux:** `tar xzf designElectronics-Linux-x86_64.tar.gz && ./designElectronics/designElectronics`.

Start with **File ▸ Examples** (555 blinker, ESP32 blink, Raspberry Pi LED…) or the [quick start](https://rorretbolt.github.io/designElectronics/#quickstart).

GitHub sync is available in the macOS and Linux builds; Windows builds have local version history only for now.

designElectronics is sponsored by [Treant Labs](https://treantlabs.com). Like it? [Donate](https://razorpay.me/@treant).
