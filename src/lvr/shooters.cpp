// The enemies that shoot at a Viking ahead of them: the ones that walk, and the ones that fly.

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

// A gunner walks back and forth inside the view, turns at walls and ledges, and shoots at a Viking he faces who
// is level with him. One kind shoots from any distance and hurts a Viking he touches; the other only shoots from
// close by, and his touch does nothing. Olaf's shield, or a Viking in his way, stops him.
class Gunner : public Enemy {
  public:
  protected:
    Looks looks() const override {
        switch (s.at) {
            case At::kStart:
                return {};
            case At::kWalking:
                return {stopped_by(walls()), touching_a_viking(), touching_an_enemy()};
            case At::kFalling:
                return {lands_on(ground()), touching_a_viking()};
            default:
                return {touching_a_viking()};
        }
    }
    void turn(World& world) override {
        switch (s.at) {
            case At::kStart:
                appear(world, anim::kGunnerAppears);
                if (is_falling()) {
                    return fall(world);
                }
                return set_off(world);
            case At::kWalking:
                return when_walking(world);
            case At::kHeldUp:
                return when_held_up(world);
            case At::kAttacking:
                return when_attacking(world);
            case At::kFalling:
                return when_falling(world);
            case At::kLed:
                if (told_all(world)) {
                    return;
                }
                return led_on(world);
            case At::kLedShooting:
                return when_led_shooting(world);
        }
    }
    void when_walking(World& world) {
        if (saw.wall) {
            turn_round(world);
        }
        touched(world);
        turn_from_colleague(world);
        if (told_all(world)) {
            return;
        }
        stay_in_view(world);
        if (!can_walk_on(world, *this)) {
            if (!on_ground(world)) {
                return fall(world);
            }
            turn_round(world);
        }
        if (countdown == 0 && viking_ahead(world, kLevelWith, kind == kind::kCloseGunner ? kCloseBy : kAnyDistance)) {
            return attack(world);
        }
        return walk(world);
    }
    void when_held_up(World& world) {
        touched(world);
        if (told_all(world)) {
            return;
        }
        if (!on_ground(world)) {
            return fall(world);
        }
        if (countdown != 0) {
            return held_up(world);
        }
        return attack(world);
    }
    void when_attacking(World& world) {
        touched(world);
        if (!animation_over()) {
            return attacking(world);
        }
        world.spawn(*this, kind::kBullet, x + (facing_left() ? -10 : 10), y - 6);
        world.sound(*this, effect::kShot4D);
        return set_off(world);
    }
    void when_falling(World& world) {
        if (saw.landed) {
            stop_falling();
            return set_off(world);
        }
        touched(world);
        if (told_all(world)) {
            return;
        }
        return falling(world);
    }
    void when_led_shooting(World& world) {
        if (told_all(world)) {
            return;
        }
        if (animation_over()) {
            world.spawn(*this, kind::kBullet, x + (facing_left() ? -10 : 10), y - 6);
            world.sound(*this, effect::kShot4D);
            return lead(world, anim::kCloseGunnerWalks, Led::kStill);
        }
        world.animate_on_ground(*this);
    }
    void recovered(World& world) override { attack(world); }

  private:
    enum class At : std::uint8_t { kStart, kWalking, kHeldUp, kAttacking, kFalling, kLed, kLedShooting };
    static constexpr std::uint16_t kWalkTicks = 15;  // before he looks for a Viking again
    static constexpr std::uint16_t kHeldUpTicks = 10;
    static constexpr int kLevelWith = 16;
    static constexpr int kCloseBy = 24;

    void set_off(World& world) {
        world.play(*this, kind == kind::kCloseGunner ? anim::kCloseGunnerWalks : anim::kGunnerWalks);
        speed_x = 0;
        countdown = kWalkTicks;
        walk(world);
    }

