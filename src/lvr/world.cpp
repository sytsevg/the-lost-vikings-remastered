#include "lvr/world.hpp"

#include <algorithm>
#include <utility>

#include "lvr/movement.hpp"
#include "lvr/terrain.hpp"

namespace lvr {

namespace {

// A kind whose behaviour isn't written yet.
class Unwritten : public Entity {
  public:
    void update(World& /*world*/) override {}
};

constexpr int kMargin = 16;   // the active area: the view and this much around it
constexpr int kTextCell = 8;  // a cell of the text layer, across and down

}  // namespace

std::array<KindRecord, kKinds> kind_records(const assets::ObjectDatabase& database) {
    std::array<KindRecord, kKinds> kinds{};
    for (std::size_t kind = 0; kind < kinds.size() && kind < database.records.size(); ++kind) {
        const assets::ObjectRecord& record = database.records[kind];
        const std::uint8_t pieces = record.bytes[2];
        const std::uint16_t sprites = record.word(0);
        // Two bits choose the pool: packed sprites the middle one; the count's top bit, with or without that, the
        // front one.
        const Pool pool = (pieces & 0x80U) != 0 ? Pool::kFront
                                                : (sprites == KindRecord::kPackedSprites ? Pool::kMiddle : Pool::kBack);
        kinds.at(kind) = KindRecord{.sprite_entry = sprites,
                                    .pieces = static_cast<int>(pieces & 0x7fU),
                                    .pool = pool,
                                    .health = record.word(7),
                                    .width = record.bytes[9],
                                    .height = record.bytes[10],
                                    .kind_value = record.word(0x0B),
                                    .hit_class = record.word(0x0D),
                                    .hit_mask = record.word(0x0F),
                                    .max_step_x = wrapped(record.word(0x11)),
                                    .max_step_y = wrapped(record.word(0x13))};
    }
    return kinds;
}

Entity* World::create(const Creation& creation) {
    if (creation.placement >= 0 && std::cmp_less(creation.placement, gone.size()) &&
        gone.test(static_cast<std::size_t>(creation.placement))) {
        return nullptr;
    }
    int slot = 0;
    while (entities.at(static_cast<std::size_t>(slot))) {
        if (++slot == slots()) {
            return nullptr;
        }
    }
    const KindRecord& record = kinds.at(creation.kind % kKinds);
    std::uint16_t base = 0;
    if (record.sprite_entry != KindRecord::kNoSprites && record.sprite_entry != KindRecord::kPackedSprites) {
        const auto loaded = std::ranges::find(sprite_sets, record.sprite_entry, &LoadedSpriteSet::entry);
        if (loaded == sprite_sets.end()) {
            return nullptr;  // the level doesn't load this kind's sprites
        }
        base = loaded->base;
    }
    std::unique_ptr<Entity> made = make ? make(creation.kind) : nullptr;
    if (!made) {
        made = make_entity<Unwritten>();
    }
    Entity& entity = *made;
    entity.slot = slot;
    entity.kind = creation.kind;
    entity.placement = creation.placement;
    entity.flags = creation.flags;
    entity.argument = creation.argument;
    entity.health = record.health;
    entity.kind_value = record.kind_value;
    entity.hit_class = record.hit_class;
    entity.hit_mask = record.hit_mask;
    entity.max_step_x = record.max_step_x;
    entity.max_step_y = record.max_step_y;
    entity.creator = creation.creator;
    entity.x = entity.previous_x = wrapped(creation.x);
    entity.y = entity.previous_y = wrapped(creation.y);
    entity.width = record.width;
    entity.height = record.height;
    entity.box.left = wrapped(entity.x - (record.width / 2));
    entity.box.right = wrapped(entity.box.left + record.width - 1);
    entity.box.top = wrapped(entity.y - (record.height / 2));
    entity.box.bottom = wrapped(entity.box.top + record.height - 1);
    const bool own_size = creation.half_width < 0;
    entity.half_width = wrapped(own_size ? record.width / 2 : creation.half_width);
    entity.half_height = wrapped(own_size ? record.height / 2 : creation.half_height);
    entity.sprite = Sprite{.count = record.pieces, .base = base};
    if (record.pieces != 0 && !take_pieces(pieces, entity.sprite, record.pool,
                                           PieceStart{.colour = static_cast<std::uint8_t>(
                                                          (unsigned{creation.flags} & entity_flag::kColour) >> 1U),
                                                      .mirrored = entity.facing_left(),
                                                      .flipped = entity.upside_down(),
                                                      .large = (creation.flags & entity_flag::kLargePieces) != 0})) {
        return nullptr;
    }
    entities.at(static_cast<std::size_t>(slot)) = std::move(made);
    return &entity;
}

void World::remove(int slot) {
    if (!entities.at(static_cast<std::size_t>(slot))) {
        return;
    }
    removed_.push_back(std::move(entities.at(static_cast<std::size_t>(slot))));
    const Entity* entity = removed_.back().get();
    if (entity->sprite.count != 0) {
        let_go(pieces, entity->sprite);
    }
    if (Entity* creator = at(entity->creator)) {
        creator->last_created = kNobody;
    }
    if (Entity* created = at(entity->last_created)) {
        created->creator = kNobody;
    }
    if (!ending && entity->placement >= 0 && entity->has_flag(entity_flag::kCreatedAgainAtOnce)) {
        const Entity* again = nullptr;
        for (const Player& player : views()) {  // in any player's view
            const Camera& camera = player.camera;
            again = create_if_in(entity->placement, View{.left = wrapped(camera.x - kMargin),
                                                         .right = wrapped(camera.x + camera.view_width + kMargin),
                                                         .top = wrapped(camera.y - kMargin),
                                                         .bottom = wrapped(camera.y + camera.view_height + kMargin)});
            if (again != nullptr) {
                break;
            }
        }
        // Created in the slot of the one whose turn it is (it removed itself), or below it: the tick's turns have
        // passed it by, and it has its first one after the tick's moves (where the others look at what they ran
        // into): it is there and shows, but doesn't move yet.
        if (again != nullptr && updating != kNobody && again->slot <= updating) {
            created_late.push_back(again->slot);
        }
    }
}

Entity* World::create_placed(int index) {
    const Placement& placement = placements.at(static_cast<std::size_t>(index));
    return create(Creation{.kind = placement.kind,
                           .x = placement.x,
                           .y = placement.y,
                           .flags = placement.flags,
                           .argument = placement.argument,
                           .placement = index,
                           .half_width = placement.width / 2,
                           .half_height = placement.height / 2});
}

void World::create_always_active() {
    for (std::size_t index = 0; index < placements.size(); ++index) {
        if (placements[index].always_active()) {
            (void)create_placed(static_cast<int>(index));
        }
    }
}

Entity* World::create_if_in(int index, const View& view) {
    if (index < 0 || std::cmp_greater_equal(index, placements.size())) {
        return nullptr;
    }
    const Placement& placement = placements[static_cast<std::size_t>(index)];
    const int half_width = placement.width / 2;
    const int half_height = placement.height / 2;
    if (wrapped(placement.x + half_width) < view.left || wrapped(placement.x - half_width) >= view.right ||
        wrapped(placement.y + half_height) < view.top || wrapped(placement.y - half_height) >= view.bottom) {
        return nullptr;
    }
    for (int slot = first_placed_slot; slot < slots(); ++slot) {
        const Entity* entity = at(slot);
        if (entity != nullptr && entity->placement == index) {
            return nullptr;  // it is there already
        }
    }
    return create_placed(index);
}

void World::create_in_views() {
    for (const Player& player : views()) {
        create_in_view(player, ViewPart::kWhole);
    }
}

void World::create_in_view(const Player& player, ViewPart part) {
    const Camera& camera = player.camera;
    View view{.left = wrapped(camera.x - kMargin),
              .right = wrapped(camera.x + camera.view_width + kMargin),
              .top = wrapped(camera.y - kMargin),
              .bottom = wrapped(camera.y + camera.view_height + kMargin)};
    // A strip: the 32 pixels at that edge of the active area.
    switch (part) {
        case ViewPart::kWhole:
            break;
        case ViewPart::kLeft:
            view.right = wrapped(camera.x + kMargin);
            break;
        case ViewPart::kRight:
            view.left = wrapped(camera.x + camera.view_width - kMargin);
            break;
        case ViewPart::kBottom:
            view.top = wrapped(camera.y + camera.view_height - kMargin);
            break;
        case ViewPart::kTop:
            view.bottom = wrapped(camera.y + kMargin);
            break;
    }
    for (int* edge : {&view.left, &view.right, &view.top, &view.bottom}) {
        *edge = std::max(*edge, 0);
    }
    for (std::size_t index = 0; index < placements.size(); ++index) {
        (void)create_if_in(static_cast<int>(index), view);
    }
}

void World::save(Writer& to) const {
    to.measured([this](Writer& part) { part(static_cast<const WorldState&>(*this)); });
    to(static_cast<std::uint32_t>(entities.size()));
    for (const OwnedEntity& entity : entities) {
        to(static_cast<bool>(entity));
        if (entity) {
            to(entity->kind);
            to.measured([&entity](Writer& part) { entity->save(part); });
        }
    }
}

bool World::load(Reader& from) {
    from.measured([this](Reader& part) { part(static_cast<WorldState&>(*this)); });
    // What is read is taken as it is, so what the engine counts on is looked at: as many slots as this world's rules
    // give, each entity in the slot it says it is in, its pieces of the layer and its placement the level's.
    std::uint32_t count = 0;
    from(count);
    if (!from.ok() || count != entities.size()) {
        return false;
    }
    entities.clear();
    entities.resize(count);
    removed_.clear();
    const auto sound = [this](const Entity& entity, std::size_t index) {
        const auto most = static_cast<int>(pieces.size());
        return std::cmp_equal(entity.slot, index) && entity.sprite.first >= 0 && entity.sprite.first < most &&
               entity.sprite.count >= 0 && entity.sprite.count <= most && entity.placement >= -1 &&
               std::cmp_less(entity.placement, placements.size());
    };
    for (std::size_t index = 0; index < entities.size(); ++index) {
        OwnedEntity& slot = entities[index];
        bool there = false;
        from(there);
        if (!there) {
            continue;
        }
        std::uint16_t kind = 0;
        from(kind);
        std::unique_ptr<Entity> made = make ? make(kind) : nullptr;
        if (!made) {
            made = make_entity<Unwritten>();
        }
        from.measured([&made](Reader& part) { made->load(part); });
        if (!from.ok() || !sound(*made, index)) {
            return false;
        }
        slot = std::move(made);
    }
    return from.ok();
}

std::array<int, 2> World::view_for(int player, std::array<int, 2> asked) const {
    const Camera& camera = players.at(static_cast<std::size_t>(player)).camera;
    // (A demo plays at the original's view, whatever the zoom: its recording is the original's play, and a larger
    // view takes in more of the level, its entities there at other times.)
    if (rules != Rules::kRemaster || scene > scene::kLastLevel || !has_hud || map.cells.empty() ||
        map.pixel_width() < kViewWidth || map.pixel_height() < kViewHeight || attract) {
        return {camera.view_width, camera.view_height};
    }
    return {std::min(asked[0], map.pixel_width()), std::min(asked[1], map.pixel_height())};
}

Camera World::camera_for_view(int player, int width, int height) const {
    const Player& whose = players.at(static_cast<std::size_t>(player));
    const Camera& camera = whose.camera;
    Camera placed = camera;
    const bool larger = width > camera.view_width || height > camera.view_height;
    placed.view_width = width;
    placed.view_height = height;
    placed.covered = height > kViewHeight ? kHudRows : 0;  // a larger view has the HUD over its bottom
    set_camera_limits(placed, map.width, map.height);
    const Entity* viking = whose.viking != kNobody ? at(whose.viking) : nullptr;
    if (larger || viking == nullptr) {
        start_camera(placed, camera.x + (camera.view_width / 2),
                     camera.y + ((camera.view_height - camera.covered) / 2));
    } else {
        start_camera(placed, viking->x, viking->y);
    }
    return placed;
}

void World::set_view(int player, int width, int height) {
    Player& whose = players.at(static_cast<std::size_t>(player));
    Camera& camera = whose.camera;
    const Camera before = camera;
    camera = camera_for_view(player, width, height);
    // The text stays where it is in the level, as nearly as its cells allow. (It is the first player's view's.)
    // Online a box at a place of the level stays there (Line::in_level): only the room the layer has changes.
    if (player == 0 && online && text.in_level) {
        text.columns = std::clamp(width / kTextCell, 0, kTextLayerColumns);
        text.rows = std::clamp(height / kTextCell, 0, kTextLayerRows);
    } else if (player == 0) {
        text.resize(width / kTextCell, height / kTextCell, (before.x / kTextCell) - (camera.x / kTextCell),
                    (before.y / kTextCell) - (camera.y / kTextCell));
    }
    whose.strip_x = cell_of(camera.x);
    whose.strip_y = cell_of(camera.y);
    whose.view_to_fill = true;
}

void World::hold_camera(int x, int y, int width, int height) {
    set_view(0, width, height);
    Player& player = host();
    Camera& camera = player.camera;
    camera.x = std::clamp(x, 0, std::max(0, camera.max_x));
    camera.y = std::clamp(y, 0, std::max(0, camera.max_y));
    camera.moved_x = camera.moved_y = 0;
    player.strip_x = cell_of(camera.x);
    player.strip_y = cell_of(camera.y);
    camera_held = true;
}

void World::create_scrolled_in() {
    for (Player& player : views()) {
        const int across = cell_of(player.camera.x);
        if (across != player.strip_x) {
            const bool left = wrapped(across) < wrapped(player.strip_x);
            player.strip_x = across;
            create_in_view(player, left ? ViewPart::kLeft : ViewPart::kRight);
        }
        const int down = cell_of(player.camera.y);
        if (down != player.strip_y) {
            const bool up = wrapped(down) < wrapped(player.strip_y);
            player.strip_y = down;
            create_in_view(player, up ? ViewPart::kTop : ViewPart::kBottom);
        }
    }
}

// --- The tick ---

void Entity::outside_active_area(World& world) {
    world.remove(slot);
}

Entity* World::create_by(Entity& creator, std::uint16_t kind, int x, int y, std::uint16_t argument,
                         std::uint16_t flags) {
    constexpr std::uint16_t kOwnBits = 0x00fe;  // facing, colours ... as its creator
    constexpr std::uint16_t kAskedBits = entity_flag::kAlwaysActive | entity_flag::kLargePieces;
    Entity* created = create(Creation{
        .kind = kind,
        .x = x,
        .y = y,
        .flags = static_cast<std::uint16_t>((unsigned{creator.flags} & kOwnBits) | (unsigned{flags} & kAskedBits)),
        .argument = argument,
        .creator = creator.slot});
    if (created != nullptr) {
        creator.last_created = created->slot;
        if (created->slot < creator.slot) {
            created_below.push_back(created->slot);
        }
    }
    return created;
}

void World::play(Entity& entity, Animation animation) const {
    start_animation(entity.sprite, program_of(animation));
}

std::uint16_t World::program_of(Animation animation) const {
    std::uint16_t program = animation.place;
    const int home = animation.home;
    const AnimationPlaces* paired = places;
    if (home != database::kSpaceship) {
        const auto index = static_cast<std::size_t>(home - database::kSpaceship);
        paired = home == database || places_from == nullptr || index >= kWorlds ? nullptr : &places_from->at(index);
    }
    if (paired != nullptr) {
        if (const auto here = paired->find(program); here != paired->end()) {
            program = here->second;
        }
    }
    return program;
}

void World::animate(Entity& entity) {
    Body body{.x = entity.x,
              .y = entity.y,
              .facing_left = entity.facing_left(),
              .push_x = entity.push_x,
              .push_y = entity.push_y,
              .flipped = entity.upside_down()};
    std::vector<std::uint8_t> effects;
    std::vector<std::uint16_t> unloaded;
    const std::uint16_t program = entity.sprite.program;
    if (!step_animation(pieces, entity.sprite, body,
                        AnimationContext{.programs = programs,
                                         .tables = &animation_tables,
                                         .packed_entries = packed_entries,
                                         .unloaded = &unloaded},
                        effects)) {
        note_missing({.kind = entity.kind, .what = program, .program = true});
    }
    for (const std::uint16_t entry : unloaded) {
        note_missing({.kind = entity.kind, .what = entry, .program = false});
    }
    for (const std::uint8_t effect : effects) {
        cues.push_back(SoundCue{.kind = SoundCue::Kind::kEffect,
                                .value = effect,
                                .tune = 0,
                                .entity = entity.slot,
                                .x = entity.x,
                                .y = entity.y});
    }
    entity.push_x = body.push_x;
    entity.push_y = body.push_y;
    add_speed(entity, gravity, level_push);
}

void World::note_missing(const Missing& what) {
    if (std::ranges::find(missing, what) == missing.end()) {  // each once: a long game doesn't fill it
        missing.push_back(what);
    }
}

void World::hide_pieces(const Entity& entity) {
    for (int index = entity.sprite.first; index < entity.sprite.first + entity.sprite.count; ++index) {
        Piece& piece = piece_at(index);
        piece.hidden = true;
        piece.erase |= 2U;
    }
}

void World::show_after_blink(const Entity& viking, bool erased_too) {
    Piece& piece = piece_at(viking.sprite.first);
    piece.blinked_off = false;
    piece.redraw = 2;
    if (erased_too) {
        piece.erase = 0;
    }
}

void World::show_pieces(const Entity& entity) {
    for (int index = entity.sprite.first; index < entity.sprite.first + entity.sprite.count; ++index) {
        Piece& piece = piece_at(index);
        piece.hidden = false;
        piece.blinked_off = false;
        piece.redraw = 2;
        piece.erase = 0;
    }
}

void World::read_keys(const StepInput& input) {
    for (std::size_t i = 0; std::cmp_less(i, player_count); ++i) {
        Player& player = players.at(i);
        const std::uint16_t keys = input.players.at(i).keys;
        player.pressed = static_cast<std::uint16_t>(keys & ~unsigned{player.keys_before});
        player.held = player.keys_before = keys;
        player.pace = input.players.at(i).pace;
    }
}

int World::player_of(int slot) const noexcept {
    for (int who = 0; who < player_count; ++who) {
        const Player& player = players[static_cast<std::size_t>(who)];
        if (player.controls && player.viking == slot) {
            return who;
        }
    }
    return kNobody;
}

bool World::is_played(int slot) const noexcept {
    return player_of(slot) != kNobody;
}

const Camera& World::camera_on(int slot) const noexcept {
    const int who = player_of(slot);
    return who != kNobody ? players[static_cast<std::size_t>(who)].camera : host().camera;
}

void World::move_player(int who, int slot) {
    Player& player = players.at(static_cast<std::size_t>(who));
    if (player.viking == slot) {
        return;
    }
    if (player.controls && player.viking != kNobody) {  // the Viking he leaves: to the first in its line
        int next = kNobody;
        for (int other = 0; other < player_count; ++other) {
            const Player& viewer = players.at(static_cast<std::size_t>(other));
            if (other != who && !viewer.controls && viewer.viking == player.viking &&
                (next == kNobody || viewer.in_line < players.at(static_cast<std::size_t>(next)).in_line)) {
                next = other;
            }
        }
        if (next != kNobody) {
            players.at(static_cast<std::size_t>(next)).controls = true;
            keys_from.at(static_cast<std::size_t>(player.viking)) = next;
        }
    }
    const int owner = slot != kNobody ? player_of(slot) : kNobody;
    player.viking = slot;
    player.controls = owner == kNobody;
    if (slot == kNobody) {
        return;
    }
    if (owner == kNobody) {
        keys_from.at(static_cast<std::size_t>(slot)) = who;
    } else {
        player.in_line = ++line_joins;
    }
}

void World::player_leaves(int player) {
    Player& gone = players.at(static_cast<std::size_t>(player));
    if (!gone.here) {
        return;
    }
    move_player(player, kNobody);  // (his Viking to the first in its line)
    gone.here = false;
    gone.held = gone.pressed = 0;
    gone.lines.clear();
    gone.next_line = 0;
    gone.said.clear();
    gone.waiting_for_key = false;
}

void World::choose_vikings() {
    for (int i = 0; i < player_count; ++i) {
        Player& player = players.at(static_cast<std::size_t>(i));
        player.viking = !player.here ? kNobody : (has_vikings && i < kVikingSlots ? i : 0);
        player.controls = true;
        player.in_line = 0;
    }
    for (int viking = 0; viking < kVikingSlots; ++viking) {
        const bool played = viking < player_count && players.at(static_cast<std::size_t>(viking)).here;
        keys_from.at(static_cast<std::size_t>(viking)) = played ? viking : 0;
    }
}

std::uint8_t World::absent() const noexcept {
    unsigned bits = 0;
    for (int who = 0; who < player_count; ++who) {
        bits |= players[static_cast<std::size_t>(who)].here ? 0U : 1U << static_cast<unsigned>(who);
    }
    return static_cast<std::uint8_t>(bits);
}

void World::watch_recording() {
    for (int who = 1; who < player_count; ++who) {
        Player& other = players.at(static_cast<std::size_t>(who));
        other.viking = kNobody;
        other.controls = false;
        if (const Entity* followed = at(followed_by(other))) {
            start_camera(other.camera, followed->x, followed->y);
            other.strip_x = cell_of(other.camera.x);
            other.strip_y = cell_of(other.camera.y);
            other.view_to_fill = true;
        }
    }
    keys_from.fill(0);
}

void World::player_arrives(int player) {
    Player& coming = players.at(static_cast<std::size_t>(player));
    if (coming.here) {
        return;
    }
    coming.here = true;
    coming.viking = kNobody;
    coming.controls = true;
    coming.held = coming.pressed = coming.keys_before = 0;
    int viking = has_vikings ? kNobody : 0;  // (a scene without Vikings: his view follows its first slot)
    if (has_vikings) {
        const auto alive = [this](int slot) {
            const Entity* entity = at(slot);
            return entity != nullptr && !entity->dead;
        };
        for (int slot = 0; slot < kVikingSlots && viking == kNobody; ++slot) {
            viking = alive(slot) && player_of(slot) == kNobody ? slot : kNobody;  // one nobody plays
        }
        for (int slot = 0; slot < kVikingSlots && viking == kNobody; ++slot) {
            viking = alive(slot) ? slot : kNobody;  // else the first living one's line
        }
    }
    move_player(player, viking);
    coming.camera = Camera{};
    set_camera_limits(coming.camera, map.width, map.height);
    if (const Entity* followed = at(viking != kNobody ? viking : 0)) {
        start_camera(coming.camera, followed->x, followed->y);
    }
    coming.strip_x = cell_of(coming.camera.x);
    coming.strip_y = cell_of(coming.camera.y);
    coming.view_to_fill = true;
}

bool World::well_in_view(const Entity& entity, const Camera& camera) const noexcept {
    constexpr int kInset = 31;  // this far inside the view on every side (258 across and 114 down in the original's)
    const int left = wrapped(camera.x + kInset);
    const int top = wrapped(camera.y + kInset);
    return left < entity.x && wrapped(left + camera.view_width - (2 * kInset)) >= entity.x && top < entity.y &&
           wrapped(top + camera.view_height - (2 * kInset)) >= entity.y;
}

bool World::can_be_spoken_to(const Entity& entity) const noexcept {
    constexpr int kAtRest = 4;
    const Camera& camera = camera_on(entity.slot);
    return is_played(entity.slot) && static_cast<std::uint16_t>(camera.moved_x) < kAtRest &&
           static_cast<std::uint16_t>(camera.moved_y) < kAtRest && well_in_view(entity, camera);
}

namespace {

// The text cell of the level a camera's corner is in.
std::array<std::int16_t, 2> text_corner(const Camera& camera) noexcept {
    return {static_cast<std::int16_t>(static_cast<std::uint16_t>(camera.x) / kTextCell),
            static_cast<std::int16_t>(static_cast<std::uint16_t>(camera.y) / kTextCell)};
}

}  // namespace

void World::say_at_point(int number, int anchor, int x, int y) {
    // Laid out in the view of the player it is said to (an Aside); else in the first player's, whose the text
    // layer is.
    const bool aside = talking_to != kNobody;
    const Camera& camera = aside ? players.at(static_cast<std::size_t>(talking_to)).camera : host().camera;
    const int columns = aside ? std::min(camera.view_width / kTextCell, kTextLayerColumns) : text.columns;
    const int rows = aside ? std::min(camera.view_height / kTextCell, kTextLayerRows) : text.rows;
    if (auto line = box_at_point(texts, number, anchor, x, y, camera.x, camera.y, columns, rows)) {
        line->in_level = true;  // (used online: there it stays at its place of the level in every view)
        const auto [left, top] = text_corner(camera);
        line->origin_x = left;
        line->origin_y = top;
        say(*line);
    }
}

void World::say_at_cell(int number, int anchor, int column, int row) {
    if (auto line = box_at(texts, number, anchor, column, row)) {
        if (talking_to != kNobody) {  // in the middle of his view, as the text layer would put it in a larger one
            const Camera& camera = players.at(static_cast<std::size_t>(talking_to)).camera;
            const int columns = std::min(camera.view_width / kTextCell, kTextLayerColumns);
            const int rows = std::min(camera.view_height / kTextCell, kTextLayerRows);
            line->column = static_cast<std::uint16_t>(line->column + ((columns - kOriginalTextColumns) / 2));
            line->row = static_cast<std::uint16_t>(line->row + ((rows - kOriginalTextRows) / 2));
            line->by_point = true;
        }
        say(*line);
    }
}

void World::show_players_lines() {
    for (Player& player : playing()) {
        if (player.waiting_for_key) {
            if ((player.pressed & key::kAction) == 0) {
                player.held = player.pressed = 0;
                continue;
            }
            player.waiting_for_key = false;  // answered: the key does nothing else
            player.held = player.pressed = 0;
        }
        while (player.next_line < player.lines.size()) {
            const Line line = player.lines[player.next_line++];
            if (line.kind == Line::Kind::kClear) {
                player.said.clear();
            } else if (line.kind == Line::Kind::kWaitForKey) {
                player.waiting_for_key = true;
                player.held = player.pressed = 0;
                break;
            } else {
                player.said.push_back(line);
            }
        }
        if (!player.waiting_for_key) {
            player.lines.clear();
            player.next_line = 0;
        }
    }
}

void World::speak_at_point(std::uint16_t colour, int number, int anchor, int x, int y) {
    colour_boxes(colour);
    say_at_point(number, anchor, x, y);
    wait_for_key();
    clear_text();
}

bool World::show_lines(const StepInput& input) {
    while (next_line < lines.size()) {
        // The Vikings being played are shown, whatever their blink was at.
        for (const Player& player : playing()) {
            if (const Entity* viking = player.controls && player.viking != kNobody ? at(player.viking) : nullptr) {
                show_after_blink(*viking, false);
            }
        }
        const Line line = lines[next_line++];
        text.show(line, texts);
        if (line.kind == Line::Kind::kClear) {  // the playfield is drawn again, twice
            count_picture(pieces);
            count_picture(pieces);
        }
        read_keys(input);
        if (line.kind == Line::Kind::kWaitForKey) {
            // The wait's first pass, at once: no key can be new in it.
            read_keys(input);
            turn_colours();
            waiting_for_key = true;
            return true;
        }
    }
    lines.clear();
    next_line = 0;
    return false;
}

void World::step(int part, const StepInput& input) {
    if (part == 0) {
        read_keys(input);
    }
    tick_part(part);
}

void World::tick_part(int part) {
    if (online) {
        // What was said to each player alone, and each one's inventory, are part of the tick (offline they hold
        // it: Play::step).
        if (part == 0) {
            show_players_lines();
        }
        inventories_in_tick(*this, part);
    }
    if (part == 0) {
        switch_viking();
        check_viking_in_view();
        for (Player& player : views()) {
            if (std::exchange(player.view_to_fill, false)) {
                create_in_view(player, ViewPart::kWhole);
            }
        }
        create_scrolled_in();
    }
    run(part);
}

void World::run(int part, bool starting) {
    const auto turn = [this](int slot) {
        Entity* entity = at(slot);
        if (entity == nullptr) {
            return;
        }
        if (entity->has_flag(entity_flag::kCountingDown) && entity->countdown != 0) {
            --entity->countdown;
        }
        updating = slot;
        if (entity->has_flag(entity_flag::kLeftTheActiveArea)) {
            if (!entity->dead) {
                entity->outside_active_area(*this);
            }
        } else {
            entity->update(*this);
        }
        forget_removed();
    };
    if (part == 0) {
        for (auto& entity : entities) {  // a tick's push starts from nothing
            if (entity) {
                entity->push_x = entity->push_y = 0;
            }
        }
        created_below.clear();
        created_late.clear();
        for (int slot = 0; slot < slots(); ++slot) {
            turn(slot);
            // The list may grow as they take their turns.
            // NOLINTNEXTLINE(modernize-loop-convert)
            for (std::size_t i = 0; i < created_below.size(); ++i) {
                turn(created_below[i]);
            }
            created_below.clear();
        }
        updating = kNobody;
        for (auto& entity : entities) {
            if (entity) {
                move(*entity);
            }
        }
        for (auto& entity : entities) {
            if (entity && entity->has_flag(entity_flag::kPutOnGround)) {
                put_on_ground(*this, *entity);
            }
        }
        for (int slot = 0; slot < slots(); ++slot) {
            if (std::ranges::find(created_late, slot) != created_late.end()) {
                turn(slot);
                continue;
            }
            if (Entity* entity = at(slot); entity != nullptr && entity->moved_by == kMovesItself) {
                entity->after_move(*this);
            }
        }
        updating = kNobody;
        created_late.clear();
        move_attached();
    } else if (part == 1) {
        if (has_vikings && !starting) {
            fall_back_viking();
        }
        for (int slot = 0; slot < slots(); ++slot) {
            if (Entity* entity = at(slot)) {
                entity->check_hits(*this);
            }
        }
    }
    if (part == 2 && !starting) {  // after the tick's second picture
        count_down_shake();
    }
    // (In a scene without Vikings the view follows what is in the first slot the same way: the night the
    // Vikings are taken moves its director to scroll.)
    // The tick's first picture measures how far the Viking is out of the box; the other two only move their share
    // of that, also when he died in between (the last Viking's death leaves nobody to follow).
    for (Player& player : views()) {  // each player's view his Viking
        Camera& camera = player.camera;
        if (camera_held) {
            camera.moved_x = camera.moved_y = 0;
        } else if (const int followed = followed_by(player);
                   const Entity* viking = followed != kNobody ? at(followed) : nullptr) {
            follow(camera, viking->x, viking->y, part);
        } else if (part != 0) {
            follow(camera, 0, 0, part);
        }
    }
    if (part == 2) {
        mark_outside_active_area();
    }
    shift_sprites(part);
    if (part == 2) {
        update_hud();
    }
    if (part == 2 && !starting) {
        turn_colours();
    }
    count_picture(pieces);
}

std::uint16_t World::random() noexcept {
    if (attract) {
        const auto swapped = static_cast<std::uint16_t>((unsigned{demo_seed} >> 8U) | (unsigned{demo_seed} << 8U));
        const auto rotated = static_cast<std::uint16_t>(
            (unsigned{swapped} << 3U) | (((unsigned{swapped} >> 15U) & 1U) << 1U) | ((unsigned{swapped} >> 14U) & 1U));
        demo_seed = static_cast<std::uint16_t>(swapped ^ rotated);
        return rotated;
    }
    constexpr std::uint32_t kMultiplier = 0x015a4e35;
    seed = (seed * kMultiplier) + 1U;
    return static_cast<std::uint16_t>(seed >> 16U);
}

void World::update_hud() {
    for (std::size_t square = 0; square < shown_items.size(); ++square) {
        const std::uint16_t item = items.at(square / kSquares).at(square % kSquares);
        if (item != shown_items.at(square)) {
            shown_items.at(square) = item;
            square = static_cast<std::size_t>(chosen_square[kVikingSlots - 1]) + (std::size_t{kSquares} * 2);
        }
    }
}

void World::load_colours(std::size_t offset) {
    constexpr std::size_t kBytes = std::size_t{16} * 3;
    if (offset + kBytes > programs.size()) {
        return;
    }
    const auto colours = programs.subspan(offset, kBytes);
    (void)assets::load_palette(palette, colours, 192);
    (void)assets::load_palette(palette, colours, 224);
}

void World::turn_colours() {
    for (std::size_t i = cycles.size(); i-- > 0;) {
        ColourCycle& cycle = cycles[i];
        if (!cycle.running || cycle.left == 0) {
            continue;
        }
        if (--cycle.left != 0) {
            continue;
        }
        const assets::Rgb last = palette.at(cycle.to);
        if (cycle.to >= cycle.from) {
            for (std::size_t colour = cycle.to; colour > cycle.from; --colour) {
                palette.at(colour) = palette.at(colour - 1);
            }
        } else {
            for (std::size_t colour = cycle.to; colour < cycle.from; ++colour) {
                palette.at(colour) = palette.at(colour + 1);
            }
        }
        palette.at(cycle.from) = last;
    }
    for (ColourCycle& cycle : cycles) {
        if (cycle.running && cycle.left == 0) {
            cycle.left = cycle.delay;
        }
    }
}

// --- A level's rules ---

namespace {

constexpr int kBlinkTicks = 21;
constexpr int kJustSwitched = 5;  // what the camera's last move is set to when the Viking changes

}  // namespace

int World::nearest_viking(const Entity& entity) {
    int best = 65536;
    for (int slot = 0; slot < kVikingSlots; ++slot) {
        const Entity* viking = at(slot);
        if (viking == nullptr || viking->health == 0) {
            continue;
        }
        const int across = wrapped(entity.x - viking->x);
        const int down = wrapped(entity.y - viking->y);
        const int distance = static_cast<std::uint16_t>((across < 0 ? -across : across) + (down < 0 ? -down : down));
        if (distance < best) {
            best = distance;
            last_nearest_viking = slot;
        }
    }
    return last_nearest_viking;
}

World::Offset World::offset_to(const Entity& entity, int slot) const {
    const Entity* other = at(slot);
    if (other == nullptr) {
        return {};
    }
    return {.ahead = entity.facing_left() ? wrapped(entity.x - other->x) : wrapped(other->x - entity.x),
            .below = entity.upside_down() ? wrapped(entity.y - other->y) : wrapped(other->y - entity.y)};
}

void World::switch_viking() {
    if (!has_vikings) {
        return;
    }
    for (int who = 0; who < player_count; ++who) {
        Player& player = players.at(static_cast<std::size_t>(who));
        const bool previous = (player.pressed & key::kPrevious) != 0;
        if (player.viking == kNobody || (!previous && (player.pressed & key::kNext) == 0)) {
            continue;
        }
        int viking = player.viking;
        bool found = false;
        while (!found) {
            viking = previous ? (viking == 0 ? kVikingSlots - 1 : viking - 1)
                              : (viking == kVikingSlots - 1 ? 0 : viking + 1);
            if (viking == player.viking) {
                break;  // no other has health left
            }
            const Entity* other = at(viking);
            found = other != nullptr && other->health != 0;
        }
        if (!found) {
            continue;
        }
        show_after_blink(*entities.at(static_cast<std::size_t>(viking)), false);
        move_player(who, viking);
        player.camera.moved_x = player.camera.moved_y = kJustSwitched;
    }
}

void World::check_viking_in_view() {
    constexpr int kSlack = 12;
    if (!has_vikings) {
        return;
    }
    for (Player& player : playing()) {
        const Entity* viking = player.controls && player.viking != kNobody ? at(player.viking) : nullptr;
        if (viking == nullptr) {
            continue;
        }
        // 12 pixels of slack on every side; while the camera is at the top, nothing is too high or too low.
        const Camera& camera = player.camera;
        const bool in_view = wrapped(viking->x - camera.x + kSlack) >= 0 &&
                             wrapped(camera.x + camera.view_width + kSlack - viking->x) >= 0 &&
                             (camera.y == 0 || (wrapped(viking->y - camera.y + kSlack) >= 0 &&
                                                wrapped(camera.y + camera.view_height - viking->y) >= 0));
        if (!in_view) {
            player.held = player.pressed = 0;
            continue;
        }
        if (player.shown_viking != player.viking) {
            if (player.shown_viking != kNobody) {
                const Entity* before = at(player.shown_viking);
                if (before != nullptr && !before->dead) {
                    show_after_blink(*before, true);
                }
            }
            player.shown_viking = player.viking;
            player.blink = kBlinkTicks;
        }
        if (player.blink == 0) {
            continue;
        }
        --player.blink;
        if ((static_cast<unsigned>(player.blink) & 2U) != 0) {  // hidden two ticks out of four
            --player.blink;
            Piece& piece = piece_at(viking->sprite.first);
            piece.blinked_off = true;
            piece.redraw = 0;
            piece.erase = 2;
            continue;
        }
        show_after_blink(*viking, true);
    }
}

void World::fall_back_viking() {
    const auto alive = [this](int slot) {
        const Entity* viking = at(slot);
        return viking != nullptr && !viking->dead;
    };
    // A dead Viking's player first, then his viewers in their line's order.
    std::array<int, kMostPlayers> order{};
    std::size_t count = 0;
    for (const bool players_first : {true, false}) {
        const std::size_t first = count;
        for (int who = 0; who < player_count; ++who) {
            const Player& player = players.at(static_cast<std::size_t>(who));
            if (player.controls == players_first && player.viking != kNobody && !alive(player.viking)) {
                order.at(count++) = who;
            }
        }
        std::sort(order.begin() + static_cast<std::ptrdiff_t>(first),
                  order.begin() + static_cast<std::ptrdiff_t>(count), [this](int one, int other) {
                      return players.at(static_cast<std::size_t>(one)).in_line <
                             players.at(static_cast<std::size_t>(other)).in_line;
                  });
    }
    for (std::size_t i = 0; i < count; ++i) {
        const int who = order.at(i);
        Player& player = players.at(static_cast<std::size_t>(who));
        player.camera.moved_x = player.camera.moved_y = kJustSwitched;
        int viking = player.viking;
        int next = kNobody;
        for (int tried = 0; tried < kVikingSlots - 1 && next == kNobody; ++tried) {
            viking = viking == kVikingSlots - 1 ? 0 : viking + 1;
            next = alive(viking) ? viking : kNobody;
        }
        move_player(who, next);
        if (next == kNobody) {
            game_over = true;
        }
    }
}

void World::count_down_shake() noexcept {
    for (Shake* shake : {&shake_x, &shake_y}) {
        if (shake->ticks != 0) {
            --shake->ticks;
            if (shake->amount != 0) {
                shake->offset ^= shake->amount;
                continue;
            }
        }
        shake->offset = 0;
    }
}

void World::flip_across(Entity& entity) {
    entity.flags ^= entity_flag::kFacingLeft;
    const int twice = entity.x * 2;
    const std::int16_t left = wrapped(twice - entity.box.right - 1);
    entity.box.right = wrapped(twice - entity.box.left - 1);
    entity.box.left = left;
    if (entity.sprite.count == 0) {
        return;
    }
    for (int index = entity.sprite.first; index < entity.sprite.first + entity.sprite.count; ++index) {
        Piece& piece = piece_at(index);
        piece.x = wrapped(twice - piece.x - piece.size);
        piece.mirrored = !piece.mirrored;
        piece.redraw = piece.erase = 2;
    }
}

void World::flip_down(Entity& entity) {
    entity.flags ^= entity_flag::kUpsideDown;
    const int twice = entity.y * 2;
    const std::int16_t top = wrapped(twice - entity.box.bottom - 1);
    entity.box.bottom = wrapped(twice - entity.box.top - 1);
    entity.box.top = top;
    if (entity.sprite.count == 0) {
        return;
    }
    for (int index = entity.sprite.first; index < entity.sprite.first + entity.sprite.count; ++index) {
        Piece& piece = piece_at(index);
        piece.y = wrapped(twice - piece.y - piece.size);
        piece.flipped = !piece.flipped;
        piece.redraw = piece.erase = 2;
    }
}

void World::move_attached() {
    for (auto& owned : entities) {
        if (!owned || owned->moved_by == kMovesItself) {
            continue;
        }
        Entity& entity = *owned;
        if (entity.moved_by >= kMovedFreely) {
            shift(entity, entity.push_x, entity.push_y);
        } else if (const Entity* carrier =
                       entities.at(static_cast<std::size_t>(entity.moved_by) % entities.size()).get()) {
            if (carrier->facing_left() != entity.facing_left()) {
                flip_across(entity);
            }
            if (carrier->upside_down() != entity.upside_down()) {
                flip_down(entity);
            }
            // To the carrier's place plus its own push, which counts the other way for one facing left.
            const int across = wrapped(carrier->x - entity.x);
            entity.push_x = wrapped(entity.facing_left() ? across - entity.push_x : across + entity.push_x);
            const int down = wrapped(carrier->y - entity.y);
            entity.push_y = wrapped(entity.upside_down() ? down - entity.push_y : down + entity.push_y);
            shift(entity, entity.push_x, entity.push_y);
        }
        entity.moved_by = kMovesItself;
    }
}

void World::shift_sprites(int picture) {
    for (auto& owned : entities) {
        if (!owned || owned->sprite.count == 0) {
            continue;
        }
        const int dx = share_of_move(wrapped(owned->x - owned->previous_x), picture);
        const int dy = share_of_move(wrapped(owned->y - owned->previous_y), picture);
        if (dx != 0 || dy != 0) {
            shift_pieces(pieces, owned->sprite, dx, dy);
        }
    }
}

World::View World::active_area(const Camera& camera) noexcept {
    // The area's left and top edges stop at the level's; its right edge is measured from where the left edge
    // would be without that, its bottom edge from the top edge as stopped.
    const int unclamped_left = wrapped(camera.x - kMargin);
    return View{.left = std::max(unclamped_left, 0),
                .right = wrapped(unclamped_left + camera.view_width + (2 * kMargin)),
                .top = std::max<int>(wrapped(camera.y - kMargin), 0),
                .bottom = wrapped(std::max<int>(wrapped(camera.y - kMargin), 0) + camera.view_height + (2 * kMargin))};
}

bool World::outside(const Entity& entity, const View& area) noexcept {
    return wrapped(entity.x + entity.half_width) < area.left || wrapped(entity.x - entity.half_width) >= area.right ||
           wrapped(entity.y + entity.half_height) < area.top || wrapped(entity.y - entity.half_height) >= area.bottom;
}

void World::mark_outside_active_area() {
    for (int slot = kVikingSlots; slot < slots(); ++slot) {
        Entity* entity = at(slot);
        if (entity == nullptr || entity->stays_active()) {
            continue;
        }
        if (std::ranges::all_of(
                views(), [entity](const Player& player) { return outside(*entity, active_area(player.camera)); })) {
            entity->set_flag(entity_flag::kLeftTheActiveArea);
        }
    }
}

bool World::at_edge_of_view(const Entity& entity, bool across, bool forwards, int far, int near) const noexcept {
    const int at = across ? entity.x : entity.y;
    const auto past = [&](const Player& player) {
        const Camera& camera = player.camera;
        const int corner = across ? camera.x : camera.y;
        const int size = across ? camera.view_width : camera.view_height;
        const int edge = wrapped(forwards ? corner + size + far : corner - near);
        return forwards ? at >= edge : at < edge;
    };
    const auto in_area = [&entity](const Player& player) { return !outside(entity, active_area(player.camera)); };
    if (std::ranges::none_of(views(), in_area)) {
        return std::ranges::all_of(views(), past);
    }
    return std::ranges::all_of(views(), [&](const Player& player) { return !in_area(player) || past(player); });
}

}  // namespace lvr
