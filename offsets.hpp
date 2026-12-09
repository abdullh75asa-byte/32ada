#pragma once
#include "common.hpp"
#include <filesystem>
#include <nlohmann/json.hpp>
#include <algorithm>

namespace fd {

    struct Entry {
        std::string name;
        uint64_t rva = 0;
        bool isData = false;
        std::string type;
    };

    struct DumpFile {
        std::string module;
        std::vector<Entry> entries;
    };

    struct Resolved {
        uintptr_t abs = 0;
        uintptr_t value = 0;
        uintptr_t ripTarget = 0;
        bool readable = false;
        bool ripOk = false;
        bool patternOk = false;
        std::string error;
    };

    inline std::vector<DumpFile> LoadDumps(const std::wstring& dir) {
        std::vector<DumpFile> out;
        std::error_code ec;
        for (auto& p : std::filesystem::directory_iterator(dir, ec)) {
            if (ec || !p.is_regular_file()) continue;
            if (p.path().extension() != ".json") continue;
            try {
                auto j = nlohmann::ordered_json::parse(std::ifstream(p.path()));
                for (auto& [modName, body] : j.items()) {
                    if (!body.is_object() || modName == "qwords") continue;
                    DumpFile f; f.module = modName;
                    for (auto& [name, info] : body.items()) {
                        if (!info.is_object() || !info.contains("offset")) continue;
                        Entry e; e.name = name;
                        e.rva = std::stoull(info["offset"].get<std::string>(), nullptr, 16);
                        if (info.contains("type")) e.type = info["type"].get<std::string>();
                        f.entries.push_back(std::move(e));
                    }
                    if (!f.entries.empty()) out.push_back(std::move(f));
                }
            }
            catch (...) {}
        }
        // qwords تُعامَل كعناصر بيانات داخل موديولها الأصلي
        for (auto& p : std::filesystem::directory_iterator(dir, ec)) {
            if (ec || !p.is_regular_file() || p.path().extension() != ".json") continue;
            try {
                auto j = nlohmann::ordered_json::parse(std::ifstream(p.path()));
                if (!j.contains("qwords")) continue;
                std::string owner = p.path().stem().string() + ".dll";
                DumpFile* target = nullptr;
                for (auto& f : out) if (f.module == owner) target = &f;
                if (!target) { out.push_back({ owner, {} }); target = &out.back(); }
                for (auto& [key, info] : j["qwords"].items()) {
                    if (!info.contains("rva")) continue;
                    Entry e;
                    e.name = info.value("resolved_name", key);
                    e.rva = std::stoull(info["rva"].get<std::string>(), nullptr, 16);
                    e.isData = true;
                    e.type = info.value("type", "");
                    target->entries.push_back(std::move(e));
                }
            }
            catch (...) {}
        }
        return out;
    }

    // يحاول استخراج هدف rip-relative من أول بايتات الدالة
    inline bool ResolveRip(uintptr_t fn, uintptr_t& target) {
        uint8_t buf[48]{};
        if (!Read(fn, buf, sizeof buf)) return false;
        for (int i = 0; i < 40; ++i) {
            // 48 8D / 48 8B مع modrm rip-relative (mod=00, rm=101)
            if (buf[i] == 0x48 && (buf[i + 1] == 0x8D || buf[i + 1] == 0x8B) && (buf[i + 2] & 0xC7) == 0x05) {
                int32_t disp = 0;
                memcpy(&disp, buf + i + 3, 4);
                target = fn + i + 7 + disp;
                return true;
            }
        }
        return false;
    }

} // namespace fd