    void walk(World& world) {
        if (in_his_way(world)) {
            world.play(*this, anim::kGunnerWaits);
            countdown = kHeldUpTicks;
            return held_up(world);
        }
        world.animate_on_ground(*this);
        s.at = At::kWalking;
    }

    void held_up(World& world) {
        if (!in_his_way(world)) {
            return set_off(world);
        }
        world.animate_on_ground(*this);
        s.at = At::kHeldUp;
    }

    void attack(World& world) {
        speed_x = 0;
        world.play(*this, anim::kGunnerShoots);
        attacking(world);
    }

    void attacking(World& world) {
        s.at = At::kAttacking;
        if (told_all(world)) {
            return;
        }
        world.animate(*this);
    }

    void fall(World& world) {
        speed_x = 0;
        world.play(*this, anim::kGunnerFalls);
        start_falling();
        falling(world);
    }

    void falling(World& world) {
        world.animate(*this);
        s.at = At::kFalling;
    }

    // What he is told besides blows, by a scene's director: to shoot where he stands, to stand, to walk on, to
    // turn and walk, to go. (His walk is his animation's: no speed is set.)
    void led_to_attack(World& world) override {
        speed_x = 0;
        lead(world, anim::kGunnerShoots, Led::kMoving);
        s.at = At::kLedShooting;
    }
    void led_to_stand(World& world) override {
        speed_x = 0;
        lead(world, anim::kCloseGunnerWalks, Led::kStill);
    }
    void led_to_walk(World& world) override { lead(world, anim::kCloseGunnerWalks, Led::kMoving); }

    void lead(World& world, Animation animation, Led how) {
        follow(world, animation, how);
        s.at = At::kLed;
    }

    // A Viking he touches is hurt (not by the kind that shoots from close by): a spark where they meet.
    void touched(World& world) {
        if (saw.viking == kNobody) {
            return;
        }
        target = saw.viking;
        if (kind == kind::kCloseGunner) {
            return;
        }
        knock(world, saw.viking);
    }

    struct Saved {
        At at = At::kStart;
    } s;
    LVR_SAVES(Enemy)
};

// The spaceship's trooper: he walks, and shoots at a Viking ahead of him about level (one kind only from near
// by). The other kind also cloaks: every so often, and after a blow, he vanishes, walks on unseen and untouchable
// for a while, and comes back shooting. A Viking or a block in his way holds him up; then he shoots too.
class Trooper : public Enemy {
  public:
    Looks looks() const override {
        switch (s.at) {
            case At::kWalking:
                return {stopped_by(walls()), touching_an_enemy()};
            case At::kUnseen:
                return {stopped_by(walls())};
            case At::kFalling:
                return {stopped_by(walls()), lands_on(ground())};
            default:
                return {};
        }
    }

