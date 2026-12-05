// designElectronics — scripted demo recordings (release videos); see demo.cpp.
#pragma once
#include <string>

class App;

bool demoLoad(const std::string& scriptPath, const std::string& outMp4, int w, int h, std::string* err);
bool demoActive();
// Runs this frame's script commands; false when the recording is finished.
bool demoFrame(App* app);
