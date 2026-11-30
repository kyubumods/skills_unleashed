// lib/sites.lua: the hits, the creature visuals and the mid hooks. The hit events are fired by the stub of `kyubu`
// (kyubu.hit), the visual calls recorded by its kyubu.game, and the mid hooks (kyubu.hooks, by site name) called with a
// context table whose pointers lead into buffers built here at the game's offsets. Not covered here: that the real events and
// sites come as stood in, and the look of the result.
#include "doctest.h"

#include "lua_harness.hpp"
#include "fake_world.hpp"

using su_test::Vm;

namespace {

const char* kScene = R"LUA(
ffi = require("ffi")
sites = require("skills_unleashed.lib.sites")
keep = {}
function buf(n) local b = ffi.new("uint8_t[?]", n); keep[#keep + 1] = b; return b end
function addr(b) return tonumber(ffi.cast("uint32_t", ffi.cast("void*", b))) end

-- a cube::Hit: attacker id at +0, victim id at +8, the damage float at +0x10
function make_hit(attacker, victim, damage)
  local b = buf(0x50); local a = addr(b)
  ffi.cast("int64_t*", a)[0] = attacker
  ffi.cast("int64_t*", a + 8)[0] = victim
  ffi.cast("float*", a + 0x10)[0] = damage
  return a
end
function damage_of(hit) return ffi.cast("float*", hit + 0x10)[0] end

-- a creature record: the id at +8, the stun time at +0x12C
function make_creature(id, stun)
  local b = buf(0x200); local a = addr(b)
  ffi.cast("int64_t*", a + 8)[0] = id
  ffi.cast("int32_t*", a + 0x12C)[0] = stun
  return a
end
function stun_of(c) return ffi.cast("int32_t*", c + 0x12C)[0] end
function id_of(c) return tonumber(ffi.cast("int64_t*", c + 8)[0]) end

-- the stack at a site: [esp + 0x14] is the colour pointer, [esp + 0x10C] the ModelLoader
colour_b = ffi.new("float[4]", 1, 1, 1, 0.8)
stack_b = buf(0x200)
stack = addr(stack_b)
ffi.cast("uint32_t*", stack + 0x14)[0] = addr(colour_b)
ffi.cast("uint32_t*", stack + 0x10C)[0] = 0x00ABC000
)LUA";

}  // namespace