  protected:
    void turn(World& world) override {
        switch (s.at) {
            case At::kStart:
                return at_start(world);
            case At::kWalking:
                return when_walking(world);
            case At::kHeldUp:
                return when_held_up(world);
            case At::kShooting:
                return when_shooting(world);
            case At::kFalling:
                return when_falling(world);
            case At::kVanishing:
                return when_vanishing(world);
            case At::kUnseen:
                return when_unseen(world);
            case At::kReappearing:
                world.show_pieces(*this);
                world.animate(*this);
                s.at = At::kAppearing;
                return;
            case At::kAppearing:
                return when_appearing(world);
        }
    }
    void at_start(World& world) {
        take_kept_health();
        s.near_only = kind == kind::kNearTrooper;
        s.pace = s.near_only ? px(3) : px(4);
        world.play(*this, anim::kTrooperAppears);
        world.animate(*this);
        acts_as = tile::kEnemy;
        count_down();
        clear_flag(entity_flag::kFalls);
        if (world.scene == scene::kLastLevel) {  // in the last level he starts unseen
            world.hide_pieces(*this);
            hit_mask = 0;
            return reappear(world);
        }
        return set_off(world);
    }
    void when_walking(World& world) {
        if (saw.wall) {
            turn_round(world);
        }
        turn_from_colleague(world);
        if (told(world)) {
            return;
        }
        stay_in_view(world);
        if (!can_walk_on(world, *this)) {
            if (!on_ground(world)) {
                return fall(world);
            }
            turn_round(world);
        }
        if (cloak_due(world)) {
            return;
        }
        if (countdown == 0 && viking_ahead(world, 16, s.near_only ? 128 : kAnyDistance)) {
            return shoot(world);
        }
        return walk(world);
    }
    void when_held_up(World& world) {
        if (told(world)) {
            return;
        }
        if (!on_ground(world)) {
            return fall(world);
        }
        if (cloak_due(world)) {
            return;
        }
        if (countdown == 0) {
            return shoot(world);
        }
        return held_up(world);
    }
    void when_shooting(World& world) {
        if (animation_over()) {
            return set_off(world);
        }
        if (cloak_due(world)) {
            return;
        }
        if (sprite.packed_frame == kFiresAt && !s.fired) {
            s.fired = true;
            world.spawn(*this, kind::kBullet, x + (facing_left() ? -6 : 6), y + 4);
            world.sound(*this, effect::kShot30);
        }
        return shooting(world);
    }
    void when_falling(World& world) {
        if (landed_from_fall()) {
            return set_off(world);
        }
        if (told(world)) {
            return;
        }
        world.animate(*this);
    }
    void when_vanishing(World& world) {
        if (!animation_over()) {
            world.animate(*this);
            return;
        }
        world.hide_pieces(*this);
        speed_x = px(4);
        world.animate_on_ground(*this);
        s.at = At::kUnseen;
    }
    void when_unseen(World& world) {
        if (saw.wall) {
            turn_round(world);
        }
        stay_in_view(world);
        if (!can_walk_on(world, *this)) {
            turn_round(world);
        }
        if (countdown != 0) {
            world.animate_on_ground(*this);
            return;
        }
        return reappear(world);
    }
    void when_appearing(World& world) {
        if (!animation_over()) {
            world.animate(*this);
            return;
        }
        face_viking_behind(world);
        hit_mask = kHitMask;
        s.cloak_in = kCloakTicks;
        return shoot(world);
    }
    // Over a blow: he cloaks at once, if he is the kind that does.
    void recovered(World& world) override {
        if (!cloak(world)) {
            set_off(world);
        }
    }

  private:
    enum class At : std::uint8_t {
        kStart,
        kWalking,
        kHeldUp,
        kShooting,
        kFalling,
        kVanishing,
        kUnseen,
        kReappearing,
        kAppearing
    };
    static constexpr std::uint16_t kFiresAt = 8;
    static constexpr std::uint16_t kHitMask =
        bits(hit::kHurtByFire, hit::kBombable, hit::kHurtBySword, hit::kEnemy, hit::kHurtByArrow);
    static constexpr std::uint16_t kCloakTicks = 20;

    void set_off(World& world) {
        world.play(*this, anim::kTrooperWalks);
        speed_x = s.pace;
        countdown = 15;
        if (s.cloak_in == 0) {
            s.cloak_in = kCloakTicks;
        }
        walk(world);
    }
    void walk(World& world) {
        if (in_his_way(world)) {
            world.play(*this, anim::kTrooperWaits);
            speed_x = 0;
            countdown = 10;
            return held_up(world);
        }
        world.animate_on_ground(*this);
        s.at = At::kWalking;
    }
    void held_up(World& world) {
        if (!in_his_way(world)) {
            return set_off(world);
        }
        world.animate(*this);
        s.at = At::kHeldUp;
    }
    void shoot(World& world) {
        world.play(*this, anim::kTrooperShoots);
        speed_x = 0;
        s.fired = false;
        shooting(world);
    }
    void shooting(World& world) {
        s.at = At::kShooting;
        if (told(world)) {
            return;
        }
        world.animate(*this);
    }
    void fall(World& world) {
        start_falling();
        world.animate(*this);
        s.at = At::kFalling;
    }
    // The count to his next cloaking, a tick on; true if he cloaked.
    bool cloak_due(World& world) {
        if (s.cloak_in != 0) {
            --s.cloak_in;
        }
        return s.cloak_in == 0 && cloak(world);
    }
    // He vanishes: only the kind that shoots from afar, and not in the last level.
    bool cloak(World& world) {
        if (s.near_only || world.scene == scene::kLastLevel) {
            return false;
        }
        world.play(*this, anim::kTrooperVanishes);
        speed_x = 0;
        hit_mask = 0;
        countdown = 25;
        world.animate(*this);
        s.at = At::kVanishing;
        return true;
    }
    void reappear(World& world) {
        world.play(*this, anim::kTrooperComesBack);
        speed_x = 0;
        world.animate(*this);
        s.at = At::kReappearing;
    }

