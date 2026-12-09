#pragma once
#include "../shared/common.hpp"

namespace fd::hook {
	bool Install();
	void Uninstall();
	bool MenuOpen();
	void SetMenuOpen(bool);
	void Toggle();
}