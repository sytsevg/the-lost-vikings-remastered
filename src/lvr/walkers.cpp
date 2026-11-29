// The enemies that walk back and forth and strike a Viking they touch.

#include <cstdint>
#include <memory>
#include <span>

#include "lvr/enemies.hpp"
#include "lvr/hits.hpp"
#include "lvr/kinds.hpp"
#include "lvr/shared.hpp"
#include "lvr/terrain.hpp"
#include "lvr/world.hpp"

namespace lvr {

namespace {

// A robot that walks back and forth and hurts a Viking it touches (then it stands for a moment).
class WalkingRobot : public Enemy {
  public:
  protected:
    Looks looks() const override {
        switch (s.at) {
            case At::kWalking:
                return {stopped_by(walls()), touching_an_enemy(), touching_a_viking()};
            case At::kFalling:
                return {stopped_by(walls()), lands_on(ground())};
            case At::kHurt:
                return {stopped_by(walls())};
            default:
                return {};
        }
    }
    void turn(World& world) override {
        switch (s.at) {
            case At::kStart:
                appear(world, anim::kWalkerAppears);
                return set_off(world);
            case At::kWalking:
                return when_walking(world);
            case At::kFalling:
                return when_falling(world);
            case At::kHurt:
                return when_hurt(world);
            case At::kLed:
                if (told_all(world)) {
                    return;
                }
                return led_on(world);
        }
    }
    void when_walking(World& world) {
        if (saw.wall) {
            turn_round(world, kTurnedTicks);
        }
        turn_from_colleague(world);
        if (saw.viking != kNobody) {
            target = saw.viking;
            speed_x = 0;
            countdown = 35;
            knock(world, saw.viking);
        }
        if (told_all(world)) {
            return;
        }
        stay_in_view(world);
        if (!can_walk_on(world, *this)) {
            if (!on_ground(world)) {
                start_falling();
                s.at = At::kFalling;
                world.animate(*this);
                return;
            }
            turn_round(world, 20);
        } else if (countdown == 0) {
            if (speed_x == 0) {
                speed_x = kPace;
            }
            face_viking_behind(world);
        }
        return walk(world);
    }
    void when_falling(World& world) {
        if (landed_from_fall()) {
            return set_off(world);
        }
        if (told_all(world)) {
            return;
        }
        world.animate(*this);
    }
    void when_hurt(World& world) {
        if (saw.wall) {
            speed_x = 0;
        }
        if (animation_over()) {
            return set_off(world);
        }
        world.animate_on_ground(*this);
    }
    void recovered(World& /*world*/) override {}

  private:
    enum class At : std::uint8_t { kStart, kWalking, kFalling, kHurt, kLed };
    static constexpr std::int16_t kPace = px(3);

    void set_off(World& world) {
        speed_x = kPace;
        world.play(*this, anim::kWalkerWalks);
        walk(world);
    }
    void walk(World& world) {
        world.animate_on_ground(*this);
        s.at = At::kWalking;
    }

    // A blow, in his own way; whatever else he is told he forgets.
    bool struck(World& world) override {
        switch (message) {
            case message::kSwordBlow:
            case message::kArrowBlow:
            case message::kHeadButt:
            case message::kBlast: {
                world.sound(*this, effect::kEnemyHurt);
                const bool from_the_right = blow_from_the_right();
                if (!survives_blow(*this)) {
                    leave_remains(world);
                    return true;
                }
                speed_x = facing_left() == from_the_right ? px(3) : px(-4);
                stop_falling();
                world.play(*this, anim::kWalkerIsHurt);
                world.animate_on_ground(*this);
                s.at = At::kHurt;
                return true;
            }
            default:
                message = 0;
                return false;
        }
    }
    void led_to_attack(World& world) override {
        speed_x = 0;
        follow(world, anim::kWalkerWalks, Led::kAnimated);
        s.at = At::kLed;
    }
    void led_to_stand(World& world) override {
        speed_x = 0;
        follow(world, anim::kWalkerWalks, Led::kAnimated);
        s.at = At::kLed;
    }
    void led_to_walk(World& world) override {
        speed_x = kPace;
        follow(world, anim::kWalkerWalks, Led::kMoving);
        s.at = At::kLed;
    }

