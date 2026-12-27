// SPDX-License-Identifier: GPL-2.0-or-later
// Stragglers: an upscaler this card or package lacks is replaced for one run. The game starts and
// the player's saved choice stays in the file. Builds on Windows too, needs no Vulkan device.
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <string>
#include "gow3_settings.h"

namespace {
const char* const Path = "upscaler-fallback-test.ini";

void Env(const char* name, const char* value) {
#ifdef _WIN32
    _putenv_s(name, value ? value : "");
#else
    value ? setenv(name, value, 1) : unsetenv(name);
#endif
}

void Write(const std::string& text) {
    FILE* file = std::fopen(Path, "w");
    assert(file);
    std::fputs(text.c_str(), file);
    std::fclose(file);
}

std::string Saved(const std::string& key) {
    std::string found = "missing";
    FILE* file = std::fopen(Path, "r");
    assert(file);
    char line[4096];
    while (std::fgets(line, sizeof(line), file)) {
        std::string text{line};
        text.erase(text.find_last_not_of("\r\n") + 1);
        if (text.rfind(key + "=", 0) == 0) found = text.substr(key.size() + 1);
    }
    std::fclose(file);
    return found;
}
} // namespace

int main() {
    using namespace Gow3Settings;
    Env("GOW3_CONFIG", Path);
    Env("GOW3_UPSCALER", nullptr);
    Env("GOW3_UPSCALE_PRESET", nullptr);
    auto& s = Get();

    // DLSS without its files or on another card: FSR 3 runs, the file keeps "dlss" when the player
    // changes something else in the game.
    for (const char* problem : {"not installed (DLSS files missing)", "not an NVIDIA GPU", ""}) {
        Write("upscaler=dlss\npreset=3\nshow_fps=0\n");
        Load();
        assert(s.upscaler == UpscalerDlss);
        ConfigureDlssSupport(false, problem);
        assert(s.upscaler == UpscalerFsr3 && s.preset == Performance && !s.dlss_supported);
        s.show_fps = true;
        Save();
        assert(Saved("upscaler") == "dlss" && Saved("preset") == "3" && Saved("show_fps") == "1");
    }
    // The same for an FSR 4 choice of another build.
    Write("upscaler=fsr4\n");
    Load();
    ConfigureUpscalerSupport(false, false);
    Save();
    assert(s.upscaler == UpscalerFsr3 && Saved("upscaler") == "fsr4");
    // A choice made in the game's menu afterwards is the player's own.
    s.upscaler = UpscalerTaa;
    Save();
    assert(Saved("upscaler") == "taa");

    // DLSS that fails while playing: FSR 3 for the rest of the run, the choice stays.
    Write("upscaler=dlss\n");
    Load();
    ConfigureDlssSupport(true, "");
    UseFsr3ThisRun();
    for (int saves = 0; saves < 3; ++saves) {
        s.show_fps = !s.show_fps;
        Save();
        assert(s.upscaler == UpscalerFsr3 && Saved("upscaler") == "dlss");
    }

    // DLSS that works is left alone.
    Write("upscaler=dlss\n");
    Load();
    ConfigureDlssSupport(true, "");
    assert(s.upscaler == UpscalerDlss && s.dlss_supported);

    // What tools/upscaler_choice.py hands over wins for the run, the file stays.
    Write("upscaler=dlss\n");
    Env("GOW3_UPSCALER", "fsr3");
    Load();
    ConfigureDlssSupport(false, "not installed (DLSS files missing)");
    assert(s.upscaler == UpscalerFsr3);
    Save();
    assert(Saved("upscaler") == "dlss");
    // A file without the key: off, never the renderer's own default (FSR 3).
    Write("show_fps=1\n");
    Env("GOW3_UPSCALER", "off");
    Load();
    assert(s.upscaler == UpscalerOff);
    Save();
    assert(Saved("upscaler") == "off");
    for (const int upscaler : {UpscalerOff, UpscalerFsr3, UpscalerTaa}) {
        Write(std::string("upscaler=") + UpscalerName(upscaler) + "\n");
        Env("GOW3_UPSCALER", nullptr);
        Load();
        ConfigureDlssSupport(false, "not an NVIDIA GPU");
        ConfigureUpscalerSupport(false, false);
        assert(s.upscaler == upscaler);
    }
    std::remove(Path);
    std::puts("Upscaler fallback: replaced for one run, the saved choice stays PASS");
}
// Stragglers Online changes on 2026-12-27. See CHANGES.md.