    struct Saved {
        At at = At::kStart;
        bool near_only = false;
        std::int16_t pace = 0;
        std::uint16_t cloak_in = 0;
        bool fired = false;
    } s;
    LVR_SAVES(Enemy)
};

// What the walking shooters share (the factory's shooting robot, the prehistoric spitter, the wacky world's
// thrower): they walk back and forth, turn at walls, ledges and each other, and shoot at a Viking ahead who is
// level with them; Olaf's shield, or a Viking in their way, holds them up, and then they shoot too. A kind says how
// it looks and walks (ways()), what its shooting is (when_shooting) and what is its own.
class WalkingShooter : public Enemy {
  public:
    Looks looks() const override {
        switch (shooter.at) {
            case At::kWalking:
                return {stopped_by(walls()), touching_an_enemy()};
            case At::kFalling:
                return {stopped_by(walls()), lands_on(ground())};
            default:
                return {};
        }
    }

  protected:
    enum class At : std::uint8_t { kStart, kWalking, kHeldUp, kShooting, kFalling, kHurt, kLed, kLedShooting };
    struct Ways {
        Animation appears, walks, shoots;
        Animation falls{};             // place 0: he falls as he walks
        std::int16_t pace = 0;         // across, a tick
        std::uint16_t walk_ticks = 0;  // before he looks for a Viking again as he sets off; 0: at once
        bool kept_on_ground = true;    // walking and held up, he is put on the ground under him
    };
    static constexpr std::uint16_t kHeldUpTicks = 4;
    static constexpr int kLevelWith = 16;

    virtual const Ways& ways() const = 0;
    // A turn of shooting, by a director's order (At::kLedShooting) or his own.
    virtual void when_shooting(World& world) = 0;
    virtual void when_hurt(World& /*world*/) {}
    // What ends his turn before anything he is told: the thrower's spikes.
    virtual bool dies(World& /*world*/) { return false; }
    // The ground ahead of him to walk on, and under him.
    virtual bool way_on(const World& world) const { return can_walk_on(world, *this); }
    virtual bool grounded(const World& world) const { return on_ground(world); }

    void turn(World& world) final {
        switch (shooter.at) {
            case At::kStart:
                appear(world, ways().appears);
                if (is_falling()) {
                    return fall(world);
                }
                return set_off(world);
            case At::kWalking:
                return when_walking(world);
            case At::kHeldUp:
                return when_held_up(world);
            case At::kShooting:
            case At::kLedShooting:
                return when_shooting(world);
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
            turn_round(world);
        }
        turn_from_colleague(world);
        if (dies(world) || told_all(world)) {
            return;
        }
        stay_in_view(world);
        if (!way_on(world)) {
            if (!grounded(world)) {
                return fall(world);
            }
            turn_round(world);
        }
        if (countdown == 0 && viking_ahead(world, kLevelWith)) {
            return shoot(world);
        }
        return walk(world);
    }
    void when_held_up(World& world) {
        if (dies(world) || told_all(world)) {
            return;
        }
        if (!grounded(world)) {
            return fall(world);
        }
        if (countdown != 0) {
            return held_up(world);
        }
        return shoot(world);
    }
    virtual void when_falling(World& world) {
        if (landed_from_fall()) {
            return set_off(world);
        }
        if (told_all(world)) {
            return;
        }
        world.animate(*this);
    }

