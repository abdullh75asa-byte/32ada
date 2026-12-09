#include "scanner.hpp"
#include <fstream>
#include <chrono>
#include <mutex>

namespace fd::scan {

    static std::vector<DumpFile> g_files;
    static std::mutex g_mtx;

    void Reload() {
        std::lock_guard lk(g_mtx);
        g_files = LoadDumps(SelfDir(GetModuleHandleW(L"dumper.dll")) + L"\\dumps");
    }

    const std::vector<DumpFile>& Files() { return g_files; }

    Resolved Resolve(const Entry& e, uintptr_t base, const std::vector<int>& pat) {
        Resolved r;
        if (!base) { r.error = "module not loaded"; return r; }
        r.abs = base + e.rva;
        if (!Valid(r.abs, 1)) { r.error = "unmapped"; return r; }
        r.readable = true;

        if (e.isData) {
            uintptr_t v = 0;
            if (ReadT(r.abs, v)) r.value = v;
        }
        else {
            if (!pat.empty()) {
                size_t sz = ModuleSize(base);
                std::vector<uint8_t> buf(sz);
                if (Read(base, buf.data(), sz)) r.patternOk = Pattern(buf.data(), sz, pat);
            }
            uintptr_t t = 0;
            if (ResolveRip(r.abs, t)) { r.ripTarget = t; r.ripOk = Valid(t, 1); }
        }
        return r;
    }

    bool WriteDump(const std::wstring& outPath, std::string& err) {
        try {
            nlohmann::ordered_json root;
            root["generated"] = std::to_string(
                std::chrono::duration_cast<std::chrono::seconds>(
                    std::chrono::system_clock::now().time_since_epoch()).count());
            root["modules"] = nlohmann::ordered_json::object();

            for (auto& f : g_files) {
                uintptr_t base = ModuleBase(std::wstring(f.module.begin(), f.module.end()).c_str());
                auto& arr = root["modules"][f.module];
                arr = nlohmann::ordered_json::array();
                for (auto& e : f.entries) {
                    Resolved r = Resolve(e, base, {});
                    nlohmann::ordered_json o;
                    o["name"] = e.name;
                    o["rva"] = Hex(e.rva);
                    o["abs"] = Hex(r.abs);
                    o["valid"] = r.readable;
                    if (e.isData) o["value"] = Hex(r.value);
                    if (r.ripOk) o["rip_target"] = Hex(r.ripTarget);
                    arr.push_back(o);
                }
            }
            std::ofstream(outPath) << root.dump(4);
            return true;
        }
        catch (const std::exception& ex) { err = ex.what(); return false; }
    }

} // namespace fd::scan