    struct Saved {
        At at = At::kStart;
    } s;
    LVR_SAVES(Enemy)
};

// What the walkers that strike share (the prehistoric brawlers, Egypt's mummy, the wacky world's clown): they walk
// back and forth, turn at walls and ledges, and when a Viking touches them who is about level with them they turn
// to him and strike, for as long as he touches. A kind gives its Ways and what is its own: its striking (what it
// does to the Viking, and in which order it looks at the rest), and how a director leads it.
class Striker : public Enemy {
  public:
    Looks looks() const override {
        const TileTypes& stops = ways().stops();
        switch (striker.at) {
            case At::kAppeared:
            case At::kStriking:
                return {touching_one_of_the_vikings_class()};
            case At::kWalking:
                return ways().minds_colleagues
                           ? Looks{stopped_by(stops), touching_an_enemy(), touching_one_of_the_vikings_class()}
                           : Looks{stopped_by(stops), touching_one_of_the_vikings_class()};
            case At::kFalling:
                return {stopped_by(stops), lands_on(ground())};
            default:
                return {};
        }
    }

  protected:
    enum class At : std::uint8_t { kStart, kAppeared, kWalking, kStriking, kFalling, kLed, kAiming, kAfterShot };
    struct Ways {
        Animation appears, walks, strikes;
        Animation falls{};                    // place 0: he falls as he walks
        const TileTypes& (*stops)() = walls;  // what turns him round
        bool minds_colleagues = true;         // another enemy ahead of him turns him round
        std::uint16_t wall_pause = 0;         // ticks before he turns again, after a wall
        std::uint16_t ledge_pause = 0;        // and after a ledge
    };

    virtual const Ways& ways() const = 0;
    virtual std::int16_t pace() const = 0;
    // His first turn's beginning.
    virtual void appears(World& world) { appear(world, ways().appears); }
    // A turn of striking the Viking he deals with.
    virtual void when_striking(World& world) = 0;
    // A turn of what only the clown does (At::kAiming, At::kAfterShot).
    virtual void when_shooting(World& /*world*/) {}
    virtual void when_led(World& world) {
        if (told_all(world)) {
            return;
        }
        led_on(world);
    }
    // What ends his turn before anything he is told: the clown's spikes.
    virtual bool dies(World& /*world*/) { return false; }
    // On his way, after the turn's looks; `turned`: he has just turned at a ledge.
    virtual void go_on(World& world, bool turned) {
        if (!turned) {
            face_viking_behind(world);
        }
        walking(world);
    }
    // As he starts to strike.
    virtual void shout(World& /*world*/) {}

    void turn(World& world) final {
        switch (striker.at) {
            case At::kStart:
                appears(world);
                if (is_falling()) {
                    return fall(world);
                }
                striker.at = At::kAppeared;
                return;
            case At::kAppeared:
                if (saw.viking != kNobody) {
                    target = saw.viking;
                    return touched(world);
                }
                return set_off(world);
            case At::kWalking:
                return when_walking(world);
            case At::kStriking:
                return when_striking(world);
            case At::kFalling:
                return when_falling(world);
            case At::kLed:
                return when_led(world);
            case At::kAiming:
            case At::kAfterShot:
                return when_shooting(world);
        }
    }
    void when_walking(World& world) {
        if (saw.wall) {
            turn_round(world, ways().wall_pause);
        }
        turn_from_colleague(world);
        if (saw.viking != kNobody) {
            target = saw.viking;
            return touched(world);
        }
        if (dies(world) || told_all(world)) {
            return;
        }
        stay_in_view(world);
        bool turned = false;
        if (!can_walk_on(world, *this)) {
            if (!on_ground(world)) {
                return fall(world);
            }
            turn_round(world, ways().ledge_pause);
            turned = true;
        }
        go_on(world, turned);
    }
    void when_falling(World& world) {
        if (landed_from_fall()) {
            return set_off(world);
        }
        if (dies(world) || told_all(world)) {
            return;
        }
        world.animate(*this);
    }

    void set_off(World& world) {
        world.play(*this, ways().walks);
        speed_x = pace();
        walking(world);
    }
    void walking(World& world) {
        world.animate_on_ground(*this);
        striker.at = At::kWalking;
    }
    void fall(World& world) {
        if (ways().falls.place != 0) {
            world.play(*this, ways().falls);
        }
        start_falling();
        world.animate(*this);
        striker.at = At::kFalling;
    }
    // A Viking touches him: about level with him (or another one that is), he turns to him and strikes.
    void touched(World& world) {
        World::Offset to;
        if (!level_with(world, to)) {
            return walking(world);
        }
        if (to.ahead < 0) {
            turn_round(world);
        }
        strike(world);
    }
    void strike(World& world) {
        shout(world);
        world.play(*this, ways().strikes);
        speed_x = 0;
        striker.still_touching = true;
        world.animate(*this);
        striker.at = At::kStriking;
    }
    // The Viking he deals with is struck: hurt from his side, a spark between them.
    void hit(World& world) {
        Entity* other = world.at(target);
        if (other == nullptr || other->kind >= kVikingSlots) {
            return;
        }
        harm(*other, message::kStruck, 2, facing_left());
        world.spawn(*this, kind::kSpark, x + (facing_left() ? -14 : 14), y - 4, 0, entity_flag::kLargePieces);
    }

