// Tests for src/replay/golden.*: a refresh's hash, the goldens' format, and [real-data] the
// game's session against the player. (That the engine plays each replay as its golden has it is goldens.sh's to say.)
#include <catch2/catch_test_macros.hpp>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <format>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "lvr/render.hpp"
#include "lvr/session.hpp"
#include "replay/golden.hpp"
#include "replay/player.hpp"
#include "replay/replay.hpp"

using namespace lvr::replay;

namespace {

Refresh picture(std::uint8_t colour) {
    return Refresh{.pixels = std::vector<std::uint8_t>(kWidth * kHeight, colour), .palette = {}, .sounds = {}};
}

// Shows the refreshes it was given, then ends, or stops with an error.
class Scripted : public Player {
  public:
    explicit Scripted(std::vector<Refresh> refreshes, std::string error = {})
        : refreshes_{std::move(refreshes)}, error_{std::move(error)} {}

    std::expected<std::optional<Refresh>, std::string> next() override {
        if (at_ < refreshes_.size()) {
            return refreshes_[at_++];
        }
        if (!error_.empty()) {
            return std::unexpected{error_};
        }
        return std::nullopt;
    }
    std::string entities() override { return "at " + std::to_string(at_); }

  private:
    std::vector<Refresh> refreshes_;
    std::string error_;
    std::size_t at_ = 0;
};

}  // namespace

TEST_CASE("golden: a refresh's hash covers pixels, palette and sounds") {
    const Refresh plain = picture(1);
    Refresh pixel = plain;
    pixel.pixels[0] = 2;
    Refresh colour = plain;
    colour.palette[255].b = 1;
    Refresh sound = plain;
    sound.sounds.push_back(Sound{.kind = Sound::Kind::kStopEffect, .value = 0x102});
    CHECK(hash(plain) == hash(picture(1)));
    CHECK(hash(plain) != hash(pixel));
    CHECK(hash(plain) != hash(colour));
    CHECK(hash(plain) != hash(sound));
}

TEST_CASE("golden: a run as a hash per refresh, written and read back") {
    Scripted run{{picture(1), picture(2), picture(2)}};
    const auto hashes = record(run);
    REQUIRE(hashes);
    REQUIRE(hashes->size() == 3);
    CHECK(hashes->at(0) == hash(picture(1)));
    CHECK(hashes->at(1) == hashes->at(2));
    const std::string text = format_golden(*hashes);
    CHECK(text == std::format("{:08x}\n{:08x} 2\n", hashes->at(0), hashes->at(1)));
    CHECK(parse_golden(text) == *hashes);
    CHECK(format_golden({}).empty());
    CHECK(parse_golden("000000ff\r\n\n10 3\n7") == std::vector<std::uint32_t>{0xff, 0x10, 0x10, 0x10, 7});
    const auto broken = parse_golden("1\nxyz\n");
    REQUIRE_FALSE(broken);
    CHECK(broken.error() == "line 2: not a hash");
    CHECK(parse_golden("1x\n").error() == "line 1: not a hash");
    CHECK(parse_golden("100000000\n").error() == "line 1: not a hash");  // more than 32 bits
    CHECK(parse_golden("1\n2 0\n").error() == "line 2: not a run's length");
    CHECK(parse_golden("1 2x\n").error() == "line 1: not a run's length");
    CHECK(parse_golden("1 99999999999\n").error() == "line 1: not a run's length");

    Scripted stops{{picture(1)}, "it fell over"};
    const auto stopped = record(stops);
    REQUIRE_FALSE(stopped);
    CHECK(stopped.error() == "refresh 1: it fell over");

    CHECK_FALSE(first_difference({1, 2, 3}, {1, 2, 3}));
    CHECK(first_difference({1, 2, 3}, {1, 5, 3}) == 1);
    CHECK(first_difference({1, 2, 3}, {1, 2}) == 2);
    CHECK(first_difference({}, {7}) == 0);
}

TEST_CASE("the game's session shows what the pixel-matched player shows, refresh by refresh", "[real-data]") {
    if (!std::filesystem::exists(LVR_ORIGINAL_DIR)) {
        SKIP("no " LVR_ORIGINAL_DIR " (put your own copy of the game there)");
    }
    // Level 2's replay: the password's box, walking, the inventory, a Viking switch.
    const auto replay = load_replay(std::filesystem::path{LVR_REPLAYS_DIR} / "level-02.replay");
    REQUIRE(replay);
    auto player = LvrPlayer::open(LVR_ORIGINAL_DIR, *replay);
    auto session = lvr::Session::open(LVR_ORIGINAL_DIR, replay->slot);
    REQUIRE(player);
    REQUIRE(session);
    std::vector<lvr::Screen> shown = std::move((*session)->start_frames);
    for (const Step& step : replay->steps) {
        std::vector<lvr::Screen> frames = (*session)->step(step.keyboard);
        shown.insert(shown.end(), std::make_move_iterator(frames.begin()), std::make_move_iterator(frames.end()));
    }
    std::size_t same = 0;
    for (const lvr::Screen& screen : shown) {
        const auto refresh = (*player)->next();
        REQUIRE(refresh);
        REQUIRE(*refresh);
        if ((*refresh)->pixels != screen.pixels || (*refresh)->palette != screen.palette) {
            break;
        }
        ++same;
    }
    CHECK(same == shown.size());
    CHECK(same > 1500);
    const auto after = (*player)->next();
    REQUIRE(after);
    CHECK_FALSE(*after);  // and the player has no more
}
