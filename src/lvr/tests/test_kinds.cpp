// Tests for the kinds (src/lvr/kinds.*): the hint box and the electric barrier by hand, that every kind copies as its
// own class, and [real-data] every kind a level places, pinned in the same situations.
#include <algorithm>
#include <array>
#include <catch2/catch_test_macros.hpp>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <typeinfo>
#include <utility>
#include <vector>

#include "assets/assets.hpp"
#include "assets/hash.hpp"
#include "lvr/archive.hpp"
#include "lvr/entity.hpp"
#include "lvr/kinds.hpp"
#include "lvr/level.hpp"
#include "lvr/names.hpp"
#include "lvr/play.hpp"
#include "lvr/world.hpp"

using namespace lvr;

namespace {

class Still : public Entity {
  public:
    void update(World& /*world*/) override {}
};

// Animation programs that end at once, wherever a kind starts one: 64 KiB of "the end".
struct Stage {
    std::vector<std::byte> programs = std::vector<std::byte>(0x10000, std::byte{0x1A});
    std::vector<std::uint8_t> texts;
    World world;

    Stage() {
        // One text, at every number up to 0x60: a 6 x 3 box saying "HI".
        texts.assign(0x60 * 2, 0);
        for (std::size_t i = 0; i < 0x60; ++i) {
            texts[2 * i] = 0xc0;
        }
        texts.insert(texts.end(), {6, 3, 'H', 'I', 0});
        world.texts = texts;
        world.programs = programs;
        world.host().camera.max_x = world.host().camera.max_y = 2000;
        world.map =
            Map{.width = 20, .height = 10, .cells = std::vector<Cell>(200, Cell{.metatile = 0, .tile_type = 0x0c})};
        world.make = [](std::uint16_t kind) -> std::unique_ptr<Entity> {
            if (auto made = make_kind(kind)) {
                return made;
            }
            return make_entity<Still>();
        };
        for (std::uint16_t k : {kind::kErik, kind::kBaleog, kind::kOlaf, kind::kItem, kind::kHint, kind::kBarrier}) {
            world.kinds.at(k).pieces = 1;
            world.kinds.at(k).width = world.kinds.at(k).height = 16;
            world.kinds.at(k).sprite_entry = KindRecord::kPackedSprites;
        }
        world.kinds.at(kind::kErik).hit_class = 1;
        world.kinds.at(kind::kErik).hit_mask = 0x0400;
    }
    void tick() {
        for (int part = 0; part < 3; ++part) {
            world.step(part);
        }
    }
};

}  // namespace

TEST_CASE("barrier: on with its switches; it electrocutes; switched off it frees its cells and goes") {
    Stage stage;
    World& world = stage.world;
    world.switches = 0x0004;
    world.placements = {
        Placement{.x = 112, .y = 72, .width = 64, .height = 8, .kind = kind::kBarrier, .argument = 0x0004}};
    Entity* erik = world.create({.kind = kind::kErik, .x = 300, .y = 72});
    world.create({.kind = kind::kBaleog, .x = 0, .y = 0});
    world.create({.kind = kind::kOlaf, .x = 0, .y = 0});
    Entity* barrier = world.create_placed(0);
    REQUIRE(barrier != nullptr);
    stage.tick();
    CHECK(barrier->acts_as == tile::kBarrier);
    stage.tick();
    CHECK(erik->message == 0);
    // Erik walks into it: told in the tick after they touch.
    erik->box = barrier->box;
    stage.tick();
    stage.tick();
    CHECK(erik->message == message::kElectrocuted);
    CHECK(barrier->target == erik->slot);
    // Its switch goes off: its cells (two each side of its middle) are free, and it doesn't come back.
    world.switches = 0;
    stage.tick();
    CHECK(world.map.at(5, 4).tile_type == tile::kFree);
    CHECK(world.map.at(8, 4).tile_type == tile::kFree);
    CHECK(world.map.at(4, 4).tile_type == 0x0c);
    CHECK(world.map.at(9, 4).tile_type == 0x0c);
    CHECK(world.gone.test(0));
    stage.tick();  // the fade has played
    CHECK_FALSE(world.entities[3]);

    // One whose switch is off from the start never appears.
    world.gone.reset(0);
    world.map.cells.assign(200, Cell{.metatile = 0, .tile_type = 0x0c});
    REQUIRE(world.create_placed(0) != nullptr);
    stage.tick();
    CHECK_FALSE(world.entities[3]);
    CHECK(world.map.at(6, 4).tile_type == tile::kFree);
}

