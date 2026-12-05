// designElectronics — interface text looked up by a key built at runtime
// (action names, mouse roles, colour names, …). Text written in one place
// stays inline at that place; this table only holds the families of strings
// that code picks by id.
#pragma once
#include <string>
#include <unordered_map>

// The text for a key, or the key itself if it is missing (visible, so a typo shows).
inline const std::string& uiText(const std::string& key) {
    static const std::unordered_map<std::string, std::string> kText = {
        {"action.add_bend", "Add bend point at the pointer"},
        {"action.copy", "Copy"},
        {"action.delete", "Delete selection"},
        {"action.flip", "Flip"},
        {"action.paste", "Paste"},
        {"action.redo", "Redo"},
        {"action.rotate", "Rotate"},
        {"action.save", "Save"},
        {"action.tool_select", "Select tool"},
        {"action.tool_shape", "Shape tool (rectangle, line, circle)"},
        {"action.tool_text", "Text tool"},
        {"action.tool_wire", "Wire tool"},
        {"action.undo", "Undo"},
        {"action.view_bb", "Breadboard view"},
        {"action.view_pcb", "PCB view"},
        {"action.view_sch", "Schematic view"},
        {"anno.color.blue", "Blue"},
        {"anno.color.green", "Green"},
        {"anno.color.grey", "Grey"},
        {"anno.color.ink", "Ink"},
        {"anno.color.orange", "Orange"},
        {"anno.color.red", "Red"},
        {"color.black", "Black"},
        {"color.blue", "Blue"},
        {"color.green", "Green"},
        {"color.grey", "Grey"},
        {"color.orange", "Orange"},
        {"color.purple", "Purple"},
        {"color.red", "Red"},
        {"color.white", "White"},
        {"color.yellow", "Yellow"},
        {"layers.hide", "Hide"},
        {"layers.hide_group", "Hide this group in this view"},
        {"layers.hide_in", "Hide in {0}"},
        {"layers.notes_count", "Notes ({0})"},
        {"layers.show", "Show"},
        {"layers.show_group", "Show this group in this view"},
        {"layers.show_in", "Show in {0}"},
        {"layers.traces_count", "Traces ({0})"},
        {"layers.wires_count", "Wires ({0})"},
        {"mouse.add_bend", "Add a bend point"},
        {"mouse.auto", "Automatic"},
        {"mouse.context_menu", "Context menu"},
        {"mouse.none", "Do nothing"},
        {"mouse.pan", "Pan the canvas"},
        {"mouse.rubber_band", "Rubber-band selection"},
        {"settings.mouse.middle", "Middle button"},
        {"settings.mouse.right", "Right button"},
        {"settings.mouse.space_left", "Space + left button"},
        {"settings.warn.read_only", "Settings can't be saved on this device (config.toml is not writable). Your choices work for this session only."},
        {"settings.warn.reset", "config.toml was damaged and could not be restored. The editor started with default settings."},
        {"settings.warn.restored", "config.toml was damaged. The settings were restored from config.toml.bak."},
        {"tool.hint.shape", "Drag to draw · right-click, double-click or Esc to finish"},
        {"tool.hint.text", "Click to place a text box · Esc to finish"},
        {"tool.hint.wire", "Drag to draw a wire · its ends snap to pins · Esc to finish"},
        {"tool.hint.wire.sch", "Click start, then end · Right-click / Esc to exit"},
        {"settings.font_size.note", "Follows system DPI scaling. Controls resize with the text to stay readable; the circuit itself keeps its size."},
        {"settings.mouse_note", "A mouse button can only do the things in this list, so it can never delete anything."},
        {"settings.add_bend_bound", "A key is bound to \"Add bend point\", so the middle button is a plain pan."},
        {"settings.saved_hint", "Changes take effect immediately and are written to config.toml."},
    };
    auto it = kText.find(key);
    return it == kText.end() ? key : it->second;
}
