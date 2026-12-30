// Copyright (c) 2026 kolozmieczem
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// g++ -std=c++20 -Isrc tests/steam_library_test.cpp -o steam_test && ./steam_test
#include "steam_library.hpp"
#include <cstdio>

int main() {
    const char *vdf = R"("libraryfolders"
{
	"0"
	{
		"path"		"C:\\Program Files (x86)\\Steam"
		"label"		""
		"apps"
		{
			"228980"		"401925414"
		}
	}
	// second drive
	"1"
	{
		"path"		"D:\\Gry\\Steam Łódź"
		"apps" { "1245620" "66000000000" }
	}
})";
    const auto v = steam::values(vdf, "path");
    int failed =
        !(v.size() == 2 && v[0] == "C:\\Program Files (x86)\\Steam" && v[1] == "D:\\Gry\\Steam Łódź");
    const auto dir =
        steam::values("\"AppState\" { \"appid\" \"1245620\" \"installdir\" \"ELDEN RING\" }", "InstallDir");
    failed += !(dir.size() == 1 && dir[0] == "ELDEN RING");
    // cut off or garbage files must not hang or crash
    const std::string text = vdf;
    for (size_t i = 0; i < text.size(); i++) steam::values(std::string_view(text).substr(0, i), "path");
    failed += !steam::values("\\\"{{{\"", "path").empty();
    printf(failed ? "%d checks failed\n" : "all good\n", failed);
    return failed != 0;
}