    void set_off(World& world) {
        world.play(*this, ways().walks);
        speed_x = ways().pace;
        if (ways().walk_ticks != 0) {
            countdown = ways().walk_ticks;
        }
        walk(world);
    }
    void walk(World& world) {
        if (in_his_way(world)) {
            speed_x = 0;
            countdown = kHeldUpTicks;
            return held_up(world);
        }
        step(world);
        shooter.at = At::kWalking;
    }
    void held_up(World& world) {
        if (!in_his_way(world)) {
            return set_off(world);
        }
        step(world);
        shooter.at = At::kHeldUp;
    }
    void step(World& world) {
        if (ways().kept_on_ground) {
            return world.animate_on_ground(*this);
        }
        world.animate(*this);
    }
    // He stops and starts to shoot.
    void shoot(World& world) {
        world.play(*this, ways().shoots);
        speed_x = 0;
        shooter.fired = false;
        shooter.at = At::kShooting;
        if (told_all(world)) {
            return;
        }
        world.animate(*this);
    }
    // True once, at `frame` of his shooting: he fires now.
    bool fires_at(std::uint16_t frame) {
        if (sprite.packed_frame != frame || shooter.fired) {
            return false;
        }
        shooter.fired = true;
        return true;
    }
    void fall(World& world) {
        if (ways().falls.place != 0) {
            world.play(*this, ways().falls);
        }
        start_falling();
        world.animate(*this);
        shooter.at = At::kFalling;
    }

    // Led by a scene's director: to shoot where he stands; to stand or to walk on, each kind in its own way (lead).
    void led_to_attack(World& world) override {
        message = 0;
        world.play(*this, ways().shoots);
        speed_x = 0;
        shooter.fired = false;
        world.animate_on_ground(*this);
        shooter.at = At::kLedShooting;
    }
    void lead(World& world, std::int16_t speed, Led how) {
        speed_x = speed;
        follow(world, ways().walks, how);
        shooter.at = At::kLed;
    }

    struct Saved {
        At at = At::kStart;
        bool fired = false;  // this shooting's shot is out
    } shooter;
    LVR_SAVES_AS(Enemy, shooter)
};

// A robot that walks back and forth and shoots at a Viking ahead who is level with it. A sword does nothing to it.
class ShootingRobot : public WalkingShooter {
  protected:
    const Ways& ways() const override {
        static constexpr Ways kWays{.appears = anim::kShooterAppears,
                                    .walks = anim::kShooterWalks,
                                    .shoots = anim::kShooterShoots,
                                    .pace = px(3)};
        return kWays;
    }
    void when_shooting(World& world) override {
        if (animation_over()) {
            if (shooter.at == At::kLedShooting) {
                return lead(world, 0, Led::kAnimated);
            }
            countdown = 30;
            return set_off(world);
        }
        if (fires_at(kShotFrame)) {
            world.spawn(*this, factory_kind::kShot, x + (facing_left() ? -12 : 12), y - 8);
            world.sound(*this, effect::kShot33);
        }
        if (told_all(world)) {
            return;
        }
        if (shooter.at == At::kLedShooting) {
            set_flag(entity_flag::kPutOnGround);
        }
        world.animate(*this);
    }
    void recovered(World& world) override { shoot(world); }

  private:
    static constexpr std::uint16_t kShotFrame = 6;

    // A blow, in his own way; whatever else he is told he forgets.
    bool struck(World& world) override {
        switch (message) {
            case message::kArrowBlow:
            case message::kHeadButt:
            case message::kBlast:
                return told(world);
            default:
                message = 0;
                return false;
        }
    }
    void led_to_stand(World& world) override { lead(world, 0, Led::kAnimated); }
    void led_to_walk(World& world) override { lead(world, px(3), Led::kMoving); }
};