TEST_CASE("hint: it greets the Viking being played once; later it answers when asked") {
    Stage stage;
    World& world = stage.world;
    Entity* erik = world.create({.kind = kind::kErik, .x = 160, .y = 100});
    world.create({.kind = kind::kBaleog, .x = 0, .y = 0});
    world.create({.kind = kind::kOlaf, .x = 0, .y = 0});
    world.host().shown_viking = 0;
    Entity* hint = world.create({.kind = kind::kHint, .x = 230, .y = 100, .argument = 0x0105});
    stage.tick();
    CHECK(hint->acts_as == tile::kThing);
    CHECK(hint->argument == 5);
    stage.tick();
    CHECK(world.lines.empty());
    // Erik touches it, in the middle of the view with the camera at rest.
    hint->x = 170;
    hint->box = erik->box;
    world.cues.clear();
    stage.tick();
    stage.tick();
    REQUIRE(world.lines.size() == 4);
    CHECK(world.lines[1].kind == Line::Kind::kBox);
    CHECK(world.lines[1].anchor == 6);
    CHECK(world.cues.size() == 1);
    CHECK(world.hints_seen == 0x0100);
    world.lines.clear();
    stage.tick();
    stage.tick();
    CHECK(world.lines.empty());  // only once
    // Asked by a Viking; anything else it is told is forgotten.
    hint->message = message::kAsked;
    hint->message_value = 0;
    stage.tick();
    CHECK(world.lines.size() == 4);
    CHECK(hint->target == 0);
    world.lines.clear();
    hint->message = message::kConversation;
    stage.tick();
    CHECK(world.lines.empty());
    CHECK(hint->message == 0);

    // One already seen in this level doesn't greet; nor does the kind that only answers; nor one touched while the
    // Viking can't be spoken to.
    Entity* seen = world.create({.kind = kind::kHint, .x = 160, .y = 100, .argument = 0x0105});
    Entity* quiet = world.create({.kind = kind::kHintOnAsking, .x = 160, .y = 100, .argument = 7});
    seen->box = quiet->box = erik->box;
    stage.tick();
    stage.tick();
    stage.tick();
    CHECK(world.lines.empty());
    world.hints_seen = 0;
    Entity* far = world.create({.kind = kind::kHint, .x = 160, .y = 100, .argument = 0x0203});
    far->box = erik->box;
    world.host().camera.moved_x = 9;  // the camera is still moving
    world.host().camera.locked_x = world.host().camera.locked_y = true;
    stage.tick();
    world.host().camera.moved_x = 9;
    stage.tick();
    CHECK(world.lines.empty());
}

TEST_CASE("world: who can be spoken to") {
    Stage stage;
    World& world = stage.world;
    Entity* erik = world.create({.kind = kind::kErik, .x = 160, .y = 100});
    Entity* baleog = world.create({.kind = kind::kBaleog, .x = 160, .y = 100});
    CHECK(world.can_be_spoken_to(*erik));
    CHECK_FALSE(world.can_be_spoken_to(*baleog));  // not the one being played
    erik->x = 20;                                  // too near the view's edge
    CHECK_FALSE(world.can_be_spoken_to(*erik));
    erik->x = 160;
    world.host().camera.moved_y = 4;
    CHECK_FALSE(world.can_be_spoken_to(*erik));
}

TEST_CASE("kinds: every kind that is written copies as its own class") {
    // A snapshot of a world copies its entities (Entity::clone): each must come back as what it was.
    int written = 0;
    for (int database = database::kSpaceship; database <= 454; ++database) {
        for (std::uint16_t kind = 0; kind < kKinds; ++kind) {
            const auto made = make_kind(kind, database);
            if (!made) {
                continue;
            }
            ++written;
            made->x = 123;
            const auto copy = made->clone();
            REQUIRE(copy);
            const Entity& original = *made;
            const Entity& copied = *copy;
            CHECK(typeid(original) == typeid(copied));
            CHECK(copy->x == 123);
        }
    }
    CHECK(written > 400);
}

// --- Every kind, pinned ---
//
// Each kind that is written, where a level places it, is put through the same situations (a Viking near it, at
// it, on it; blows; in the air; a scene's orders; its switches; being asked), and what the world then does for
// 120 ticks is kept as one number a kind: every entity's own state (EntityState, not its kind's Saved, so that a
// kind's insides are free), the sprite pieces, the sounds asked for and the switches at every tick, and the map at
// the end. The numbers are this engine's own, not the original's: they say that a change of shape changed nothing,
// in the states no replay reaches too. A kind that differs is named; LVR_PINNED_TRACE=DATABASE:KIND (hex) writes
// what it hashed, a line a tick, to build/pinned-trace.txt, to compare between two builds.

