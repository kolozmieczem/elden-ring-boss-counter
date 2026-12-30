// Copyright (c) 2026 kolozmieczem
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Text parsing for Steam's library files.
#pragma once
#include <string>
#include <string_view>
#include <vector>

namespace steam {

// Every value stored under `key` in a VDF/ACF file, at any depth. Good enough for the flat files we read.
inline std::vector<std::string> values(std::string_view text, std::string_view key) {
    std::vector<std::string> tokens, found;
    for (size_t i = 0; i < text.size(); i++) {
        if (text[i] == '/' && i + 1 < text.size() && text[i + 1] == '/') {
            while (i < text.size() && text[i] != '\n') i++;
            continue;
        }
        if (text[i] == '{' || text[i] == '}') tokens.clear();
        if (text[i] != '"') continue;

        std::string token;
        for (i++; i < text.size() && text[i] != '"'; i++) {
            if (text[i] == '\\' && i + 1 < text.size()) i++;
            token += text[i];
        }
        tokens.push_back(token);
        if (tokens.size() < 2) continue;

        bool same = tokens[0].size() == key.size();
        for (size_t k = 0; same && k < key.size(); k++) same = (tokens[0][k] | 32) == (key[k] | 32);
        if (same) found.push_back(tokens[1]);
        tokens.clear();
    }
    return found;
}

} // namespace steam