// An enemy that walks slowly back and forth and spits at a Viking ahead who is level with him. A blow throws him
// in his own way.
class Spitter : public WalkingShooter {
  public:
    static const TileTypes& stops() {
        static const TileTypes types = tile_types({tile::kGround, tile::kGround02, tile::kGround20}) | slopes();
        return types;
    }
    Looks looks() const override {
        switch (shooter.at) {
            case At::kWalking:
                return {stopped_by(stops()), touching_an_enemy()};
            case At::kFalling:
            case At::kHurt:
                return {stopped_by(stops()), lands_on(ground())};
            default:
                return {};
        }
    }

  protected:
    const Ways& ways() const override {
        static constexpr Ways kWays{.appears = anim::kSpitterAppears,
                                    .walks = anim::kSpitterWalks,
                                    .shoots = anim::kSpitterSpits,
                                    .pace = px(1),
                                    .kept_on_ground = false};
        return kWays;
    }
    bool way_on(const World& world) const override { return find_ahead_below(world, *this, floor()).has_value(); }
    bool grounded(const World& world) const override {
        return find_beside(world, *this, Side::kBelow, floor()).has_value();
    }
    void when_shooting(World& world) override {
        if (animation_over()) {
            if (shooter.at == At::kLedShooting) {
                return lead(world, 0, Led::kStill);
            }
            countdown = kRestTicks;
            return set_off(world);
        }
        if (fires_at(kSpitFrame)) {
            world.spawn(*this, prehistoric_kind::kSpit, x + (facing_left() ? -12 : 12), y + 4);
            world.sound(*this, effect::kSpit);
        }
        return spitting(world);
    }
    void when_hurt(World& world) override {
        if (saw.wall) {
            speed_x = 0;
        }
        if (saw.landed) {
            stop_falling();
        }
        if (animation_over()) {
            if (s.turns_after) {
                turn_round(world);
                s.turns_after = false;
            }
            return set_off(world);
        }
        return being_hurt(world);
    }
    void recovered(World& /*world*/) override {}

  private:
    static constexpr std::uint16_t kSpitFrame = 7;
    static constexpr std::uint16_t kRestTicks = 15;

    static const TileTypes& floor() {
        static const TileTypes types = tile_types({tile::kGround, tile::kGround02, tile::kLadderTop, tile::kGround20});
        return types;
    }

    void spitting(World& world) {
        if (told_all(world)) {
            return;
        }
        world.animate(*this);
    }

    void being_hurt(World& world) {
        const Entity* olaf = world.at(slot::kOlaf);
        const bool olaf_faces_left = olaf != nullptr && olaf->facing_left();
        if (find_beside(world, *this, Side::kAhead, shield()) && facing_left() != olaf_faces_left &&
            speed_x == kThrownForward) {
            speed_x = 0;
        }
        if (find_beside(world, *this, Side::kBehind, shield()) && facing_left() == olaf_faces_left &&
            speed_x == kThrownBack) {
            speed_x = 0;
        }
        world.animate(*this);
        shooter.at = At::kHurt;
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
                const bool from_behind = from_the_right == facing_left();
                if (from_behind) {
                    s.turns_after = true;
                }
                speed_x = from_behind ? kThrownForward : kThrownBack;
                world.play(*this, anim::kSpitterIsHurt);
                being_hurt(world);
                return true;
            }
            default:
                message = 0;
                return false;
        }
    }
    void led_to_attack(World& world) override {
        message = 0;
        world.play(*this, anim::kSpitterSpits);
        speed_x = 0;
        shooter.fired = false;
        shooter.at = At::kLedShooting;
        spitting(world);
    }
    void led_to_stand(World& world) override { lead(world, 0, Led::kStill); }
    void led_to_walk(World& world) override { lead(world, px(2), Led::kMoving); }

    struct Saved {
        bool turns_after = false;
    } s;
    LVR_SAVES(WalkingShooter)
};

