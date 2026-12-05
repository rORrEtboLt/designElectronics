// designElectronics — Fritzing parts in the editor: add one to the parts bin, or
// lend its breadboard drawing to parts that already have a simulation model.
#include "app.h"
#include "fritzing.h"

bool App::canTakeLook(const PartInst& p) const {
    return p.def && p.inView(BB) && !p.def->isBreadboard && !p.def->isBoard && !p.def->pins.empty();
}

void App::importFritzing(const std::string& path) {
    FzPart fz;
    std::string err;
    bool asLook = fritzingAsLook;
    fritzingAsLook = false;
    if (!loadFritzingPart(path, fz, &err)) {
        ui.dialog("Could not import the Fritzing part", {err}, {});
        return;
    }
    std::set<int> targets;
    for (int id : selParts) if (const PartInst* p = doc.part(id)) if (canTakeLook(*p)) targets.insert(id);
    if (asLook && targets.empty()) {
        ui.toast("Select the part that should get this look first.");
        return;
    }
    if (asLook) { applyFritzingLook(fz, targets); return; }
    if (targets.empty()) { addFritzingPart(fz); return; }
    const PartInst* first = doc.part(*targets.begin());
    std::string who = targets.size() == 1 ? first->label + " (" + first->def->title + ")" : std::to_string(targets.size()) + " selected parts";
    ui.dialog("Fritzing part: " + fz.title,
              {"Use its breadboard drawing as the look of " + who + "? The part keeps its simulation, schematic and PCB footprint.",
               "Or add it to the parts bin as a new part (breadboard and schematic only, not simulated)."},
              {{"Add as New Part", [this, fz]() { addFritzingPart(fz); }, false},
               {"Cancel", nullptr, false},
               {"Use as Look", [this, fz, targets]() { applyFritzingLook(fz, targets); }, true}});
}

void App::applyFritzingLook(const FzPart& fz, const std::set<int>& parts) {
    // one skin per part type (the pin mapping depends on the part's pins)
    std::map<std::string, std::vector<int>> byType;
    for (int id : parts) if (const PartInst* p = doc.part(id)) if (canTakeLook(*p)) byType[p->type].push_back(id);
    std::vector<std::string> lines, failed;
    std::set<int> changedParts;
    bool checkpointed = false;
    for (auto& kv : byType) {
        const PartInst* p0 = doc.part(kv.second.front());
        PartDefPtr base = getPartDef(p0->type, p0->props);
        if (!base) continue;
        PartSkin skin;
        std::string report;
        if (!makeFritzingSkin(fz, *base, skin, &report)) { failed.push_back(report); continue; }
        registerSkin(skin);
        if (!checkpointed) { checkpoint(); checkpointed = true; }
        for (int id : kv.second) {
            PartInst* p = doc.part(id);
            p->skin = skin.id;
            p->refresh();
            changedParts.insert(id);
        }
        lines.push_back(base->title + ": " + report);
    }
    if (changedParts.empty()) {
        ui.dialog("Look not changed", failed.empty() ? std::vector<std::string>{"No selected part can take a breadboard look."} : failed, {});
        return;
    }
    doc.syncWireEnds();
    retidyAround(changedParts);
    changed();
    for (auto& f : failed) lines.push_back(f);
    for (auto& w : fz.warnings) lines.push_back("Note: " + w + ".");
    lines.push_back("Artwork" + (fz.author.empty() ? std::string() : " by " + fz.author) + " from " + fz.file +
                    ". Fritzing parts are usually CC BY-SA: credit the author if you share the design. Part ▸ Use Own Look undoes this.");
    ui.dialog("Fritzing look applied", lines, {});
}

void App::addFritzingPart(const FzPart& fz) {
    PartDef def = fritzingPartDef(fz);
    registerCustomPart(def);
    bool exists = false;
    for (auto& e : customEntries) if (e.type == def.type) exists = true;
    if (!exists) customEntries.push_back({def.type, def.title, "Custom", {}});
    category = -2;
    if (view != BB) setView(BB);
    // in free space right of the design, so its pins don't plug into a breadboard by accident
    bool any = false;
    Rect ext;
    for (auto& p : doc.parts)
        if (p.inView(BB)) { ext = any ? ext.united(p.worldBounds(BB)) : p.worldBounds(BB); any = true; }
    PartDefPtr pd = getPartDef(def.type, {});
    Vec2 half = pd ? Vec2(pd->bounds[BB].w, pd->bounds[BB].h) / 2 : Vec2();
    Vec2 at = any ? Vec2(ext.r() + 600, ext.y) + half : Vec2();  // addPart takes the part's centre
    size_t before = doc.parts.size();
    addPart({def.type, def.title, "Custom", {}}, at);
    if (doc.parts.size() > before) zoomToPart(doc.parts.back().id);
    std::string msg = "Added \"" + def.title + "\" — also under Custom in the parts bin. It has no simulation model or PCB footprint.";
    if (!fz.warnings.empty()) msg += " (" + fz.warnings.front() + ")";
    ui.toast(msg, 6);
}

void App::removeLook(const std::set<int>& parts) {
    bool any = false;
    for (int id : parts) if (const PartInst* p = doc.part(id)) any |= !p->skin.empty();
    if (!any) return;
    checkpoint();
    std::set<int> changedParts;
    for (int id : parts) {
        PartInst* p = doc.part(id);
        if (!p || p->skin.empty()) continue;
        p->skin.clear();
        p->refresh();
        changedParts.insert(id);
    }
    doc.syncWireEnds();
    retidyAround(changedParts);
    changed();
}
