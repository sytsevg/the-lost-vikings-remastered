#pragma once

// What the tests of every folder share: the user's own game files in gamedata/original/ (a [real-data] test skips
// when the folder is missing), and bytes written as numbers.

#include <catch2/catch_test_macros.hpp>
#include <cstddef>
#include <filesystem>
#include <initializer_list>
#include <vector>

#include "assets/assets.hpp"

namespace lvr::test {

// Skips the test if the game's files aren't there.
inline void needs_game_files() {
    if (!std::filesystem::exists(LVR_ORIGINAL_DIR)) {
        SKIP("no " LVR_ORIGINAL_DIR " (put your own copy of the game there)");
    }
}

// The game's files, opened the way the game opens them, once for all the tests.
inline const assets::GameFiles& game_or_skip() {
    needs_game_files();
    static const auto files = assets::GameFiles::open(LVR_ORIGINAL_DIR);
    if (!files) {
        FAIL(files.error());
    }
    return *files;
}

inline std::vector<std::byte> bytes(std::initializer_list<int> values) {
    std::vector<std::byte> out;
    for (const int value : values) {
        out.push_back(static_cast<std::byte>(value));
    }
    return out;
}

}  // namespace lvr::test