TEST_CASE("sites: a hit callback may replace the damage of combat.hit, and nothing is listened for before one is given") {
    Vm vm;
    vm.run(kScene);
    CHECK(vm.truthy("kyubu.handlers['combat.hit'] == nil"));
    vm.run(R"LUA(
      seen = {}
      sites.on_hit(function(attacker, victim, damage, writable)
        seen[#seen + 1] = { attacker, victim, damage, writable }
        if attacker == 10 then return damage * 0.5 end
        return nil
      end)
      sites.on_hit(function(attacker, victim, damage) if victim == 1 then return damage + 1 end end)
      h1 = kyubu.hit(10, 1, 100)                           -- halved by the first, then +1 by the second
      h2 = kyubu.hit(11, 5, 40)                            -- left alone
      h3 = kyubu.hit(11, 1, 40)                            -- only the second
      seen_before = #seen
      h4 = kyubu.hit(10, 1, 100, 0, "combat.hit_applied")  -- seen, not written
    )LUA");
    CHECK(vm.num("h1.damage") == 51.0);
    CHECK(vm.num("h2.damage") == 40.0);
    CHECK(vm.num("h3.damage") == 41.0);
    CHECK(vm.num("h4.damage") == 100.0);
    CHECK(vm.num("seen_before") == 3.0);
    CHECK(vm.truthy("seen[1][1] == 10 and seen[1][2] == 1 and seen[1][3] == 100 and seen[1][4] == true"));
    CHECK(vm.truthy("seen[4][4] == false"));
    CHECK(vm.num("#kyubu.handlers['combat.hit']") == 1.0);     // listened for once, whatever the number of callbacks
}

TEST_CASE("sites: a failing hit callback is logged once and the others still run") {
    Vm vm;
    vm.run(kScene);
    vm.run(R"LUA(
      sites.on_hit(function() error("boom") end)
      sites.on_hit(function(a, v, d) return d * 2 end)
      first = kyubu.hit(1, 2, 10)
      second = kyubu.hit(1, 2, 10)
    )LUA");
    CHECK(vm.num("first.damage") == 20.0);
    CHECK(vm.num("second.damage") == 20.0);
    CHECK(vm.num("kyubu.log_count('warn')") == 2.0);             // the failure once, and the missing push symbol once
}

TEST_CASE("sites: a hit of the special paths is cut at the push, before the game copies it") {
    Vm vm;
    vm.run(kScene);
    vm.run(R"LUA(
      kyubu.symbols["step_output_push_hit"] = 0x486760
      sites.on_hit(function(attacker, victim, damage) if attacker == 10 then return damage * 0.1 end end)
      push = kyubu.fhooks["step_output_push_hit"]
      listed = {}
      function next_push(this, hit)                               -- the game's push: copies the Hit into the list
        if hit == nil then listed[#listed + 1] = -1; return end
        listed[#listed + 1] = ffi.cast("float*", ffi.cast("uint8_t*", hit) + 0x10)[0]
      end
      h1 = make_hit(10, 1, 100)
      push.fn(next_push, nil, ffi.cast("void*", h1))
      h3 = make_hit(11, 1, 50)
      push.fn(next_push, nil, ffi.cast("void*", h3))
      push.fn(next_push, nil, nil)                               -- a null Hit does not break the push
    )LUA");
    CHECK(vm.truthy("push ~= nil and push.ctype:find('__thiscall', 1, true) ~= nil"));
    CHECK(vm.num("listed[1]") == doctest::Approx(10.0));
    CHECK(vm.num("damage_of(h1)") == doctest::Approx(10.0));
    CHECK(vm.num("damage_of(h3)") == 50.0);
    CHECK(vm.num("#listed") == 3.0);
    CHECK(vm.num("kyubu.log_count('warn')") == 0.0);
}

TEST_CASE("sites: without the push symbol the events still cut, and the missing hook is said once") {
    Vm vm;
    vm.run(kScene);
    vm.run(R"LUA(
      sites.on_hit(function(attacker, victim, damage) return damage * 0.5 end)
      sites.on_hit(function() return nil end)
      none = kyubu.fhooks["step_output_push_hit"]
      h = kyubu.hit(10, 1, 80)
    )LUA");
    CHECK(vm.truthy("none == nil"));
    CHECK(vm.num("h.damage") == 40.0);
    CHECK(vm.num("kyubu.log_count('warn')") == 1.0);
}

TEST_CASE("sites: tint and mark are given to the loader when they change, the factors of several callbacks multiplied") {
    Vm vm;
    vm.run(su_test::kFakeWorld);
    vm.run(R"LUA(
      sites = require("skills_unleashed.lib.sites")
      c1, c2 = creature(10, 0, 0, 0, true, 100), creature(11, 0, 0, 0, true, 100)
      W = world_of({ c1, c2 }, 0, false)
      combat.install_hook()
      green, wide, marked, slot = true, true, true, nil
      sites.on_tint(function(c) if green and combat.id(c) == 10 then return { 1.0, 0.5, 0.25 } end end)
      sites.on_tint(function(c) if wide and combat.id(c) == 10 then return { 9.0, 2.0, 2.0 } end end)
      sites.on_mark(function(c) return marked and combat.id(c) == 10 end, function() return slot end, 0.4)
      world_event(W)
      g = kyubu.game
      t1 = { g.tints[10][1], g.tints[10][2], g.tints[10][3] }
      unmarked = g.marks[10]                                 -- no model slot yet
      other = g.tints[11] == nil and g.marks[11] == nil
      calls = g.visual_calls
      world_event(W)
      still = g.visual_calls - calls                         -- nothing changed: no call
      slot = 2570
      world_event(W)
      mark_slot, mark_scale = g.marks[10].slot, g.marks[10].max_scale
      wide = false
      world_event(W)
      t2 = { g.tints[10][1], g.tints[10][2] }
      green, marked = false, false
      world_event(W)
      cleared = g.tints[10] == nil and g.marks[10] == nil
    )LUA");
    CHECK(vm.num("t1[1]") == 8.0);                             // 9 is past the loader's limit
    CHECK(vm.num("t1[2]") == 1.0);
    CHECK(vm.num("t1[3]") == 0.5);
    CHECK(vm.truthy("unmarked == nil and other == true"));
    CHECK(vm.num("still") == 0.0);
    CHECK(vm.num("mark_slot") == 2570.0);
    CHECK(vm.num("mark_scale") == doctest::Approx(0.4));
    CHECK(vm.num("t2[1]") == 1.0);
    CHECK(vm.num("t2[2]") == 0.5);
    CHECK(vm.truthy("cleared == true"));
}

TEST_CASE("sites: Server.exe draws nothing, so it keeps no tint") {
    Vm vm;
    vm.run(kScene);
    vm.run("kyubu.side = 'server'; res = sites.on_tint(function() return { 2, 2, 2 } end)");
    CHECK(vm.truthy("res == false and kyubu.handlers['sim.world_step'] == nil"));
}

TEST_CASE("sites: a wanted walk keeps the full-speed bit the input gave and the lock-on cap whole") {
    Vm vm;
    vm.run(kScene);
    CHECK(vm.truthy("kyubu.hooks['cube::GameController::walkLockSite'] == nil"));
    vm.run(R"LUA(
      player = make_creature(1, 0)
      other = make_creature(2, 0)
      gc_b = buf(8); ffi.cast("uint32_t*", gc_b)[0] = player
      gc = addr(gc_b) - 0x8006D0                           -- [gc + 0x8006D0] is the player
      function flags(c) return ffi.cast("uint16_t*", c + 0x124)[0] end
      function set_flags(c, v) ffi.cast("uint16_t*", c + 0x124)[0] = v end
      want = true
      ok = sites.on_walk(function(p) return want and p == player end)
      lock = kyubu.hooks['cube::GameController::walkLockSite']
      done = kyubu.hooks['cube::GameController::walkLockEndSite']
      penalty = kyubu.hooks['cube::World::lockOnWalkPenaltySite']

      -- the input gave the bit; the mode rule clears it between the two sites; it comes back
      set_flags(player, 0x44); lock({ edi = gc }); set_flags(player, 0x04); done({ edi = gc })
      kept = flags(player)
      -- the input did not give it (the slow-walk key): it stays clear
      set_flags(player, 0x04); lock({ edi = gc }); done({ edi = gc })
      not_given = flags(player)
      -- not wanted: the game's clear stands
      want = false
      set_flags(player, 0x44); lock({ edi = gc }); set_flags(player, 0x04); done({ edi = gc })
      unwanted = flags(player)
      -- the penalty factor: 1 for the wanted player, untouched for another creature or when not wanted
      ebp_b = buf(0x2C00); ebp = addr(ebp_b) + 0x2B14
      function at(c) ffi.cast("uint32_t*", ebp - 0x2B14)[0] = c; return { ebp = ebp, xmm = { [0] = { f32 = { [0] = 0.6 } } } } end
      want = true
      c1 = at(player); penalty(c1)
      c2 = at(other); penalty(c2)
      want = false
      c3 = at(player); penalty(c3)
    )LUA");
    CHECK(vm.truthy("ok == true"));
    CHECK(vm.num("kept") == 0x44);
    CHECK(vm.num("not_given") == 0x04);
    CHECK(vm.num("unwanted") == 0x04);
    CHECK(vm.num("c1.xmm[0].f32[0]") == 1.0);
    CHECK(vm.num("c2.xmm[0].f32[0]") == doctest::Approx(0.6));
    CHECK(vm.num("c3.xmm[0].f32[0]") == doctest::Approx(0.6));
    CHECK(vm.num("kyubu.log_count('warn')") == 0.0);
}
