#pragma once
#include "../shared/common.hpp"

namespace fd::inj {
	struct Target { DWORD pid; std::wstring exe; std::wstring path; bool hasWindow; bool loaded; };
	std::vector<Target> List(bool all);
	bool Inject(DWORD pid, const std::wstring& dllPath, std::string& err);
	bool Eject(DWORD pid, std::string& err);
	bool ExtractSelfDll(std::wstring& outPath, std::string& err);
}