// An enemy that walks back and forth and throws something at a Viking ahead who is level with him. Spikes under
// him kill him.
class Thrower : public WalkingShooter {
  protected:
    const Ways& ways() const override {
        static constexpr Ways kWays{.appears = anim::kThrowerAppears,
                                    .walks = anim::kThrowerWalks,
                                    .shoots = anim::kThrowerThrows,
                                    .falls = anim::kThrowerFalls,
                                    .pace = px(4),
                                    .walk_ticks = 15};
        return kWays;
    }
    bool dies(World& world) override { return dies_on_spikes(world); }
    void when_shooting(World& world) override {
        if (shooter.at == At::kLedShooting) {
            if (told_all(world)) {
                return;
            }
        } else if (dies_on_spikes(world)) {
            return;
        }
        if (animation_over()) {
            if (shooter.at == At::kLedShooting) {
                return lead(world, 0, Led::kStill);
            }
            return set_off(world);
        }
        if (fires_at(kThrowFrame)) {
            world.spawn(*this, wacky_kind::kThrown, x + (facing_left() ? -10 : 10), y - 6);
        }
        if (shooter.at == At::kLedShooting) {
            set_flag(entity_flag::kPutOnGround);
        } else if (told_all(world)) {
            return;
        }
        world.animate(*this);
    }
    void when_falling(World& world) override {
        if (saw.wall) {
            turn_round(world);
        }
        if (saw.landed) {
            stop_falling();
            return set_off(world);
        }
        if (dies_on_spikes(world) || (told_all(world))) {
            return;
        }
        world.animate(*this);
    }
    void recovered(World& world) override { shoot(world); }

  private:
    static constexpr std::uint16_t kThrowFrame = 10;

    void led_to_stand(World& world) override { lead(world, 0, Led::kStill); }
    void led_to_walk(World& world) override { lead(world, px(3), Led::kMoving); }
};

// A robot that flies back and forth, bobbing up and down, and drops a bomb every eight ticks.
class FlyingRobot : public Enemy {
  public:
    // Flying, it bounces off walls, ceilings and floors.
    Looks looks() const override {
        return s.at == At::kFlying ? Looks{stopped_by(walls()), stopped_above_or_below(walls()), lands_on(ground())}
                                   : Looks{};
    }

  protected:
    void turn(World& world) override {
        if (s.at == At::kStart) {
            appear(world, anim::kFlyerAppears);
            countdown = kBobTicks;
            return set_off(world);
        }
        if (saw.wall) {
            turn_round(world);
        }
        for (int i = 0; i < (saw.ceiling ? 1 : 0) + (saw.landed ? 1 : 0); ++i) {
            bob(world);
        }
        if (message != 0) {
            if (message == message::kSwordBlow || message == message::kArrowBlow || message == message::kHeadButt ||
                message == message::kBlast) {
                if (told(world)) {
                    return;
                }
            }
            message = 0;
        }
        if ((countdown & 7U) == 7U) {
            world.spawn(*this, factory_kind::kDroppedShot, x + (facing_left() ? 3 : -3), y + 18);
        }
        stay_in_view(world);
        if (world.at_edge_of_view(*this, false, speed_y >= 0, 0, 16)) {
            bob(world);
        }
        if (countdown == 0) {
            bob(world);
        }
        fly(world);
    }
    void recovered(World& world) override { set_off(world); }

  private:
    enum class At : std::uint8_t { kStart, kFlying };
    static constexpr std::uint16_t kBobTicks = 15;

    void set_off(World& world) {
        world.play(*this, anim::kFlyerFlies);
        speed_x = px(5);
        speed_y = px(-2);
        fly(world);
    }
    void fly(World& world) {
        if (find_beside(world, *this, Side::kAhead, shield())) {
            turn_round(world);
        }
        world.animate(*this);
        s.at = At::kFlying;
    }
    void bob(World& /*world*/) {
        countdown = kBobTicks;
        speed_y = speed_y == px(2) ? px(-2) : px(2);
    }