namespace {

struct Situation {
    int viking_ahead = 120;  // where the Viking being played is put: ahead of it (behind: negative) ...
    int viking_up = 0;       // ... and above it
    int lifted = 0;          // the entity itself, put this much higher
    int at_tick = -1;        // then it is told something, or its switches change
    std::uint16_t message = 0;
    std::uint16_t value = 0;
    bool switches = false;  // all on at `at_tick`, off again 50 ticks later
};

constexpr std::uint16_t kWeak = 1;
constexpr std::uint16_t kDeadly = 0x7fff;
constexpr std::array kSituations{
    Situation{},
    Situation{.viking_ahead = 40},
    Situation{.viking_ahead = -40},
    Situation{.viking_ahead = 0},
    Situation{.viking_ahead = 0, .viking_up = 24},
    Situation{.lifted = 48},
    Situation{.viking_ahead = 0, .lifted = 48},
    Situation{.at_tick = 10, .message = message::kSwordBlow, .value = kWeak | kFromTheRight},
    Situation{.at_tick = 10, .message = message::kSwordBlow, .value = kWeak},
    Situation{.at_tick = 10, .message = message::kArrowBlow, .value = kWeak | kFromTheRight},
    Situation{.at_tick = 10, .message = message::kHeadButt, .value = kWeak},
    Situation{.at_tick = 10, .message = message::kBlast, .value = kWeak | kFromTheRight},
    Situation{.at_tick = 10, .message = message::kBlast, .value = kDeadly},
    Situation{.lifted = 48, .at_tick = 3, .message = message::kSwordBlow, .value = kWeak},
    Situation{.viking_ahead = 40, .at_tick = 40, .message = message::kSwordBlow, .value = kWeak},
    Situation{.viking_ahead = 0, .at_tick = 40, .message = message::kArrowBlow, .value = kWeak | kFromTheRight},
    Situation{.at_tick = 10, .message = message::kLedAttack},
    Situation{.at_tick = 10, .message = message::kLedStand},
    Situation{.at_tick = 10, .message = message::kLedTurn},
    Situation{.at_tick = 10, .message = message::kLedWalk},
    Situation{.at_tick = 10, .message = message::kLedLeave},
    Situation{.at_tick = 10, .switches = true},
    Situation{.viking_ahead = 0, .at_tick = 10, .switches = true},
    Situation{.viking_ahead = 16, .at_tick = 10, .message = message::kAsked, .value = 0},
    Situation{.viking_ahead = 16, .at_tick = 10, .message = message::kPushed, .value = 0x0100},
};

struct Pinned {
    int database;
    std::uint16_t kind;
    std::uint64_t run;
};
// (Written by the test itself: a kind that isn't here, or differs, fails with its line.)
constexpr Pinned kPinned[] = {
    {449, 0x04, 0x858656178b19eae6ULL},  // level 1
    {449, 0x11, 0xd61b3998a3e2474aULL},  // level 35
    {449, 0x12, 0x4d82347f092a5d3dULL},  // level 34
    {449, 0x13, 0x576510ab46ac5cd8ULL},  // level 2
    {449, 0x15, 0xe9b45e7d38e73e5eULL},  // level 37
    {449, 0x17, 0x7e3628475e07efc7ULL},  // level 2
    {449, 0x18, 0x094bae1233c22db6ULL},  // level 37
    {449, 0x19, 0x0bdd792f4ef312efULL},  // level 35
    {449, 0x1a, 0x930a059d7f755f4cULL},  // level 3
    {449, 0x1b, 0x4bb394c5650eb1e5ULL},  // level 34
    {449, 0x1c, 0x006445b64fbdbc8eULL},  // level 3
    {449, 0x1d, 0x73b07667e5f097f1ULL},  // level 1
    {449, 0x1e, 0x60b0bcf27c946d4aULL},  // level 2
    {449, 0x1f, 0x146a8d4b2fb198e0ULL},  // level 2
    {449, 0x20, 0x7a2f6eedfbc1e3beULL},  // level 1
    {449, 0x3c, 0xed19739510b53b80ULL},  // level 2
    {449, 0x3d, 0x43d5eba27d98e56aULL},  // level 2
    {449, 0x3f, 0xc9b8c57e28de79deULL},  // level 1
    {449, 0x40, 0xfd0856d2cccc734fULL},  // level 4
    {449, 0x41, 0xdc6d1e0383646b11ULL},  // level 3
    {449, 0x43, 0x7f4827358547458aULL},  // level 1
    {449, 0x44, 0xb0cd7931c7fd5628ULL},  // level 2
    {449, 0x45, 0x6e5e6e40e4e3ea91ULL},  // level 2
    {449, 0x46, 0x36365a6207441b7eULL},  // level 1
    {449, 0x47, 0x2558918b1bc1c466ULL},  // level 2
    {449, 0x49, 0x93ae7fa668b96150ULL},  // level 3
    {449, 0x4a, 0x3b2d269a990c55f1ULL},  // level 34
    {449, 0x4f, 0xe5d6287cfb18f165ULL},  // level 1
    {449, 0x50, 0x0970a5f54d63e3c7ULL},  // level 3
    {449, 0x51, 0x8c63b3565020fe12ULL},  // level 37
    {449, 0x53, 0x634fa095916d118aULL},  // level 34
    {449, 0x54, 0xe3c9855a9199ac91ULL},  // level 34
    {449, 0x55, 0xedc7f361453953c5ULL},  // level 34
    {449, 0x56, 0x500c0199b0b29bcaULL},  // level 36
    {449, 0x57, 0xdd54bb0c8ca161beULL},  // level 34
    {449, 0x58, 0x03fff42d02996e78ULL},  // level 37
    {449, 0x59, 0xb2a806b84310c83eULL},  // level 34
    {449, 0x5f, 0x7f9ceb937cbaae55ULL},  // level 2
    {449, 0x67, 0x880cf1648e95dd38ULL},  // level 36
    {449, 0x75, 0x10ab4b5691c95a3fULL},  // level 34
    {449, 0x77, 0x3c337e2e4bf98fc6ULL},  // level 1
    {449, 0x79, 0x92cc862614687ccfULL},  // level 3
    {449, 0x7d, 0x9e2834980864b838ULL},  // level 34
    {449, 0x7f, 0xd8409eb4b34e6101ULL},  // level 34
    {449, 0x81, 0x2049ba895b0e70bbULL},  // level 4
    {449, 0x84, 0xf5e9c69a2a261eb8ULL},  // level 36
    {449, 0x86, 0xe666069bad7ef001ULL},  // level 34
    {449, 0x8b, 0x0fdc175bd2db85d8ULL},  // level 36
    {449, 0xc2, 0xbda369c0b43b5a01ULL},  // level 34
    {449, 0xc9, 0x90d9321becf3b924ULL},  // level 37
    {449, 0xca, 0x75668e15672246baULL},  // level 37
    {449, 0xcb, 0xdbadab95b9cfc36dULL},  // level 37
    {449, 0xcc, 0xad246f3cd3c851c0ULL},  // level 37
    {449, 0xcf, 0x3103ca18b15cd2d7ULL},  // level 37
    {450, 0x09, 0x2a413b53d77f0700ULL},  // level 5
    {450, 0x0e, 0x0b72b6196abad28dULL},  // level 5
    {450, 0x17, 0x403ac3da793cb29aULL},  // level 5
    {450, 0x1a, 0xb12bc633b520ef89ULL},  // level 5
    {450, 0x1b, 0x943e8b275cfce9deULL},  // level 6
    {450, 0x1c, 0x340363c1dfeafdebULL},  // level 5
    {450, 0x1d, 0xff1defd4d1b64cd9ULL},  // level 5
    {450, 0x1e, 0x11bf023931e4c050ULL},  // level 6
    {450, 0x25, 0x7a0a54d4ca8e0e86ULL},  // level 11
    {450, 0x26, 0xb3f51bd7179d3652ULL},  // level 11
    {450, 0x27, 0xb2b50f81665c3de9ULL},  // level 6
    {450, 0x28, 0x8fb31faacdc7700bULL},  // level 11
    {450, 0x2c, 0xb9321cb53c2cfc84ULL},  // level 8
    {450, 0x2d, 0xde2c42a24ad3b739ULL},  // level 7
    {450, 0x2e, 0xca3faace67e9985bULL},  // level 11
    {450, 0x2f, 0x13f9ba1b0048ac70ULL},  // level 11
    {450, 0x30, 0x505680b1dc2f35b3ULL},  // level 11
    {450, 0x3e, 0xc6550b52b4091f9cULL},  // level 11
    {450, 0x40, 0xf26f706ac56aa265ULL},  // level 11
    {450, 0x43, 0xb6e556ac21238c6dULL},  // level 5
    {450, 0x4a, 0xc6f9192f160b2741ULL},  // level 9
    {450, 0x5a, 0xb01e853ed5452183ULL},  // level 11
    {450, 0x60, 0xc07eb6e1feeb8a93ULL},  // level 5
    {450, 0x61, 0xf88dac93249bb49bULL},  // level 10
    {450, 0x62, 0x1b7637f2edcc40a9ULL},  // level 6
    {450, 0x63, 0xcf4b35b3589d45ddULL},  // level 5
    {450, 0x65, 0x87d63564f6d62c76ULL},  // level 9
    {450, 0x66, 0x6b2c60b6e132ee37ULL},  // level 11
    {451, 0x0a, 0xdb5f357a2ea59825ULL},  // level 14
    {451, 0x0b, 0xb8f7e2f8dc21da4bULL},  // level 14
    {451, 0x11, 0x37d167d2c25a4aacULL},  // level 13
    {451, 0x12, 0x54a3c52d7cfb8900ULL},  // level 13
    {451, 0x13, 0xd57cc3086560f7e2ULL},  // level 13
    {451, 0x16, 0xeee2d8db02f24cc0ULL},  // level 13
    {451, 0x1a, 0xb4a7a9e035be8489ULL},  // level 12
    {451, 0x1b, 0x79b02a56993f4027ULL},  // level 16
    {451, 0x1c, 0x368cf7c1dab2c523ULL},  // level 12
    {451, 0x1d, 0x4e3dadc80d1923a1ULL},  // level 12
    {451, 0x1e, 0x2e0c327d348ded78ULL},  // level 14
    {451, 0x27, 0xfee8a3ce8e866cd7ULL},  // level 12
    {451, 0x31, 0x94f8eb5e010748a7ULL},  // level 15
    {451, 0x32, 0x7f89e14ff9f2803bULL},  // level 14
    {451, 0x33, 0xc1cbc82f163c9a9eULL},  // level 15
    {451, 0x34, 0x6b97762b4e30e518ULL},  // level 12
    {451, 0x35, 0x803caf25b80ca0e6ULL},  // level 14
    {451, 0x37, 0x4432afd9737bf23dULL},  // level 14
    {451, 0x39, 0x41372df6b356ea51ULL},  // level 15
    {451, 0x3a, 0x6c0e6632739cb0caULL},  // level 15
    {451, 0x3b, 0xcc2261af573e5c95ULL},  // level 12
    {451, 0x40, 0x89fcfe994d80ee68ULL},  // level 17
    {451, 0x42, 0x6c7c9aeb8ac22e42ULL},  // level 14
    {451, 0x43, 0xbd34f55980885816ULL},  // level 12
    {451, 0x5d, 0x5b56fb4f6d8794bbULL},  // level 14
    {451, 0x5e, 0x527a5f520f243acbULL},  // level 17
    {451, 0x67, 0x871823c7c45490d2ULL},  // level 12
    {451, 0x68, 0x5325702f2b5e61b1ULL},  // level 15
    {451, 0x69, 0x2605e6f42838b1c6ULL},  // level 12
    {451, 0x6a, 0x556f497eadf03672ULL},  // level 16
    {451, 0x6b, 0xd6d0c65b130a7d71ULL},  // level 17
    {451, 0x6d, 0xe9ab459b3ada79b8ULL},  // level 14
    {451, 0x6e, 0x0c50fed237c5c763ULL},  // level 14
    {451, 0x6f, 0xb9090eb92847de79ULL},  // level 16
    {451, 0x70, 0xc38547ec53dfa1c8ULL},  // level 17
    {451, 0x71, 0x340c79e4c3b527aaULL},  // level 15
    {451, 0x72, 0xdff596232d59f13bULL},  // level 12
    {451, 0x73, 0x41579c8393f92682ULL},  // level 13
    {451, 0x74, 0x38607c0d80c31af6ULL},  // level 15
    {452, 0x11, 0xbeec2485fa6ba4d4ULL},  // level 21
    {452, 0x12, 0x139437ba3f90f08aULL},  // level 21
    {452, 0x13, 0xa52341a6190da531ULL},  // level 22
    {452, 0x16, 0x610306dd9d845d54ULL},  // level 20
    {452, 0x17, 0x30cf8d0e69ed981aULL},  // level 18
    {452, 0x1a, 0x09078b73e174d803ULL},  // level 18
    {452, 0x1b, 0x39e8834a970a0060ULL},  // level 23
    {452, 0x1d, 0x05d6835e233ccfa2ULL},  // level 18
    {452, 0x1e, 0x855b43a9957dfce9ULL},  // level 19
    {452, 0x1f, 0x1fa5dffdcf03a46eULL},  // level 19
    {452, 0x39, 0x8e8c3ce97a8c04daULL},  // level 19
    {452, 0x3a, 0xbafdb84c01b50e72ULL},  // level 23
    {452, 0x40, 0x90aff097ea59b6e9ULL},  // level 25
    {452, 0x43, 0x2611c4d5ed174defULL},  // level 18
    {452, 0x46, 0x3dc3da78f78e8c5aULL},  // level 19
    {452, 0x47, 0x71c7f574e0736ddaULL},  // level 22
    {452, 0x86, 0x3832408024559b30ULL},  // level 19
    {452, 0x87, 0xc9c7ea64fe82e9efULL},  // level 18
    {452, 0x88, 0x018fe638f6c12fb5ULL},  // level 18
    {452, 0x89, 0xd801dcfe342c9695ULL},  // level 22
    {452, 0x8b, 0x3bf1d712f1c65b8fULL},  // level 18
    {452, 0x8d, 0x698b740a62e927ffULL},  // level 21
    {452, 0x8e, 0xe7310334ce3774bdULL},  // level 18
    {452, 0x91, 0x8b54c56fc167e485ULL},  // level 19
    {452, 0x92, 0xe4e99b56ead80e0aULL},  // level 19
    {452, 0x93, 0x24832aeb3a86833eULL},  // level 19
    {452, 0x94, 0x4c7334d8ae951060ULL},  // level 19
    {452, 0x96, 0xb96858c6781be6a5ULL},  // level 18
    {452, 0x97, 0x9688866fb1b10669ULL},  // level 18
    {452, 0x9b, 0x87338d9bbd7ba85aULL},  // level 24
    {452, 0x9c, 0x7fd9b23523ccb1b9ULL},  // level 23
    {452, 0x9d, 0x07d4944c6c1cb995ULL},  // level 18
    {452, 0x9e, 0x57b21e8dfeaaa0a3ULL},  // level 20
    {452, 0x9f, 0x37ea2e2988a1485aULL},  // level 20
    {452, 0xa0, 0xfa655341481e2893ULL},  // level 20
    {452, 0xa2, 0x620c4d450742e888ULL},  // level 18
    {452, 0xa4, 0x6c0740277224549aULL},  // level 20
    {452, 0xa6, 0xea05ba6b7110ea43ULL},  // level 21
    {452, 0xa7, 0xc9af993a3e64b2c5ULL},  // level 21
    {452, 0xa8, 0x51f029a301f7c9fcULL},  // level 20
    {452, 0xa9, 0x51a38c0bbf8f1164ULL},  // level 20
    {452, 0xaa, 0xff787b31cef399cdULL},  // level 20
    {452, 0xab, 0x65105f96b873a304ULL},  // level 25
    {452, 0xba, 0x7255a359ed9f39b4ULL},  // level 22
    {452, 0xbb, 0x83efaf9b9af61f0dULL},  // level 20
    {452, 0xbc, 0x0136b678a4ac609cULL},  // level 20
    {452, 0xbd, 0x0ac647151fa84a46ULL},  // level 20
    {452, 0xbe, 0x18fbb4c4aa718be6ULL},  // level 25
    {452, 0xbf, 0xec5114e264b35c8eULL},  // level 25
    {453, 0x11, 0x5707718fb189e3d3ULL},  // level 26
    {453, 0x13, 0xdc8d128a35d96771ULL},  // level 26
    {453, 0x14, 0x977f62ed1b04b128ULL},  // level 28
    {453, 0x17, 0x54679d7b8209dee0ULL},  // level 26
    {453, 0x1a, 0xed24a1f147a38074ULL},  // level 26
    {453, 0x1b, 0x2ff052d4fee940a7ULL},  // level 26
    {453, 0x1c, 0x4fc50d58d44f2da9ULL},  // level 26
    {453, 0x1d, 0x9a467126990c9bbeULL},  // level 26
    {453, 0x1e, 0x16b4c6f4cebfc569ULL},  // level 28
    {453, 0x1f, 0xa84e0f2d49434153ULL},  // level 26
    {453, 0x25, 0x8c09e0caf02af5c2ULL},  // level 28
    {453, 0x37, 0x03fa2a850e7bd806ULL},  // level 33
    {453, 0x39, 0x4285cbc763e8e69bULL},  // level 27
    {453, 0x3a, 0x7b5be3fe1387c889ULL},  // level 27
    {453, 0x40, 0xdb5a60cc3e2ba601ULL},  // level 33
    {453, 0x43, 0x6048981961eeca06ULL},  // level 26
    {453, 0x46, 0x185be45d18c51809ULL},  // level 27
    {453, 0x47, 0xb8b06a37d1b84bcdULL},  // level 30
    {453, 0x49, 0x646fa43ee3ee8447ULL},  // level 27
    {453, 0x4a, 0x3550249a4ef0f75dULL},  // level 27
    {453, 0x82, 0x0e002dc54c71ef49ULL},  // level 26
    {453, 0x84, 0xff4e67aad2b202b0ULL},  // level 32
    {453, 0x85, 0x58db69382b93785dULL},  // level 30
    {453, 0x86, 0x9b1756fe214aa9c1ULL},  // level 27
    {453, 0x8d, 0x0fc931d48d1a2b75ULL},  // level 27
    {453, 0x8e, 0xf4736a0a00b5b4b5ULL},  // level 26
    {453, 0x93, 0x93a9eedf15f992b6ULL},  // level 33
    {453, 0x95, 0x3e67ebab221631beULL},  // level 26
    {453, 0x98, 0x598b59ee98d59960ULL},  // level 32
    {453, 0x99, 0xeba0c4d4a5254b92ULL},  // level 31
    {453, 0x9e, 0x4bc594f34250765dULL},  // level 26
    {453, 0x9f, 0x149ecb3367f54d8aULL},  // level 26
    {453, 0xad, 0xcf78381ef8dcd5d7ULL},  // level 28
    {453, 0xaf, 0x2e30e6ccbe9d24b5ULL},  // level 28
    {453, 0xb0, 0x128576b6192e3fbfULL},  // level 26
    {453, 0xb2, 0x64778f533be9fa55ULL},  // level 27
    {453, 0xb3, 0x55b113db491a8f68ULL},  // level 28
    {453, 0xb4, 0x5001e9ad72927999ULL},  // level 29
    {453, 0xb5, 0xdb87b7e562c9f5d2ULL},  // level 31
    {453, 0xb6, 0x80e8df2fd2145936ULL},  // level 29
    {453, 0xb7, 0x55c283cdaac94c34ULL},  // level 27
    {453, 0xb8, 0x0ab4dc5b6b687f9aULL},  // level 30
    {453, 0xb9, 0xbd9d0a51d7780cc1ULL},  // level 32
    {453, 0xc0, 0xea685b383cde4ab8ULL},  // level 28
    {453, 0xc1, 0x9c6ab4d1ea62a4beULL},  // level 28
    {453, 0xc2, 0xd321977fdac93b89ULL},  // level 27
    {453, 0xc3, 0xb34a7a1028eca898ULL},  // level 26
    {453, 0xc4, 0x7e186d3d5b56f525ULL},  // level 30
    {453, 0xc6, 0xbc291fe3ca66e763ULL},  // level 29
};

void step(World& world, std::uint16_t keys = 0) {
    for (int part = 0; part < 3; ++part) {
        world.step(part, keys);
    }
}

// A level as it is once its start has had its say.
World started(const LoadedLevel& loaded) {
    World world = start_world(loaded);
    for (int tick = 0; tick < 600; ++tick) {
        const bool starting = std::ranges::any_of(
            world.entities, [](const auto& entity) { return entity && entity->kind == kind::kLevelStart; });
        if (!starting && tick > 4) {
            break;
        }
        step(world, tick % 2 == 0 ? key::kS : std::uint16_t{0});
    }
    return world;
}

// The placement's entity in `world` (made, if it isn't there), in one situation: the run as a number.
std::optional<std::uint64_t> run_of(World world, int placement, const Situation& situation, std::string* trace) {
    constexpr int kTicks = 120;
    const Placement& placed = world.placements.at(static_cast<std::size_t>(placement));
    world.hold_camera(placed.x - 160, placed.y - 88, 320, 176);
    const auto find = [&world, placement]() -> Entity* {
        for (const auto& entity : world.entities) {
            if (entity && entity->placement == placement) {
                return entity.get();
            }
        }
        return nullptr;
    };
    Entity* entity = find();
    if (entity == nullptr) {
        entity = world.create_placed(placement);
    }
    if (entity == nullptr) {
        return std::nullopt;
    }
    const int slot = entity->slot;
    const int ahead = entity->facing_left() ? -situation.viking_ahead : situation.viking_ahead;
    const int played = world.players.at(0).viking;
    for (int viking = 0; viking < kVikingSlots; ++viking) {
        if (Entity* he = world.at(viking)) {
            if (viking == played) {
                he->move_to(entity->x + ahead, entity->y - situation.viking_up);
            } else {  // the others: out of it
                he->move_to(entity->x + (viking == 0 ? 150 : 140), entity->y - 60);
                he->health = 0;
                he->dead = true;
            }
        }
    }
    entity->move_to(entity->x, entity->y - situation.lifted);
    assets::Fnv1a64 hash;
    std::vector<std::uint8_t> written;
    const auto add = [&hash, &written] {
        hash.update(std::as_bytes(std::span{written}));
        const std::uint64_t so_far = hash.value();
        written.clear();
        return so_far;
    };
    for (int tick = 0; tick < kTicks; ++tick) {
        if (tick == situation.at_tick) {
            if (Entity* told = world.at(slot); told != nullptr && situation.message != 0) {
                told->message = situation.message;
                told->message_value =
                    situation.message == message::kAsked ? static_cast<std::uint16_t>(played) : situation.value;
            }
            if (situation.switches) {
                world.switches = 0xffff;
            }
        }
        if (situation.switches && tick == situation.at_tick + 50) {
            world.switches = 0;
        }
        step(world);
        Writer to{written};
        for (const auto& each : world.entities) {
            to(static_cast<bool>(each));
            if (each) {
                to(static_cast<const EntityState&>(*each));
            }
        }
        to(world.pieces);
        to(world.cues);
        to(world.switches);
        world.cues.clear();
        const std::uint64_t so_far = add();
        if (trace != nullptr) {
            *trace += std::format("{:3} {:016x}", tick, so_far);
            for (const auto& each : world.entities) {
                if (each) {
                    *trace += std::format(" | {}:{:02x} {},{} f{:04x} h{} m{:x} a{:04x}/{}", each->slot, each->kind,
                                          each->x, each->y, each->flags, each->health, each->message,
                                          each->sprite.program, each->sprite.delay);
                }
            }
            *trace += '\n';
        }
    }
    Writer to{written};
    to(world.map.cells);
    return add();
}

// Every kind the levels of one world place (its object database's).
void check_pinned(int database) {
    if (!std::filesystem::exists(LVR_ORIGINAL_DIR)) {
        SKIP("no " LVR_ORIGINAL_DIR " (put your own copy of the game there)");
    }
    const auto files = assets::GameFiles::open(LVR_ORIGINAL_DIR);
    REQUIRE(files);
    const char* wanted = std::getenv("LVR_PINNED_TRACE");  // NOLINT(concurrency-mt-unsafe)
    std::string trace;
    std::string differing;
    std::set<std::pair<int, std::uint16_t>> seen;
    for (int number = 1; number <= 37; ++number) {
        const auto loaded = load_level(*files, number);
        REQUIRE(loaded);
        if (loaded->database_entry != database) {
            continue;
        }
        std::optional<World> world;
        for (int index = 0; index < static_cast<int>(loaded->level.placements.size()); ++index) {
            const std::uint16_t kind = loaded->level.placements[static_cast<std::size_t>(index)].kind;
            if (kind < kVikingSlots || kind == kind::kLevelStart || seen.contains({loaded->database_entry, kind}) ||
                !make_kind(kind, loaded->database_entry)) {
                continue;
            }
            if (!world) {
                world = started(*loaded);
            }
            const bool traced = wanted != nullptr && std::format("{}:{:02x}", loaded->database_entry, kind) == wanted;
            assets::Fnv1a64 all;
            bool ran = false;
            for (std::size_t which = 0; which < kSituations.size(); ++which) {
                if (traced) {
                    trace += std::format("--- situation {}\n", which);
                }
                const auto run = run_of(*world, index, kSituations[which], traced ? &trace : nullptr);
                if (!run) {
                    break;
                }
                ran = true;
                all.update(std::as_bytes(std::span{&*run, 1}));
            }
            if (!ran) {
                continue;  // (not made here: the level doesn't load its sprites; another placement of it may be)
            }
            seen.insert({loaded->database_entry, kind});
            const auto pinned = std::ranges::find_if(
                kPinned, [&](const Pinned& row) { return row.database == loaded->database_entry && row.kind == kind; });
            if (pinned == std::end(kPinned) || pinned->run != all.value()) {
                differing += std::format("\n    {{{}, 0x{:02x}, 0x{:016x}ULL}},  // level {}{}", loaded->database_entry,
                                         kind, all.value(), number, pinned == std::end(kPinned) ? " (new)" : "");
            }
        }
    }
    if (wanted != nullptr) {
        if (!trace.empty()) {
            std::ofstream{"build/pinned-trace.txt"} << trace;
        }
    }
    CHECK(seen.size() > 20);
    INFO("kinds that do otherwise than pinned (their lines as they are now):" << differing);
    CHECK(differing.empty());
}

}  // namespace

TEST_CASE("real data: every kind the spaceship's levels place, in the same situations, does what it did",
          "[real-data]") {
    check_pinned(database::kSpaceship);
}
TEST_CASE("real data: every kind the prehistoric levels place, in the same situations, does what it did",
          "[real-data]") {
    check_pinned(database::kPrehistoric);
}
TEST_CASE("real data: every kind Egypt's levels place, in the same situations, does what it did", "[real-data]") {
    check_pinned(database::kEgypt);
}
TEST_CASE("real data: every kind the factory's levels place, in the same situations, does what it did", "[real-data]") {
    check_pinned(database::kFactory);
}
TEST_CASE("real data: every kind the wacky world's levels place, in the same situations, does what it did",
          "[real-data]") {
    check_pinned(database::kWacky);
}