    struct Saved {
        At at = At::kStart;
        bool still_touching = false;
    } striker;
    LVR_SAVES_AS(Enemy, striker)
};

// An enemy that walks back and forth inside the view and strikes a Viking he touches. Two kinds: the second walks
// faster.
class Brawler : public Striker {
  protected:
    const Ways& ways() const override {
        static constexpr Ways kWays{.appears = anim::kBrawlerAppears,
                                    .walks = anim::kBrawlerWalks,
                                    .strikes = anim::kBrawlerStrikes,
                                    .stops = solid,
                                    .wall_pause = kTurnedTicks,
                                    .ledge_pause = kTurnedTicks};
        return kWays;
    }
    std::int16_t pace() const override { return kind == prehistoric_kind::kFastBrawler ? px(4) : px(3); }
    void appears(World& world) override {
        world.play(*this, anim::kBrawlerAppears);
        world.animate(*this);
        take_kept_health();
        acts_as = tile::kEnemy;
        count_down();
    }
    void when_striking(World& world) override {
        if (saw.viking != kNobody) {
            target = saw.viking;
            striker.still_touching = true;
        }
        World::Offset to;
        if (striker.still_touching && level_with(world, to)) {
            if (to.ahead < 0) {
                turn_round(world);
            }
            if (animation_over()) {
                hit(world);
            }
        } else if (sprite.packed_frame == kStrikeOver) {
            return set_off(world);
        }
        if (told_all(world)) {
            return;
        }
        if (!on_ground(world)) {
            world.play(*this, anim::kBrawlerWalks);
            return fall(world);
        }
        striker.still_touching = false;
        world.animate(*this);
    }
    void recovered(World& world) override { set_off(world); }

  private:
    static constexpr std::uint16_t kStrikeOver = 10;  // the frame his strike ends with

    // What a scene tells him (Enemy::told_all). (Nothing in the levels does; the cutscenes' database has the same
    // kind.)
    void led_to_attack(World& world) override { lead(world, anim::kBrawlerStrikes, 0, true); }
    void led_to_stand(World& world) override { lead(world, anim::kBrawlerWalks, 0, false); }
    void led_to_walk(World& world) override { lead(world, anim::kBrawlerWalks, px(4), true); }
    void lead(World& world, Animation animation, std::int16_t speed, bool moving) {
        speed_x = speed;
        follow(world, animation, moving ? Led::kMoving : Led::kStill);
        striker.at = At::kLed;
    }
};

// An enemy that shuffles back and forth (his walk moves him, not a speed) and takes hold of a Viking he touches
// who is about level with him: the Viking is gone.
class Mummy : public Striker {
  protected:
    const Ways& ways() const override {
        static constexpr Ways kWays{.appears = anim::kMummyAppears,
                                    .walks = anim::kMummyWalks,
                                    .strikes = anim::kMummyGrabs,
                                    .falls = anim::kMummyFalls,
                                    .wall_pause = kTurnedTicks,
                                    .ledge_pause = 30};
        return kWays;
    }
    std::int16_t pace() const override { return 0; }
    void when_striking(World& world) override {
        if (saw.viking != kNobody) {
            target = saw.viking;
            striker.still_touching = true;
        }
        World::Offset to;
        if (striker.still_touching && level_with(world, to)) {
            if (to.ahead < 0) {
                turn_round(world);
            }
            if (animation_over()) {
                Entity* other = world.at(target);
                if (other != nullptr && other->kind < kVikingSlots) {
                    other->message = message::kMummified;
                    other->forget_blow_side();
                    if (facing_left()) {
                        other->message_value |= kFromTheRight;
                    }
                    world.spawn(*this, kind::kSpark, x + (facing_left() ? -14 : 14), y - 4, 0,
                                entity_flag::kLargePieces);
                }
            }
        } else if (sprite.packed_frame == kGrabOver) {
            return set_off(world);
        }
        if (told_all(world)) {
            return;
        }
        striker.still_touching = false;
        if (!on_ground(world)) {
            return fall(world);
        }
        world.animate(*this);
    }
    void recovered(World& world) override {
        if (striker.still_touching) {
            return strike(world);
        }
        countdown = 30;
        set_off(world);
    }

  private:
    static constexpr std::uint16_t kGrabOver = 11;

