// A LuaJIT with SkillsUnleashed's sources on its require path and a recording stub of `kyubu`, for the unit tests of
// mods-gameplay/skills_unleashed. No game is needed.
//
// Modules are found the way the bundler names them: "skills_unleashed.lib.fx" is <src>/lib/fx.lua. The Lua state is a plain
// LuaJIT (with the FFI), so the tests run the same code the game's LuaJIT runs; the game's calls are what `kyubu` fakes:
//   kyubu.logs        { {level =, text =}, ... }          from kyubu.info / kyubu.warn / kyubu.error
//   kyubu.defs        id -> the table given to kyubu.ability.define
//   kyubu.handlers    event -> { fn, ... }                from kyubu.on (which returns an id); kyubu.fire(event, ...) calls them
//   kyubu.interfaces  name -> a cdata pointer the test puts there (kyubu.interface returns it)
//   kyubu.symbols     name -> an address                  (kyubu.symbol)
//   kyubu.hooks       name -> fn                          (kyubu.hook_mid)
//   kyubu.fhooks      name -> { ctype =, fn = }           (kyubu.hook: a function hook, fn(next, ...)); kyubu.unhook(id) takes a
//                     function hook out again and notes the id in kyubu.unhooked
//   kyubu.channel     register (kept in .handlers), send (recorded in .sent), SERVER
//   kyubu.model       add (recorded in .added), slot (reads .slots)
//   kyubu.animation   bind, bind_for (in .bound)     kyubu.game   ability_end (recorded in .ended); light_spawn, light_set,
//                     light_remove (the live lights in .lights, by id; .light_calls counts the calls); creature_find gives a
//                     handle { id } for any id, whose get() reports the flags of .unstoppable and .flags; creature_set_flags
//                     records { id, flags } in .flag_calls and keeps the flags in .flags (by id)
#pragma once

#include <lua.hpp>

#include <stdexcept>
#include <string>

#ifndef SU_MOD_DIR
#error "SU_MOD_DIR must be the mods-gameplay/skills_unleashed folder (forward slashes, no trailing slash)"
#endif
#ifndef SU_TEST_DIR
#error "SU_TEST_DIR must be the mods-gameplay/tests/skills_unleashed folder"
#endif

