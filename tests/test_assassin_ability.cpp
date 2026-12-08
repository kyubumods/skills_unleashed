// Rogue, Assassin: Shadow Strike, the script and lib/shadow. Decided here: the
// definitions (the ability, and the three clone clips' abilities on no bar), a whole cast in a fake World (the player held still,
// the aura, the target on the aim and its cap, the clones' clip from the weapon in hand, their puffs, specks, afterimages and
// shadows, the particles' life, the strikes through lib/combat, once per clone and enemy, with no stun, nothing
// applied on a joined client, the smoke and the sound as each clone passes the target, the end), and lib/shadow's draws at both
// draw sites with stand-ins for the game's calls (the matrix moved and turned, the colour, the opacity, each shadow's own mode and
// time, the draw record written back, and in render's later pass the stealthed player's opacity set back). Not decided without the
// game: what the game draws, the particles, the sound, the look.
#include "doctest.h"

#include "fake_world.hpp"
#include "lua_harness.hpp"

using su_test::kFakeWorld;
using su_test::Vm;

namespace {

const char* kCast = R"LUA(
-- the loader's ability numbers, given in the order of definition
nums, next_num = {}, 120
local real_define = kyubu.ability.define
kyubu.ability.define = function(id, d) next_num = next_num + 1; nums[id] = next_num; return real_define(id, d) end
kyubu.ability.number = function(id) return nums[id] end
kyubu.symbols["draw_creature"] = 0x1000                 -- lib/shadow installs (its draw is never called here)
main = require("skills_unleashed.main")
kyubu.fire("lifecycle.register")
def = kyubu.defs["skills_unleashed:assassin"]
assassin = require("skills_unleashed.abilities.assassin")
fx = require("skills_unleashed.lib.fx")
shadow = require("skills_unleashed.lib.shadow")
T = require("skills_unleashed.lib.tuning").get("assassin")
logic = require("skills_unleashed.logic.assassin")
local O = combat.offsets

-- the game's side, recorded
hits, sounds, bursts, ghosts, shows, hides, held = {}, {}, {}, {}, {}, {}, 0
combat.hit = function(aid, target, damage, stun)
  hits[#hits + 1] = { target = combat.id(target), damage = damage, stun = stun, attacker = aid }
end
combat.can_hit = function(w) return not combat.is_joined(w) end
combat.damage_stat = function() return 10 end
math.random = function() return 0.5 end                      -- the middle of the damage roll
combat.max_hp = function(c) return combat.hp(c) + 100 end    -- every enemy misses 100 health
flashed = {}
combat.flash = function(c) flashed[#flashed + 1] = c end
combat.play_sound = function(id, x, y, z, v) sounds[#sounds + 1] = { id = id, x = x, y = y, z = z, v = v } end
combat.stand_still = function() held = held + 1 end
fx.burst = function(d, pos) bursts[#bursts + 1] = { d = d, pos = pos } end
fx.scatter = function(d, centre, count, radius, height, out)
  bursts[#bursts + 1] = { d = d, pos = centre, count = count, radius = radius, height = height, out = out }
  return count
end
local gid = 0
fx.ghost = function(d) gid = gid + 1; ghosts[gid] = { d = d, alive = true }; return gid end
fx.ghost_set = function(id, pos, rot, alpha) local g = ghosts[id]; if not g or not g.alive then return false end; g.alpha = alpha; g.rot = rot; return true end
fx.ghost_cancel = function(id) if ghosts[id] then ghosts[id].alive = false end; return true end
local real_show, real_hide = shadow.show, shadow.hide
shadow.show = function(k, pos, yaw, o, mode, ms)
  shows[#shows + 1] = { k = k, pos = pos, yaw = yaw, o = o, mode = mode, ms = ms }
  real_show(k, pos, yaw, o, mode, ms)
end
shadow.hide = function(k) hides[#hides + 1] = k; real_hide(k) end
function live_ghosts() local n = 0; for _, g in pairs(ghosts) do if g.alive then n = n + 1 end end; return n end

-- the player at (0, 0), middle 10.9 (feet 10), 1.8 tall, 0.8 wide, facing north (yaw 0), aiming 10 blocks ahead on the ground; a
-- record with room for the equipment and the stealth (+0x1190)
local small = creature(1, 0, 0, 10.9, false, 100)
local pb = ffi.new("uint8_t[?]", 0x1500); keep[#keep + 1] = pb
player = tonumber(ffi.cast("uint32_t", ffi.cast("void*", pb)))
kyubu.game.grown(player, 0x1500)
ffi.copy(ffi.cast("void*", player), ffi.cast("void*", small), 0x200)
function hold(sub_type)                               -- a weapon of that sub_type in the main hand (nil: none)
  ffi.cast("uint8_t*", player + O.main_hand)[0] = sub_type and 3 or 0
  ffi.cast("uint8_t*", player + O.main_hand + 1)[0] = sub_type or 0
end
ffi.cast("float*", player + 0x80)[0] = 0.8
ffi.cast("float*", player + 0x84)[0] = 0.8
ffi.cast("float*", player + 0x80 + 8)[0] = 1.8
function aim_at(x, y, z)
  ffi.cast("float*", player + O.ray_hit)[0] = x - 0
  ffi.cast("float*", player + O.ray_hit + 4)[0] = y - 0
  ffi.cast("float*", player + O.ray_hit + 8)[0] = z - 10.9
end
aim_at(0, 10, 10)
function enemy_at(id, x, y, z)
  local a = creature(id, x, y, z, true, 50)
  ffi.cast("float*", a + 0x80)[0] = 1.0
  ffi.cast("float*", a + 0x84)[0] = 1.0
  ffi.cast("float*", a + 0x88)[0] = 1.0
  return a
end
at_target = enemy_at(20, 0, 10, 10.5)          -- where the clones cross
on_arm = enemy_at(21, -2.5, 7.5, 10.5)         -- on the south-west arm: the first clone sets off there, the third ends there
aside = enemy_at(22, 6, 10, 10.5)              -- out of every clone's way
function make_world(list, joined)
  local all = { player }
  for _, c in ipairs(list) do all[#all + 1] = c end
  table.sort(all, function(p, q) return combat.id(p) < combat.id(q) end)
  local w = world_of(all, player, joined)
  ffi.cast("uint32_t*", w + O.player)[0] = player
  return w
end
w = make_world({ at_target, on_arm, aside }, false)
step = { world = w, frame = 0, player = player, dt = 20 }
ctx = { rank = 1, state = {}, elapsed_ms = 0, _m = {}, creature = player, number = 120 }
function ctx:marker() local m = self._m; self._m = {}; return m end
-- one World step at ability time `ms` with the markers given: on_step queues, the queue runs in the World step (sim.world_step), then the
-- every-step work
function at(ms, ...)
  ctx.elapsed_ms = ms
  ctx._m = { ... }
  def.on_step(ctx)
  world_event(step.world)
end
)LUA";

}  // namespace

TEST_CASE("assassin ability: the definitions: slot 4 of the rogue's assassin, and the three clone clips on no bar") {
    Vm vm;
    vm.run(kFakeWorld);
    vm.run(kCast);
    CHECK(vm.truthy("def ~= nil and def.claim.class == 'rogue' and def.claim.specialization == 'assassin'"));
    CHECK(vm.str("def.icon_file") == "assassin.png");
    CHECK(vm.str("def.anim") == "skills_unleashed:assassin");
    CHECK(vm.num("def.duration_ms") == 2000.0);
    CHECK(vm.num("def.mp_cost") == 0.5);
    for (const char* w : {"fists", "longsword", "daggers"}) {
        vm.run(std::string("cid = T.clone_clips.") + w + "; cd = kyubu.defs[cid]");
        CHECK(vm.str("cid") == std::string("skills_unleashed:assassin_clone_") + w);
        CHECK(vm.truthy("cd ~= nil and cd.claim == nil and cd.anim == cid"));
        CHECK(vm.num("cd.duration_ms") == vm.num("T.clone_clip_ms"));
    }
    CHECK(vm.truthy("kyubu.defs['skills_unleashed:assassin_clone'] == nil"));   // no clone pose shared by all weapons
}

TEST_CASE("assassin ability: a whole cast: four clones from the X strike who they touch, once each, with no stun") {
    Vm vm;
    vm.run(kFakeWorld);
    // the frame is a small block of memory: unused since the World steps are the loader's event
    vm.run(kCast);
    vm.run(R"LUA(
      frame_b = ffi.new("uint8_t[64]"); keep[#keep + 1] = frame_b
      step.frame = tonumber(ffi.cast("uint32_t", ffi.cast("void*", frame_b))) + 32
      ffi.cast("int32_t*", step.frame + 8)[0] = 20
      combat.install_hook()
      hold(5)                                              -- a longsword: the clones slash up
      def.on_start(ctx)
      at(20)
      at(100)
      held_early, aura = held, live_ghosts()
      at(500, "smoke", "clone")
      cast = assassin._state()
      target = { x = cast.target.x, y = cast.target.y, z = cast.target.z }
      first_puffs = #bursts
      ms = 500
      local marks = { [660] = { "clone" }, [800] = { "clone" }, [940] = { "clone" } }       -- the cast's clip still has hit markers: they make no sound now
      sword = nums[T.clone_clips.longsword]
      while ms < 2000 do
        ms = ms + 20
        at(ms, unpack(marks[ms] or {}))
      end
      def.on_end({ reason = "done" })
      for _ = 1, 100 do world_event(step.world) end   -- 2 s on
      by = {}
      for _, h in ipairs(hits) do by[h.target] = (by[h.target] or 0) + 1 end
    )LUA");
    CHECK(vm.num("held_early") == 2.0);                                  // stood still from the first step
    CHECK(vm.num("aura") == 2.0);                                        // the two copies of the ash at 100 ms
    CHECK(vm.num("target.x") == doctest::Approx(0.0).epsilon(1e-6));     // the aim, 10 blocks ahead
    CHECK(vm.num("target.y") == doctest::Approx(10.0));
    CHECK(vm.num("first_puffs") >= vm.num("#T.puff + #T.smoke"));         // the first clone's puff and the first smoke
    CHECK(vm.num("by[20]") == 4.0);                                      // every clone crosses the target
    CHECK(vm.num("by[21]") == 2.0);                                      // the first and the third run that diagonal
    CHECK(vm.truthy("by[22] == nil"));
    CHECK(vm.truthy("(function() for _, h in ipairs(hits) do if h.stun ~= 0 or math.abs(h.damage - 27.75) > 1e-4 or h.attacker ~= 1 then return false end end return true end)()"));
    CHECK(vm.num("#flashed") == vm.num("#hits"));                       // every struck creature blinks
    CHECK(vm.num("#sounds") == 5.0);                                     // the cast sound, then one longsword sound per clone that hit something
    CHECK(vm.num("sounds[1].id") == vm.num("T.cast_sound"));
    CHECK(vm.num("sounds[2].id") == vm.num("T.hit_sounds.longsword"));
    CHECK(vm.truthy("assassin._state() == nil"));                         // the last clone has faded: the cast is over
    CHECK(vm.num("shadow.count()") == 0.0);
    CHECK(vm.num("live_ghosts()") == 0.0);
    CHECK(vm.num("#hides") >= 4.0);
    // the shadows were shown on their way, opaque, then fading, in the longsword's clip at their ages, with afterimages
    CHECK(vm.truthy("(function() for _, s in ipairs(shows) do if s.o < 1 then return true end end return false end)()"));
    CHECK(vm.truthy("(function() for _, s in ipairs(shows) do if s.mode ~= sword then return false end end return true end)()"));
    CHECK(vm.truthy("(function() for _, s in ipairs(shows) do if s.ms < 0 or s.ms > T.clone_clip_ms then return false end end return true end)()"));
    CHECK(vm.truthy("(function() for _, s in ipairs(shows) do if s.k:find('_trail') then return true end end return false end)()"));
    CHECK(vm.truthy("(function() for _, s in ipairs(shows) do if s.k:find('_trail') and s.o > T.trail_alpha + 1e-6 then return false end end return true end)()"));
    // every particle has its own short life: the loader makes them with it
    CHECK(vm.truthy("(function() for _, b in ipairs(bursts) do if not (b.d.life_ms and b.d.scale_end) then return false end end return #bursts > 0 end)()"));
    // every particle is small; a puff where each clone sets off
    CHECK(vm.truthy("(function() for _, b in ipairs(bursts) do if b.d.scale > 0.25 then return false end end return true end)()"));
    CHECK(vm.num("(function() local n = 0 for _, b in ipairs(bursts) do if b.d.scale == T.particles.puff_dark.scale then n = n + 1 end end return n end)()") == 4.0);
}

TEST_CASE("assassin ability: no aim: the target is 30 blocks ahead; a joined client strikes nobody") {
    Vm vm;
    vm.run(kFakeWorld);
    vm.run(kCast);
    vm.run(R"LUA(
      aim_at(0, 0, 10.9)                                   -- all zero: the game holds no aim
      hold(nil)                                            -- bare hands: the clones punch
      w2 = make_world({ at_target }, true)
      step.world = w2
      frame_b = ffi.new("uint8_t[64]"); keep[#keep + 1] = frame_b
      step.frame = tonumber(ffi.cast("uint32_t", ffi.cast("void*", frame_b))) + 32
      ffi.cast("int32_t*", step.frame + 8)[0] = 20
      combat.install_hook()
      def.on_start(ctx)
      at(500, "smoke", "clone")
      cast = assassin._state()
      ty, tz, clip = cast.target.y, cast.target.z, cast.clip
      for ms = 520, 1200, 20 do at(ms) end
    )LUA");
    CHECK(vm.str("clip") == "fists");
    CHECK(vm.truthy("shows[1].mode == nums[T.clone_clips.fists]"));
    CHECK(vm.num("ty") == doctest::Approx(30.0));
    CHECK(vm.num("tz") == doctest::Approx(10.0));                        // on the ground of the feet
    CHECK(vm.num("#hits") == 0.0);
}

TEST_CASE("shadow: each shadow is a copy of the creature: where it stands, how it looks, and its pose") {
    Vm vm;
    vm.run(kFakeWorld);
    vm.run(R"LUA(
      shadow = require("skills_unleashed.lib.shadow")
      c, o = creature(1, 0, 0, 0, false, 100), creature(2, 0, 0, 0, false, 100)
      world_of({ c, o }, c, false)
      g = kyubu.game
      installed = shadow.install()
      shadow.set_player(c)
      shadow.set_pose(130, 500)
      shadow.set_color(0, 0, 0)
      shadow.show(1, { x = 102, y = 200, z = 50 }, 90, 1)
      shadow.show(2, { x = 100, y = 203, z = 51 }, 0, 0.5, 140, 77.4)
      a, b = g.copies[1], g.copies[2]
      shadow.show(1, { x = 103, y = 200, z = 50 }, 90, 1)            -- moved: the same copy
      moved, made = g.copies[1], g.next_copy
      shadow.show(3, { x = 100, y = 200, z = 50 }, 0, 1, nil, nil, o)
      other = g.copies[3]
      shadow.hide(2)
      hidden, left = g.copies[2] == nil, shadow.count()
      g.copies[1] = nil                                              -- the loader dropped it with its creature
      shadow.show(1, { x = 104, y = 200, z = 50 }, 90, 1)
      again = g.copies[4]
      shadow.clear()
      none, count = next(g.copies) == nil, shadow.count()
    )LUA");
    CHECK(vm.truthy("installed == true"));
    CHECK(vm.num("a.of") == 1.0);
    CHECK(vm.num("a.pos[1]") == 102.0 * 65536);
    CHECK(vm.num("a.pos[3]") == 50.0 * 65536);
    CHECK(vm.num("a.yaw") == 90.0);
    CHECK(vm.truthy("a.color[1] == 0 and a.color[2] == 0 and a.color[3] == 0"));
    CHECK(vm.truthy("a.opacity == 1 and a.mode == 130 and a.mode_ms == 500"));
    CHECK(vm.truthy("b.opacity == 0.5 and b.mode == 140 and b.mode_ms == 77"));
    CHECK(vm.num("moved.pos[1]") == 103.0 * 65536);
    CHECK(vm.num("made") == 3.0);
    CHECK(vm.num("other.of") == 2.0);
    CHECK(vm.truthy("hidden == true and left == 2"));
    CHECK(vm.num("again.pos[1]") == 104.0 * 65536);
    CHECK(vm.truthy("none == true and count == 0"));
    CHECK(vm.num("kyubu.log_count('warn')") == 0.0);
}

