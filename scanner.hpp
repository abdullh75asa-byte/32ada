#pragma once
#include "../shared/offsets.hpp"

namespace fd::scan {
	void Reload();
	const std::vector<DumpFile>& Files();
	Resolved Resolve(const Entry& e, uintptr_t base, const std::vector<int>& userPattern);
	bool WriteDump(const std::wstring& outPath, std::string& err);
}