namespace su_test {

inline const char* const kPrelude = R"LUA(
local MOD = ...
package.path = ""
package.cpath = ""
local searchers = package.loaders or package.searchers
table.insert(searchers, 2, function(name)
  local rest = name:match("^skills_unleashed%.(.+)$")
  if not rest then return "\n\tnot a skills_unleashed module" end
  local path = MOD .. "/src/" .. rest:gsub("%.", "/") .. ".lua"
  local fn, err = loadfile(path)
  if not fn then return "\n\t" .. tostring(err) end
  return fn
end)

local ffi, bit = require("ffi"), require("bit")
kyubu = { logs = {}, defs = {}, handlers = {}, interfaces = {}, symbols = {}, hooks = {}, fhooks = {}, MOD_DIR = MOD }
local function log(level) return function(text) kyubu.logs[#kyubu.logs + 1] = { level = level, text = tostring(text) } end end
kyubu.info, kyubu.warn, kyubu.error = log("info"), log("warn"), log("error")
kyubu.next_on_id = 1
function kyubu.on(event, fn)
  kyubu.handlers[event] = kyubu.handlers[event] or {}
  table.insert(kyubu.handlers[event], fn)
  local id = kyubu.next_on_id
  kyubu.next_on_id = id + 1
  return id
end
function kyubu.fire(event, ...)
  for _, fn in ipairs(kyubu.handlers[event] or {}) do fn(...) end
end
-- A hit as the loader's combat.hit reports it (or `event`, combat.hit_applied); returns the event as the handlers left it.
function kyubu.hit(attacker, victim, damage, stun_ms, event)
  local ev = { attacker_id = attacker, target_id = victim, damage = damage, stun_ms = stun_ms or 0 }
  kyubu.fire(event or "combat.hit", ev)
  return ev
end
kyubu.ability = {
  define = function(id, def) kyubu.defs[id] = def; return true end,
  number = function() return nil end,                -- a test that wants ability numbers replaces it
}
kyubu.animation = {                                -- kyubu.animation.bind records the clips bound, in order, in .bound
  bound = {},                                        -- bind_for too, as { id, clip or false, creature id }
  bind = function(id, clip) kyubu.animation.bound[#kyubu.animation.bound + 1] = { id, clip }; return true end,
  bind_for = function(id, creature, clip)
    kyubu.animation.bound[#kyubu.animation.bound + 1] = { id, clip or false, creature }
    return true
  end,
}
kyubu.game = {                                     -- kyubu.game.ability_end records the creatures it was asked to end in .ended
  ended = {},
  ability_end = function(c) kyubu.game.ended[#kyubu.game.ended + 1] = c; return true end,
  game_sounds = {}, own_sounds = {},                 -- sound_play_game and sound_play records (API 1.6)
  sound_play_game = function(id, o)
    kyubu.game.game_sounds[#kyubu.game.game_sounds + 1] = { id = id, opts = o }
    if kyubu.game.on_game_sound then kyubu.game.on_game_sound(id, o or {}) end
    return true
  end,
  sound_play = function(name, o)
    local t = kyubu.game.own_sounds
    t[#t + 1] = { name = name, volume = (o and o.volume) or 1, pitch = (o and o.pitch) or 1 }
    return true
  end,
  particles = {},                                    -- particle_spawn records; .on_particle(p) sees each one
  particle_spawn = function(p)
    kyubu.game.particles[#kyubu.game.particles + 1] = p
    if kyubu.game.on_particle then kyubu.game.on_particle(p) end
    return true
  end,
  camera = nil,                                      -- camera_get's answer: { eye = {x, y, z} units }, nil: no world
  camera_get = function() if kyubu.game.camera then return kyubu.game.camera end return nil, "no world" end,
  cooldowns = {},                                    -- ability_cooldown_set records { creature, ability, ms } here
  ability_cooldown_set = function(c, a, ms) kyubu.game.cooldowns[#kyubu.game.cooldowns + 1] = { c, a, ms }; return true end,
  unstoppable = {},                                  -- game id -> true: creature_find(id):get().flags.unstoppable (loader API 1.3)
  flags = {}, flag_calls = {},                       -- game id -> the table creature_set_flags was last given (API 1.4: rooted)
  creature_find = function(id)
    return { id = id, get = function()
      local f = kyubu.game.flags[id] or {}
      return { flags = { unstoppable = kyubu.game.unstoppable[id] == true or f.unstoppable == true,
                         invulnerable = f.invulnerable == true, rooted = f.rooted == true } }
    end }
  end,
  -- The calls below read and write the fake creature at the game's offsets (creature() and world_of fill addr_of_id; size_of
  -- keeps a short record from being read past its end).
  addr_of_id = {}, size_of = {},
  grown = function(a, bytes) kyubu.game.size_of[a] = bytes end,   -- a test's record longer than creature()'s
  at = function(h, off, ctype)                       -- a pointer into the record of handle h, or nil when it ends before
    local g = kyubu.game
    local a = g.addr_of_id[h.id]
    if not a or off + 4 > (g.size_of[a] or 0x200) then return nil end
    return ffi.cast(ctype, a + off)
  end,
  creature_get = function(h)
    local g = kyubu.game
    if not g.addr_of_id[h.id] then return nil, "gone" end
    local p = g.at(h, 0x10, "int64_t*")
    return { id = h.id, pos = { x = tonumber(p[0]), y = tonumber(p[1]), z = tonumber(p[2]) }, yaw = g.at(h, 0x30, "float*")[0],
             hostile = g.at(h, 0x60, "uint8_t*")[0], hp = g.at(h, 0x16C, "float*")[0], flags = h.get().flags }
  end,
  creature_state_get = function(h)
    local g = kyubu.game
    if not g.addr_of_id[h.id] then return nil, "gone" end
    local function num(off, ctype) local q = g.at(h, off, ctype); return q and tonumber(q[0]) or 0 end
    local function vec(off)
      local q = g.at(h, off, "float*")
      return { x = q[0], y = q[1], z = q[2] }
    end
    local p = g.at(h, 0x10, "int64_t*")
    local flags = num(0x5C, "uint32_t*")
    return { pos = { x = tonumber(p[0]), y = tonumber(p[1]), z = tonumber(p[2]) }, box = vec(0x80), velocity = vec(0x34),
             knock = vec(0x4C), aim = vec(0x160), stun_ms = num(0x12C, "int32_t*"), mode = num(0x68, "uint8_t*"),
             mode_ms = num(0x6C, "int32_t*"), slowed_ms = num(0x130, "int32_t*"), charge = num(0x144, "float*"), mp = num(0x170, "float*"),
             hit_flash = num(0x1184, "float*"), stealth = num(0x1190, "float*"),
             on_ground = bit.band(flags, 1) ~= 0, in_water = bit.band(flags, 2) ~= 0 }
  end,
  -- creature_state_set writes each key given into the fake creature, and records { id, t } in .state_calls. With .client_owns
  -- set (an address) it acts as the client side of Cube.exe: any other creature is refused, as the loader's KY_E_SIDE.
  state_calls = {},
  creature_state_set = function(h, t)
    local g = kyubu.game
    local a = g.addr_of_id[h.id]
    if not a then return nil, "gone" end
    if g.client_owns and a ~= g.client_owns then return nil, "the server side owns this creature" end
    g.state_calls[#g.state_calls + 1] = { id = h.id, t = t }
    for key, off in pairs({ velocity = 0x34, knock = 0x4C }) do
      local vec = t[key]
      if vec then
        local q = ffi.cast("float*", a + off)
        if vec.x then q[0] = vec.x end
        if vec.y then q[1] = vec.y end
        if vec.z then q[2] = vec.z end
      end
    end
    if t.pos then
      local q = ffi.cast("int64_t*", a + 0x10)
      if t.pos.x then q[0] = t.pos.x end
      if t.pos.y then q[1] = t.pos.y end
      if t.pos.z then q[2] = t.pos.z end
    end
    for key, at in pairs({ stun_ms = { 0x12C, "int32_t*" }, slowed_ms = { 0x130, "int32_t*" }, mode_ms = { 0x6C, "int32_t*" }, charge = { 0x144, "float*" },
                           mp = { 0x170, "float*" }, hit_flash = { 0x1184, "float*" }, stealth = { 0x1190, "float*" } }) do
      local q = t[key] and g.at(h, at[1], at[2])
      if q then q[0] = t[key] end
    end
    return true
  end,
  -- The damage stat and the threat writes go to the test's stand-ins for the game's functions, when it installed them.
  creature_stats_get = function(h)
    local f = kyubu.symbols["creature_damage"]
    local a = kyubu.game.addr_of_id[h.id]
    if not f or not a then return { damage = 0 } end
    return { damage = ffi.cast("float (__fastcall *)(void*)", f)(ffi.cast("void*", a)) }
  end,
  creature_equipment_get = function(h, slot)
    local q = kyubu.game.at(h, slot == 7 and 0xAA8 or 0x990, "uint8_t*")
    return { type = q and q[0] or 0, sub_type = q and q[1] or 0 }
  end,
  threat_nodes = function(h, fn)                     -- fn(node) for each node of the map at Creature+0x13A4
    local w = kyubu.game.at(h, 0x13A4, "uint32_t*")
    if not w or w[0] == 0 then return end
    local head = w[0]
    local function walk(node)
      if ffi.cast("uint8_t*", node + 0x0D)[0] ~= 0 then return end
      walk(ffi.cast("uint32_t*", node)[0]); fn(node); walk(ffi.cast("uint32_t*", node + 8)[0])
    end
    walk(ffi.cast("uint32_t*", head + 4)[0])
  end,
  creature_threat_list = function(h)
    local out = {}
    kyubu.game.threat_nodes(h, function(node)
      out[#out + 1] = { id = tonumber(ffi.cast("int64_t*", node + 0x10)[0]), value = ffi.cast("float*", node + 0x18)[0] }
    end)
    return out
  end,
  creature_threat_set = function(h, id, value)
    local f = kyubu.symbols["creature_map_slot"]
    local a = kyubu.game.addr_of_id[h.id]
    if not f or not a then return nil, "no creature_map_slot in this test" end
    local key = ffi.new("int64_t[1]", id)
    local slot = ffi.cast("float* (__fastcall *)(void*, void*, const int64_t*)", f)(ffi.cast("void*", a + 0x13A4), nil, key)
    if slot == nil then return nil, "no slot" end
    slot[0] = value
    return true
  end,
  creature_threat_erase = function(h, id)
    local f = kyubu.symbols["creature_map_erase"]
    local a = kyubu.game.addr_of_id[h.id]
    local found = nil
    kyubu.game.threat_nodes(h, function(node)
      if tonumber(ffi.cast("int64_t*", node + 0x10)[0]) == id then found = node end
    end)
    if not f or not found then return nil, "no entry" end
    local out = ffi.new("void*[1]")
    ffi.cast("void* (__fastcall *)(void*, void*, void**, void*)", f)(ffi.cast("void*", a + 0x13A4), nil, out,
      ffi.cast("void*", found))
    return true
  end,
  creature_set_flags = function(h, t)
    local g = kyubu.game
    g.flag_calls[#g.flag_calls + 1] = { id = h.id, flags = t }
    g.flags[h.id] = t
    return true
  end,
  -- The creature visuals (API 1.6): tints, marks and frozen poses by creature id; the live copies by their id; parts[id][part]
  -- is what a test put there for creature_part_transform.
  tints = {}, marks = {}, frozen = {}, copies = {}, next_copy = 1, visual_calls = 0, parts = {},
  creature_set_tint = function(h, rgb) local g = kyubu.game; g.visual_calls = g.visual_calls + 1; g.tints[h.id] = rgb; return true end,
  creature_marker_set = function(h, slot, max_scale)
    local g = kyubu.game; g.visual_calls = g.visual_calls + 1
    g.marks[h.id] = slot and { slot = slot, max_scale = max_scale } or nil
    return true
  end,
  creature_pose_freeze = function(h, on) local g = kyubu.game; g.visual_calls = g.visual_calls + 1; g.frozen[h.id] = on or nil; return true end,
  creature_copy_set = function(h, t, id)
    local g = kyubu.game
    if id and not g.copies[id] then return nil, "no copy" end
    if not id then id = g.next_copy; g.next_copy = id + 1 end
    t.of = h.id
    g.copies[id] = t
    return id
  end,
  creature_copy_remove = function(id)
    local g = kyubu.game
    if not g.copies[id] then return nil, "no copy" end
    g.copies[id] = nil
    return true
  end,
  creature_part_transform = function(h, part)
    local p = (kyubu.game.parts[h.id] or {})[part]
    if not p then return nil, "not drawn" end
    return p
  end,
  lights = {}, light_calls = 0, next_light = 1,      -- the loader's lights: id -> the table last given
  light_spawn = function(t)
    local g = kyubu.game
    g.light_calls = g.light_calls + 1
    local id = g.next_light; g.next_light = id + 1
    g.lights[id] = t
    return id
  end,
  light_set = function(id, t)
    local g = kyubu.game
    g.light_calls = g.light_calls + 1
    if not g.lights[id] then return nil, "no light " .. id .. " of this mod" end
    g.lights[id] = t
    return true
  end,
  light_remove = function(id)
    local g = kyubu.game
    g.light_calls = g.light_calls + 1
    if not g.lights[id] then return nil, "no light " .. id .. " of this mod" end
    g.lights[id] = nil
    return true
  end,
}
kyubu.model = {                                    -- kyubu.model.add records, slot answers what a test put in `slots`
  added = {}, slots = {},
  add = function(id, file) kyubu.model.added[#kyubu.model.added + 1] = { id, file }; return 1 end,
  slot = function(id) return kyubu.model.slots[id] end,
}
function kyubu.interface(name, version) return kyubu.interfaces[name] end
function kyubu.symbol(name) return kyubu.symbols[name] end
function kyubu.hook_mid(name, fn) kyubu.hooks[name] = fn; return 1 end
kyubu.unhooked, kyubu.fhook_ids, kyubu.next_hook_id = {}, {}, 2
function kyubu.hook(name, ctype, fn)
  local id = kyubu.next_hook_id
  kyubu.next_hook_id = id + 1
  kyubu.fhooks[name] = { ctype = ctype, fn = fn, id = id }
  kyubu.fhook_ids[id] = name
  return id
end
function kyubu.unhook(id)
  kyubu.unhooked[#kyubu.unhooked + 1] = id
  local name = kyubu.fhook_ids[id]
  if name and kyubu.fhooks[name] and kyubu.fhooks[name].id == id then kyubu.fhooks[name] = nil end
  return true
end
kyubu.channel = {
  SERVER = "server", LOCAL_CLIENT = 1, ALL_CLIENTS = "all", handlers = {}, sent = {},
  register = function(name, fn) kyubu.channel.handlers[name] = fn; return true end,
  -- .loopback = true: a message to SERVER is also handed at once to this VM's handler of the channel, from LOCAL_CLIENT (a
  -- single-player game with the client and the server module in one test VM)
  creature_writes = {},                              -- lib/combat's loopback writes, made at once as by the server VM
  send = function(name, to, msg)
    local ch = kyubu.channel
    if name == "skills_unleashed:creature" then
      ch.creature_writes[#ch.creature_writes + 1] = msg
      require("skills_unleashed.lib.combat")._on_message(ch.LOCAL_CLIENT, msg)
      return true
    end
    ch.sent[#ch.sent + 1] = { name = name, to = to, msg = msg }
    if ch.loopback and to == ch.SERVER and ch.handlers[name] then ch.handlers[name](ch.LOCAL_CLIENT, msg) end
    return true
  end,
}
function kyubu.read_file(path)                -- a file of the mod's folder, as the loader's read_package_file (nil when missing)
  local f = io.open(MOD .. "/" .. path, "rb")
  if not f then return nil end
  local data = f:read("*a")
  f:close()
  return data
end
function kyubu.log_count(level)
  local n = 0
  for _, l in ipairs(kyubu.logs) do if level == nil or l.level == level then n = n + 1 end end
  return n
end
)LUA";

class Vm {
public:
    Vm() : L_(luaL_newstate()) {
        if (!L_) throw std::runtime_error("cannot create a Lua state");
        luaL_openlibs(L_);
        if (luaL_loadstring(L_, kPrelude) != 0) fail("prelude");
        lua_pushstring(L_, SU_MOD_DIR);
        if (lua_pcall(L_, 1, 0, 0) != 0) fail("prelude");
    }
    ~Vm() { lua_close(L_); }
    Vm(const Vm&) = delete;
    Vm& operator=(const Vm&) = delete;

    // Runs a chunk; throws std::runtime_error with Lua's message when it fails.
    void run(const std::string& code, const char* name = "test") {
        if (luaL_loadbuffer(L_, code.data(), code.size(), (std::string("=") + name).c_str()) != 0) fail(name);
        if (lua_pcall(L_, 0, 0, 0) != 0) fail(name);
    }

    // Runs a file of the tests folder (a Lua helper such as check_definition.lua).
    void run_file(const std::string& relative) {
        const std::string path = std::string(SU_TEST_DIR) + "/" + relative;
        if (luaL_loadfile(L_, path.c_str()) != 0) fail(relative.c_str());
        if (lua_pcall(L_, 0, 0, 0) != 0) fail(relative.c_str());
    }

    // The value of a Lua expression, as a number, a string or a truth value.
    double num(const std::string& expr) {
        push_expr(expr);
        if (!lua_isnumber(L_, -1)) { pop(); throw std::runtime_error("not a number: " + expr); }
        double v = lua_tonumber(L_, -1);
        pop();
        return v;
    }
    std::string str(const std::string& expr) {
        push_expr(expr);
        std::string s = lua_isstring(L_, -1) ? lua_tostring(L_, -1) : "";
        pop();
        return s;
    }
    bool truthy(const std::string& expr) {
        push_expr(expr);
        bool b = lua_toboolean(L_, -1) != 0;
        pop();
        return b;
    }

    lua_State* state() { return L_; }

private:
    void push_expr(const std::string& expr) {
        const std::string code = "return " + expr;
        if (luaL_loadbuffer(L_, code.data(), code.size(), "=expr") != 0) fail("expression");
        if (lua_pcall(L_, 0, 1, 0) != 0) fail("expression");
    }
    void pop() { lua_settop(L_, 0); }
    [[noreturn]] void fail(const char* what) {
        std::string msg = lua_tostring(L_, -1) ? lua_tostring(L_, -1) : "unknown error";
        lua_settop(L_, 0);
        throw std::runtime_error(std::string(what) + ": " + msg);
    }

    lua_State* L_;
};

}  // namespace su_test
