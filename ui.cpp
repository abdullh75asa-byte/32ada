#include "ui.hpp"
#include "scanner.hpp"
#include "hook.hpp"
#include <imgui.h>
#include <algorithm>
#include <cstring>

namespace fd::ui {

    static char  g_filter[128]{};
    static char  g_pattern[256]{};
    static int   g_fileIdx = 0;
    static bool  g_onlyValid = false;
    static std::string g_status;

    static void Copy(const std::string& s) { ImGui::SetClipboardText(s.c_str()); }

    void Draw(bool* open, bool* unload) {
        if (ImGui::Begin("FiveM Offsets Dumper", open, ImGuiWindowFlags_NoCollapse)) {
            ImGui::SetWindowSize({ 980, 620 }, ImGuiCond_FirstUseEver);

            if (ImGui::Button("Reload dumps")) { scan::Reload(); g_status = "dumps reloaded"; }
            ImGui::SameLine(); if (ImGui::Button("Unload (eject)")) *unload = true;
            ImGui::SameLine(); ImGui::TextDisabled("INSERT = toggle");

            auto& files = scan::Files();
            ImGui::SetNextItemWidth(320);
            if (ImGui::BeginCombo("Module", files.empty() ? "-" : files[g_fileIdx].module.c_str())) {
                for (int i = 0; i < (int)files.size(); ++i)
                    if (ImGui::Selectable(files[i].module.c_str(), i == g_fileIdx)) g_fileIdx = i;
                ImGui::EndCombo();
            }
            ImGui::SameLine(); ImGui::SetNextItemWidth(260);
            ImGui::InputTextWithHint("##pat", "optional pattern: 48 8D 05 ?? ?? ?? ??", g_pattern, sizeof g_pattern);
            ImGui::SameLine(); ImGui::Checkbox("valid only", &g_onlyValid);
            ImGui::SameLine(); ImGui::SetNextItemWidth(200);
            ImGui::InputTextWithHint("##flt", "search name...", g_filter, sizeof g_filter);

            ImGui::Separator();
            if (files.empty()) {
                ImGui::TextDisabled("no dumps found - put repo JSONs into the 'dumps' folder next to the DLL");
            }
            else {
                auto& f = files[g_fileIdx];
                uintptr_t base = ModuleBase(std::wstring(f.module.begin(), f.module.end()).c_str());
                ImGui::Text("base: %s   size: 0x%zX   entries: %zu",
                    base ? Hex(base).c_str() : "NOT LOADED", ModuleSize(base), f.entries.size());

                auto pat = fd::ParsePattern(g_pattern);
                std::string flt = g_filter;

                if (ImGui::BeginTable("t", 5, ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders | ImGuiTableFlags_ScrollY |
                    ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingStretchProp,
                    ImVec2(0, 430))) {
                    ImGui::TableSetupColumn("name", ImGuiTableColumnFlags_WidthStretch, 0.42f);
                    ImGui::TableSetupColumn("rva", ImGuiTableColumnFlags_WidthFixed, 110);
                    ImGui::TableSetupColumn("absolute", ImGuiTableColumnFlags_WidthFixed, 150);
                    ImGui::TableSetupColumn("value / rip", ImGuiTableColumnFlags_WidthStretch, 0.30f);
                    ImGui::TableSetupColumn("##act", ImGuiTableColumnFlags_WidthFixed, 96);
                    ImGui::TableHeadersRow();

                    ImGuiListClipper clip;
                    clip.Begin((int)f.entries.size());
                    while (clip.Step()) {
                        for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i) {
                            auto& e = f.entries[i];
                            if (!flt.empty() && e.name.find(flt) == std::string::npos) continue;
                            Resolved r = scan::Resolve(e, base, pat);
                            if (g_onlyValid && !r.readable) continue;

                            ImGui::TableNextRow();
                            ImGui::TableSetColumnIndex(0);
                            ImGui::TextUnformatted(e.name.c_str());
                            ImGui::TableSetColumnIndex(1);
                            ImGui::TextDisabled("%s", Hex(e.rva).c_str());
                            ImGui::TableSetColumnIndex(2);
                            if (r.readable) ImGui::TextColored({ 0.45f,0.85f,0.55f,1 }, "%s", Hex(r.abs).c_str());
                            else ImGui::TextColored({ 0.85f,0.40f,0.40f,1 }, "%s", r.error.c_str());
                            ImGui::TableSetColumnIndex(3);
                            if (e.isData && r.value) ImGui::Text("%s", Hex(r.value).c_str());
                            if (r.ripOk) ImGui::TextColored({ 0.55f,0.75f,1,1 }, "-> %s", Hex(r.ripTarget).c_str());
                            if (!pat.empty() && r.patternOk) ImGui::TextColored({ 0.55f,0.95f,0.60f,1 }, "pattern hit");
                            ImGui::TableSetColumnIndex(4);
                            if (ImGui::SmallButton("abs")) Copy(Hex(r.abs));
                            ImGui::SameLine();
                            if (ImGui::SmallButton("rva")) Copy(Hex(e.rva));
                            if (r.ripOk) { ImGui::SameLine(); if (ImGui::SmallButton("rip")) Copy(Hex(r.ripTarget)); }
                        }
                    }
                    clip.End();
                    ImGui::EndTable();
                }
                if (ImGui::Button("Dump all to JSON")) {
                    auto out = ExeDir() + L"\\dump_" + std::to_wstring(GetTickCount64()) + L".json";
                    std::string err;
                    g_status = scan::WriteDump(out, err) ? "dumped -> dump file created" : "dump failed: " + err;
                }
            }
            if (!g_status.empty()) { ImGui::Separator(); ImGui::TextDisabled("%s", g_status.c_str()); }
        }
        ImGui::End();
    }

} // namespace fd::ui