    struct Saved {
        At at = At::kStart;
    } s;
    LVR_SAVES(Enemy)
};

// A drone that flies back and forth, down to the floor (or the view's bottom) and up again for 20 ticks at a
// time, and shoots at a Viking ahead of it within two cells of its height, every 16 ticks. A block in its way or
// a wall turns it round.
class Drone : public Enemy {
  public:
    // Flying, it bounces off walls, ceilings and floors.
    Looks looks() const override {
        return s.at == At::kFlying ? Looks{stopped_by(walls()), stopped_above_or_below(walls()), lands_on(ground())}
                                   : Looks{};
    }

  protected:
    void turn(World& world) override {
        if (s.at == At::kStart) {
            appear(world, anim::kDroneAppears);
            countdown = kUpTicks;
            set_off(world);
            return fly(world);
        }
        if (saw.wall) {
            turn_round(world);
        }
        for (int i = 0; i < (saw.ceiling ? 1 : 0) + (saw.landed ? 1 : 0); ++i) {
            bob();
        }
        if (told(world)) {
            return;
        }
        if ((countdown & 0x0fU) == 0x0aU) {
            const World::Offset to = world.offset_to(*this, world.nearest_viking(*this));
            if (to.ahead >= 0 && to.below < 32 && to.below >= -32) {
                shoot(world);
            }
        }
        carry_on(world);
    }
    // Over a blow it flies on, and shoots at once.
    void recovered(World& world) override {
        set_off(world);
        shoot(world);
        carry_on(world);
    }

  private:
    enum class At : std::uint8_t { kStart, kFlying };
    static constexpr std::uint16_t kUpTicks = 20;
    static constexpr std::int16_t kBob = px(2);

    void set_off(World& world) {
        world.play(*this, anim::kDroneFlies);
        speed_x = px(4);
        speed_y = kBob;
    }
    void shoot(World& world) {
        world.spawn(*this, kind::kDroneShot, x, y);
        world.sound(*this, effect::kShot);
    }
    void bob() {
        countdown = kUpTicks;
        speed_y = static_cast<std::int16_t>(speed_y == kBob ? -kBob : kBob);
    }
    void carry_on(World& world) {
        stay_in_view(world);
        // At the view's bottom (going down) or 16 pixels over its top (going up) it turns too.
        if (world.at_edge_of_view(*this, false, speed_y >= 0, 0, 16)) {
            bob();
        }
        if (speed_y != kBob && countdown == 0) {  // it has gone up long enough
            bob();
        }
        fly(world);
    }
    void fly(World& world) {
        if (find_beside(world, *this, Side::kAhead, shield())) {
            turn_round(world);
        }
        world.animate(*this);
        s.at = At::kFlying;
    }

    struct Saved {
        At at = At::kStart;
    } s;
    LVR_SAVES(Enemy)
};

}  // namespace

std::span<const KindOf> shooters() {
    static constexpr KindOf kList[] = {
        {Home::kAnywhere, kind::kCloseGunner, make<Gunner>},
        {Home::kAnywhere, kind::kGunner, make<Gunner>},
        {Home::kAnywhere, kind::kNearTrooper, make<Trooper>},
        {Home::kAnywhere, kind::kTrooper, make<Trooper>},
        {Home::kFactory, factory_kind::kShooter, make<ShootingRobot>},
        {Home::kPrehistoric, prehistoric_kind::kSpitter, make<Spitter>},
        {Home::kWacky, wacky_kind::kThrower, make<Thrower>},
        {Home::kFactory, factory_kind::kFlyer, make<FlyingRobot>},
        {Home::kAnywhere, kind::kDrone, make<Drone>},
    };
    return kList;
}

}  // namespace lvr