    void led_to_attack(World& world) override { lead(world, anim::kMummyGrabs, true, true); }
    void led_to_stand(World& world) override { lead(world, anim::kMummyWalks, true, false); }
    void led_to_walk(World& world) override { lead(world, anim::kMummyWalks, false, true); }
    void lead(World& world, Animation animation, bool stops, bool moving) {
        if (stops) {
            speed_x = 0;
        }
        follow(world, animation, moving ? Led::kMoving : Led::kStill);
        striker.at = At::kLed;
    }
};

// An enemy that runs back and forth, strikes a Viking he touches who is about level with him, and shoots at
// one further ahead. Spikes under him kill him.
class Clown : public Striker {
  public:
    Clown() { enemy.own_hurt_animation = anim::kClownIsHurt; }

  protected:
    const Ways& ways() const override {
        static constexpr Ways kWays{.appears = anim::kClownAppears,
                                    .walks = anim::kClownRuns,
                                    .strikes = anim::kClownStrikes,
                                    .falls = anim::kClownFalls,
                                    .minds_colleagues = false};
        return kWays;
    }
    std::int16_t pace() const override { return px(5); }
    bool dies(World& world) override { return dies_on_spikes(world); }
    void go_on(World& world, bool /*turned*/) override {
        if (countdown == 0 && viking_ahead(world, 16)) {
            return aim(world);
        }
        walking(world);
    }
    // He shouts as he strikes.
    void shout(World& world) override {
        const std::uint16_t dice = world.random();
        world.sound(*this, dice < 21850 ? effect::kClownStrikes1
                                        : (dice < 43700 ? effect::kClownStrikes2 : effect::kClownStrikes3));
    }
    void when_striking(World& world) override {
        if (saw.viking != kNobody) {
            target = saw.viking;
            striker.still_touching = true;
        }
        if (dies_on_spikes(world)) {
            return;
        }
        World::Offset to;
        if (striker.still_touching && level_with(world, to)) {
            if (!on_ground(world)) {
                return fall(world);
            }
            if (to.ahead < 0) {
                turn_round(world);
            }
            if (animation_over()) {
                hit(world);
            }
        } else if (sprite.packed_frame == kStrikeOver) {
            return set_off(world);
        }
        if (told_all(world)) {
            return;
        }
        striker.still_touching = false;
        world.animate(*this);
    }
    void when_shooting(World& world) override {
        if (striker.at == At::kAiming) {
            if (dies_on_spikes(world) || (told_all(world))) {
                return;
            }
            if (animation_over()) {
                world.spawn(*this, wacky_kind::kFlameShot, x, y - 4);
                world.sound(*this, effect::kArrowLoosed);
                world.play(*this, anim::kClownHasShot);
                striker.at = At::kAfterShot;
            }
            return world.animate(*this);
        }
        if (dies_on_spikes(world)) {
            return;
        }
        if (animation_over()) {
            countdown = 15;
            return set_off(world);
        }
        if (told_all(world)) {
            return;
        }
        world.animate(*this);
    }
    void when_led(World& world) override {
        if (told_all(world)) {
            return;
        }
        if (s.led_bows && animation_over()) {
            return lead(world, anim::kClownStands, 0, false);
        }
        return led_on(world);
    }
    void recovered(World& world) override { aim(world); }

  private:
    static constexpr std::uint16_t kStrikeOver = 21;

    void aim(World& world) {
        world.play(*this, anim::kClownAims);
        speed_x = 0;
        world.animate(*this);
        striker.at = At::kAiming;
    }

    void led_to_attack(World& world) override {
        lead(world, anim::kClownBows, 0, false);
        s.led_bows = true;
    }
    void led_to_stand(World& world) override { lead(world, anim::kClownStands, 0, false); }
    void led_to_walk(World& world) override { lead(world, anim::kClownRuns, px(3), true); }

    void lead(World& world, Animation animation, std::int16_t speed, bool moving) {
        speed_x = speed;
        follow(world, animation, moving ? Led::kMoving : Led::kAnimated, animation != anim::kClownBows);
        s.led_bows = false;
        striker.at = At::kLed;
    }

    struct Saved {
        bool led_bows = false;
    } s;
    LVR_SAVES(Striker)
};

}  // namespace

std::span<const KindOf> walkers() {
    static constexpr KindOf kList[] = {
        {Home::kFactory, factory_kind::kWalker, make<WalkingRobot>},
        {Home::kPrehistoric, prehistoric_kind::kBrawler, make<Brawler>},
        {Home::kPrehistoric, prehistoric_kind::kFastBrawler, make<Brawler>},
        {Home::kEgypt, egypt_kind::kMummy, make<Mummy>},
        {Home::kWacky, wacky_kind::kClown, make<Clown>},
    };
    return kList;
}

}  // namespace lvr
