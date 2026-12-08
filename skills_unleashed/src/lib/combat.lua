-- skills_unleashed.lib.combat: the creatures, for the abilities that hit or move them.
-- The combat calls the abilities share:
--   * a creature is passed around as its address: the creatures are the nodes of the std::map at World+4
--     (mapping/atlas/core.md). Its fields are read and written through kyubu.game, by the handle its game id gives;
--   * a World step is the loader's sim.world_step event, once per step on Cube.exe and on
--     Server.exe; combat.defer(fn) runs fn in the next one, combat.every(fn) in each;
--   * a hit is kyubu.game.hit (cube::World::hitCreature with the stun and the push direction mapped), so kills give XP and threat
--     like any hit, armor or resistance applies, the damage number shows, and the stun is exactly the one asked for. It can only
--     be made inside a World step;
--   * a launch is a write to the target's velocity after the hit (a hit with a stun zeroes it);
--   * a taunt is a write into the monster's threat map (set_threat): its combat AI attacks the largest entry.
-- A joined client does not apply hits on monsters (the server does): combat.can_hit() says so, and an ability then only moves.
-- Who writes: a creature is written only by the side that owns it. On Cube.exe the client side owns the local player alone, so in
-- single-player a write to a monster from the client VM (threat, hit flash, held stun and slow) is sent to the server VM over the loopback
-- channel `skills_unleashed:creature`; combat.serve() there makes it, and takes it only from KY_CONN_LOCAL_CLIENT. It then
-- takes hold at the server side's next update.
-- Server.exe: the same file runs there. combat.is_server() is true and its World has no local player (World+0xB8 = 0), so
-- step.player is nil. It has no sound.
-- Needs Kyubu API 1.6.
-- Offsets: from the start of a Creature* (its entity data begins at +0x10).
-- The tree walk is unit-tested against a fake World built in memory (the test process is 32 bit like the game); the reads and
-- writes against a stand-in for kyubu.game over that memory.
local ffi = require("ffi")
local bit = require("bit")
local units = require("skills_unleashed.lib.units")
local effect_log = require("skills_unleashed.lib.effect_log")

local M = {}

local C_ID = 0x08                            -- cube::Creature: the game id, which creature_find takes
local C_STEALTH = 0x1190                     -- cube::Creature.stealth, for another player's creature (show_stealth)
local GC_KEY_ABILITY4 = 9                -- the key byte of the fourth ability: GameController + 4 + the bar's index 5
local SLOT_MAIN_HAND, SLOT_OFF_HAND = 7, 6   -- equipment slots: the weapon the bar and the modes follow, then the other hand
local TYPE_WEAPON = 3                        -- cube::ItemData.type (weapons' sub_type: 3 dagger, 4 fist, 5 longsword, ...)
-- cube::World offsets
local W_PLAYER = 0xB8
-- the nodes of the creature map: left, parent, right, color, isnil, then the key at +0x10 and the creature at +0x18
local N_LEFT, N_PARENT, N_RIGHT, N_ISNIL, N_CREATURE = 0x00, 0x04, 0x08, 0x0D, 0x18
local MAX_NODES = 20000                      -- a guard against a corrupt tree

M.offsets = { id = C_ID, stealth = C_STEALTH, player = W_PLAYER }
M.CHANNEL = "skills_unleashed:creature"

local function u8(a) return ffi.cast("uint8_t*", a)[0] end
local function u32(a) return ffi.cast("uint32_t*", a)[0] end
local function i64(a) return tonumber(ffi.cast("int64_t*", a)[0]) end

local warned = {}
local function warn_once(key, text)
  if warned[key] then return end
  warned[key] = true
  if kyubu and kyubu.warn then kyubu.warn("skills_unleashed: combat: " .. text) end
end

local controller_at = nil                    -- the address of the global that holds the GameController*

local function loader_has_hit()
  local g = kyubu and kyubu.game
  return g ~= nil and g.hit ~= nil and g.creature_find ~= nil
end

-- Resolves what is needed. Returns true when a hit can be made (the loader has kyubu.game.hit).
function M.init()
  controller_at = kyubu.symbol("cube::game_controller")
  return loader_has_hit()
end

-- Calls fn(node) for every node of a std::map the game builds (in key order: a head node whose left is the first node): the
-- World's creature map. `map` is the address of the std::map member, that is of the word that holds the head pointer.
local function each_node(map, fn)
  local head = u32(map)
  if head == 0 then return end
  local node, n = u32(head + N_LEFT), 0
  while node ~= head and n < MAX_NODES do
    fn(node)
    local right = u32(node + N_RIGHT)
    if u8(right + N_ISNIL) == 0 then
      node = right
      while true do
        local l = u32(node + N_LEFT)
        if u8(l + N_ISNIL) ~= 0 then break end
        node = l
      end
    else
      local p = u32(node + N_PARENT)
      while u8(p + N_ISNIL) == 0 and node == u32(p + N_RIGHT) do node = p; p = u32(node + N_PARENT) end
      node = p
    end
    n = n + 1
  end
end

-- Calls fn(creature_address) for every creature of the World, in id order (an in-order walk of the std::map at World+4).
function M.each_creature(world, fn)
  each_node(world + 4, function(node)
    local c = u32(node + N_CREATURE)
    if c ~= 0 then fn(c) end
  end)
end

function M.id(c) return i64(c + C_ID) end

-- ---- reading through the loader -------------------------------------------------------------------------------------------

-- The loader's handle of creature `c` (an address), or nil and why.
local function handle(c)
  local g = kyubu and kyubu.game
  if not (g and g.creature_find) then return nil, "no kyubu.game" end
  return g.creature_find(M.id(c))
end

-- creature_get of creature `c`: { hp, pos (units), yaw, hostile, flags, ... }, or nil and why.
local function info(c)
  local h, why = handle(c)
  if not h then return nil, why end
  return kyubu.game.creature_get(h)
end

-- The loader's state of creature `c` (an address): { pos, velocity, knock, stun_ms, mp, box, ... }, or nil and why.
function M.state(c)
  local g = kyubu and kyubu.game
  if not (g and g.creature_find and g.creature_state_get) then return nil, "this Kyubu has no creature_state_get" end
  local h, why = g.creature_find(M.id(c))
  if not h then return nil, why end
  return g.creature_state_get(h)
end

-- One member of the state, `missing` for a creature that cannot be read.
local function member(c, key, missing)
  local s = M.state(c)
  local v = s and s[key]
  if v == nil then return missing end
  return v
end

-- Writes the keys of `t` (creature_state_set's: velocity = {x, y, z}, knock = {x, y, z}, stun_ms, ...; a vector's part left out
-- keeps its value) to creature `c`. Returns true, or false and why (logged once).
local function set_state(c, t)
  local g = kyubu and kyubu.game
  if not (g and g.creature_find and g.creature_state_set) then
    warn_once("state_set", "this Kyubu has no creature_state_set: creatures are not moved")
    return false, "no creature_state_set"
  end
  local h, why = g.creature_find(M.id(c))
  if not h then return false, why end
  local ok, err = g.creature_state_set(h, t)
  if not ok then
    warn_once("state_set:" .. tostring(err), "creature_state_set refused: " .. tostring(err))
    return false, err
  end
  return true
end

-- ---- writes to a monster: by this side, or by the server VM of a single-player game ----------------------------------------

local function finite(v) return type(v) == "number" and v == v and v > -math.huge and v < math.huge end

-- op -> function(game, handle, message): the write, by the side that owns the creature.
local WRITES = {
  threat = function(g, h, m) return g.creature_threat_set(h, m.by, m.value) end,
  forget = function(g, h, m) return g.creature_threat_erase(h, m.by) end,
  flash = function(g, h, m) return g.creature_state_set(h, { hit_flash = m.value }) end,
  stun = function(g, h, m) return g.creature_state_set(h, { stun_ms = m.value }) end,
  slow = function(g, h, m) return g.creature_state_set(h, { slowed_ms = m.value }) end,
}

local function apply(m)
  local g = kyubu.game
  local h, why = g.creature_find(m.id)
  if not h then return false, why end
  local ok, err = WRITES[m.op](g, h, m)
  if not ok then
    warn_once(m.op .. ":" .. tostring(err), "the write of a creature's " .. m.op .. " was refused: " .. tostring(err))
    return false, err
  end
  return true
end

-- Makes write `m` ({ op, by, value }) on creature `c`. On the client side of Cube.exe it is sent to the server VM; a joined
-- client has none to send it to and writes nothing (the creature is its server's).
local function monster_write(c, m)
  if not (kyubu and kyubu.game) then return false, "no kyubu.game" end
  m.id = M.id(c)
  if kyubu.side ~= "client" then return apply(m) end
  if M.is_joined() then return false, "joined" end
  local ch = kyubu.channel
  if not ch then return false, "this Kyubu has no channels" end
  local ok, err = ch.send(M.CHANNEL, ch.SERVER, m)
  if not ok then
    warn_once("send:" .. tostring(err), "a creature's " .. m.op .. " could not be sent: " .. tostring(err))
    return false, err
  end
  return true
end

-- The server VM's end of the loopback: makes the write the local client names.
local told = {}
local function on_message(conn, m)
  if conn ~= kyubu.channel.LOCAL_CLIENT then
    warn_once("conn:" .. tostring(conn), "a creature message from connection " .. tostring(conn) ..
      " was refused (only the local client)")
    return
  end
  if type(m) ~= "table" or not WRITES[m.op] or not finite(m.id) then return end
  if m.op == "threat" or m.op == "forget" then
    if not finite(m.by) then return end
  end
  if m.op ~= "forget" and not finite(m.value) then return end
  if apply(m) and not told[m.op] then          -- once for each kind: a game's log then shows that the path works
    told[m.op] = true
    kyubu.info(("skills_unleashed: server: combat: the client's first %s write: creature %d"):format(m.op, m.id))
  end
end
M._on_message = on_message                      -- for the unit test

local served = false

-- Registers the loopback channel's handler on the server side (call it once from the server script, at lifecycle.register).
function M.serve()
  if served then return true end
  local ch = kyubu.channel
  if not ch then return false end
  local ok, err = ch.register(M.CHANNEL, function(conn, t)
    local fine, e = pcall(on_message, conn, t)
    if not fine then warn_once("msg:" .. tostring(e), "message error: " .. tostring(e)) end
  end)
  if not ok then
    warn_once("register", "the channel could not be registered (" .. tostring(err) .. "): single-player writes to monsters fail")
    return false
  end
  served = true
  return true
end

-- ---- threat: what a creature's combat AI attacks (mapping/atlas/ai.md, "Target choice") ----------------------------------
-- The target of a monster is the key of the largest value in its threat map (cube::Creature::topThreat, 0x4451F0), looked up in
-- the World and kept while it exists. Writing a large value for an id makes the monster walk to that creature from any
-- distance and keep it, whatever else hurts it. The chase lowers the value by 0.9 each step, so a taunt writes it again each step.

-- The threat creature `c` holds for `id`, or nil when its map has no entry for it.
local function threat_entry(c, id)
  local h = handle(c)
  local list = h and kyubu.game.creature_threat_list(h)
  for _, e in ipairs(list or {}) do
    if e.id == id then return e.value end
  end
  return nil
end

-- The threat creature `c` holds for `id`, 0 when it holds none.
function M.threat_of(c, id) return threat_entry(c, id) or 0.0 end

-- True when creature `c`'s threat map has an entry for `id`, whatever its value (the game inserts entries of 0 when it only
-- looks one up). set_threat on a creature without one inserts it.
function M.holds_threat(c, id) return threat_entry(c, id) ~= nil end

-- Erases the entry creature `c` holds for `id` when its value is at most `at_most`. Returns true when one is erased. An entry
-- left in the map, even below 0, comes back as 0.01 and then makes `id` the monster's target from any distance; an erased one
-- is gone until the game adds it.
function M.forget_threat(c, id, at_most)
  local v = threat_entry(c, id)
  if not v or v > at_most then return false end
  return (monster_write(c, { op = "forget", by = id }))
end

-- Sets the threat creature `c` holds for `id` (the entry is added when it is missing). Returns true, or false and the reason.
-- Only the World that runs the monster decides: a joined client's copy of a monster is not run there (the server picks its
-- target), so nothing is written on a joined client.
function M.set_threat(c, id, value)
  return monster_write(c, { op = "threat", by = id, value = value })
end

-- Sets the milliseconds left of creature `c`'s cooldown for ability `number` (ability_cooldown_set: only an entry the game has
-- made is written, and the game makes one at the ability's first step). Returns true, or false and why.
function M.set_cooldown(c, number, ms)
  local g = kyubu.game
  local h, why = g.creature_find(M.id(c))
  if not h then return false, why end
  local ok, err = g.ability_cooldown_set(h, number, ms)
  if not ok then
    warn_once("cooldown:" .. tostring(err), "ability_cooldown_set refused: " .. tostring(err))
    return false, err
  end
  return true
end

local function blocks(pos)
  return pos.x / units.BLOCK, pos.y / units.BLOCK, pos.z / units.BLOCK
end

-- A creature's position in blocks (0, 0, 0 for one that cannot be read).
function M.position(c)
  local i = info(c)
  if not i then return 0, 0, 0 end
  return blocks(i.pos)
end

-- Where the creature aims, in blocks: for the local player the point where the camera's ray meets the world, rewritten by the
-- game every frame (mapping/atlas/combat.md). Returns x, y, z, or nil when it holds nothing (all zero) or no number.
function M.aim(c)
  local s = M.state(c)
  if not s then return nil end
  local rx, ry, rz = s.aim.x, s.aim.y, s.aim.z
  if rx ~= rx or ry ~= ry or rz ~= rz then return nil end
  if rx == 0 and ry == 0 and rz == 0 then return nil end
  local x, y, z = blocks(s.pos)
  return x + rx, y + ry, z + rz
end

function M.hp(c) local i = info(c); return i and i.hp or 0 end
-- The game's maximum health of creature `c`; 0 when it cannot be read.
function M.max_hp(c) local i = info(c); return i and i.max_hp or 0 end
-- The mp (0 to 1; rage, focus or mana by the class), and a write of it. The writes below are for the local player (on
-- Server.exe, any creature).
function M.mp(c) return member(c, "mp", 0) end
function M.set_mp(c, v) return set_state(c, { mp = v }) end
-- The mp a hold mode has reserved (the game's charge bar); a mod ability that charges grows and clears it itself.
function M.charged(c) return member(c, "charge", 0) end
function M.set_charged(c, v) return set_state(c, { charge = v }) end
-- Writes the creature's time in its mode to 0. The loader reads the drop as a new activation (an `interrupted` end and a start),
-- and the bound clip plays from its beginning.
function M.restart_mode_time(c) return set_state(c, { mode_ms = 0 }) end
function M.mode_time(c) return member(c, "mode_ms", 0) end
function M.mode(c) return member(c, "mode", 0) end
-- Whether the key of the fourth ability (key 4) is held now. False when the game cannot be asked.
function M.ability_key_down()
  if not controller_at then return false end
  local gc = u32(controller_at)
  if gc == 0 then return false end
  return u8(gc + GC_KEY_ABILITY4) ~= 0
end

local function hostile(i) return i ~= nil and i.hostile == 1 end
function M.is_hostile(c) return hostile(info(c)) end
function M.is_alive(c) return M.hp(c) > 0 end
function M.is_enemy(c) local i = info(c); return hostile(i) and i.hp > 0 end
function M.on_ground(c) return member(c, "on_ground", false) end
-- Resting on something: the ground or water, the pair the game's own jump checks.
function M.landed(c)
  local s = M.state(c)
  return s ~= nil and (s.on_ground or s.in_water) == true
end
function M.is_stunned(c) return member(c, "stun_ms", 0) > 0 end
function M.yaw_deg(c) local i = info(c); return i and i.yaw or 0 end

-- The height of a creature's hitbox in blocks (AppearanceData.scale z), 0 when it reads as nonsense. A creature's position is the
-- middle of its hitbox: a still slime of scale 0.8 rests 0.40 above the ground, the player stands 0.9 above it.
local MAX_SIZE = 64
local function size(v)
  if v == nil or v ~= v or v <= 0 or v > MAX_SIZE then return 0 end
  return v
end
local function height_of(box) return size(box and box.z) end
local function half_width_of(box) return box and math.max(size(box.x), size(box.y)) / 2 or 0 end
function M.height(c) return height_of(member(c, "box", nil)) end
-- Half the width of a creature's hitbox on the ground (the larger of AppearanceData.scale x and y, halved), 0 when nonsense.
function M.half_width(c) return half_width_of(member(c, "box", nil)) end

local function table_of(c, i)
  local x, y, z = 0, 0, 0
  if i then x, y, z = blocks(i.pos) end
  local s = M.state(c)
  local box = s and s.box
  return { addr = c, id = M.id(c), x = x, y = y, z = z, feet = z - height_of(box) / 2, half_width = half_width_of(box),
    hp = i and i.hp or 0, stunned = s ~= nil and s.stun_ms > 0 }
end

-- A creature as a table for lib.volume: { addr, id, x, y, z (blocks: the middle of its hitbox), feet (blocks: the bottom),
-- half_width (blocks), hp, stunned }.
function M.read(c) return table_of(c, info(c)) end

-- The living hostile creatures of the World, as tables, `skip_addr` (the player) left out.
function M.enemies(world, skip_addr)
  local out = {}
  M.each_creature(world, function(c)
    if c == skip_addr then return end
    local i = info(c)
    if hostile(i) and i.hp > 0 then out[#out + 1] = table_of(c, i) end
  end)
  return out
end

local function host() return kyubu and kyubu.host and kyubu.host() or {} end

-- True on Server.exe: its World runs no local player and is not joined to anything.
function M.is_server() return host().host == "server" end

-- The address of the creature with `id` in the World's map, or nil.
function M.find(world, id)
  local found = nil
  M.each_creature(world, function(c) if i64(c + C_ID) == id then found = c end end)
  return found
end
-- True on a client joined to a server.
function M.is_joined() return host().mode == "remote_client" end

-- True when a hit can be made now; otherwise false and the reason (logged once).
function M.can_hit()
  if M.is_joined() then
    warn_once("joined", "a joined client does not apply hits on monsters: abilities only move")
    return false, "joined"
  end
  if not loader_has_hit() then
    warn_once("apply", "this Kyubu has no kyubu.game.hit (API 1.4): abilities only move")
    return false, "no loader hit"
  end
  return true
end

-- The attacker's damage stat (a positive number; 10 when the game says otherwise, logged once).
function M.damage_stat(player)
  local g = kyubu and kyubu.game
  local h = handle(player)
  local stats = h and g.creature_stats_get(h)
  local v = stats and stats.damage or 0
  if v ~= v or v <= 0 then
    warn_once("stat", "the damage stat reads " .. tostring(v) .. ", using the default")
    v = 10
  end
  return v
end

-- One hit through the World's own path (kyubu.game.hit: cube::World::hitCreature), inside a World step (a deferred or every-step
-- function). It takes off the target's armor (its resistance when `magic`), applies the hit counter, shows the number and calls
-- applyHit; the stun is exactly `stun_ms` (0: the hit gives none and leaves the target's own stun as it is). `attacker_id` 0 or
-- nil: a hit with no attacker. `knock` {x, y, z} (blocks a second, x east, y north, z up) is the hit's direction: the game's applyHit
-- makes it the target's knockback (a tenth of it on a target already stunned by an earlier hit); nil: none. Returns true when the hit
-- landed (false: dodged, blocked, void, or refused, logged once).
function M.hit(attacker_id, target, damage, stun_ms, magic, knock, ignore_defense)
  local g = kyubu.game
  local th, why = g.creature_find(M.id(target))
  if not th then
    warn_once("find:" .. tostring(why), "the target of a hit has no handle: " .. tostring(why))
    return false
  end
  local ah = nil
  if attacker_id and attacker_id ~= 0 then ah = g.creature_find(attacker_id) end   -- none: a hit with no attacker
  local landed, err = g.hit(ah, th, { damage = damage, stun_ms = stun_ms or 0, magic = magic == true, knock = knock,
    ignore_defense = ignore_defense == true })
  if landed == nil then warn_once("hit:" .. tostring(err), "kyubu.game.hit refused: " .. tostring(err)) end
  return landed == true
end

-- A hit (as M.hit) that the target's armor (resistance when `magic`) does not cut. For the many small hits of a burning
-- ground, which armor would take whole at a high level.
function M.hit_through(attacker_id, target, damage, stun_ms, magic, knock)
  return M.hit(attacker_id, target, damage, stun_ms, magic, knock, true)
end

-- True when the loader flags creature `c` (an address) unstoppable (creature_set_flags): a boss that no
-- push, stun, snare or launch may move. False for any creature when the loader is older than API 1.3 or has no handle for it.
function M.unstoppable(c)
  local i = info(c)
  return i ~= nil and i.flags ~= nil and i.flags.unstoppable == true
end

-- The height of the bottom of creature `c`'s hitbox (an address), in blocks: its position less half the hitbox's height, both read by
-- the loader from their mapped fields (creature_state_get: `pos` and `box`, cube::AppearanceData.scale).
-- nil and why when the loader has no `box` (an older loader) or no handle for the creature.
function M.feet_z(c)
  local g = kyubu and kyubu.game
  if not (g and g.creature_find and g.creature_state_get) then return nil, "this Kyubu has no creature_state_get" end
  local h, why = g.creature_find(M.id(c))
  if not h then return nil, why end
  local s, err = g.creature_state_get(h)
  if not s then return nil, err end
  if not s.box then return nil, "this Kyubu's creature_state has no box" end
  return s.pos.z / units.BLOCK - s.box.z / 2
end

-- ---- movement and stun through the loader -------------------------------------------------------------------------------------
-- The velocity, the knockback channel (extra_vel) and the stun are read and written by the loader at their mapped offsets
-- (creature_state_get and creature_state_set), never by an offset here. A write is allowed only on the side that owns the
-- creature: on Cube.exe the client side owns the local player alone, so the client VM may move its player and nothing else
-- (KY_E_SIDE, logged once). Single-player monsters are moved by the server VM (abilities/berserker.lua sends it the strike).

-- Sets a creature's velocity (blocks per second; x east, y north, z up). Does nothing to an unstoppable creature (returns false).
function M.launch(c, vx, vy, vz)
  if M.unstoppable(c) then return false end
  return set_state(c, { velocity = { x = vx, y = vy, z = vz } })
end

-- A push through the game's knockback channel (it fades by itself): the forward hop of the player.
function M.push(c, ex, ey)
  if M.unstoppable(c) then return false end
  return set_state(c, { knock = { x = ex, y = ey } })
end

function M.set_vertical_velocity(c, vz)
  if M.unstoppable(c) then return false end
  return set_state(c, { velocity = { z = vz } })
end

-- Both at once (one loader call): the knockback channel's x and y, and the vertical velocity. The throw of a creature.
function M.throw(c, ex, ey, vz)
  if M.unstoppable(c) then return false end
  return set_state(c, { knock = { x = ex, y = ey }, velocity = { z = vz } })
end

-- Plays the game's sound `id` (a case of play_sound: 0 is hit.wav) at a place in blocks: the volume falls with the distance to
-- the camera, as for the game's own sounds. Other players do not hear it. `volume` and `pitch` are 1 when not given. Returns
-- true, or false (logged once).
function M.play_sound(id, x, y, z, volume, pitch)
  local g = kyubu and kyubu.game
  if not (g and g.sound_play_game) then return false end
  local ok, err = g.sound_play_game(id, { pos = { units.to_units(x), units.to_units(y), units.to_units(z) },
    volume = volume or 1.0, pitch = pitch or 1.0 })
  if not ok then
    warn_once("sound:" .. tostring(err), "sound_play_game refused: " .. tostring(err))
    return false
  end
  effect_log.note_blocks("sound", x, y, z, tostring(id))
  return true
end

-- Cancels a creature's walk: its horizontal velocity and its knockback channel are zero, so it stays where it stands.
-- Gravity is left alone. Call it every step to hold a creature; the game's own walk input may write it back.
function M.stand_still(c)
  return set_state(c, { velocity = { x = 0, y = 0 }, knock = { x = 0, y = 0 } })
end

-- Moves a creature on the ground plan to x, y in blocks; its height and its velocity are left alone.
function M.set_ground_position(c, x, y)
  return set_state(c, { pos = { x = math.floor(units.to_units(x) + 0.5), y = math.floor(units.to_units(y) + 0.5) } })
end

-- The hit flash of the render (0 to 1, eased to 0 by the World step): hitCreature sets it, applyHit does not.
function M.flash(c, v) return monster_write(c, { op = "flash", value = v or 1.0 }) end

-- Writes the stun time of a monster held by a snare.
function M.hold_stun(c, ms) return monster_write(c, { op = "stun", value = ms }) end
-- The slow left of creature `c`, ms, and a write of it (a snare takes a new slow back).
function M.slowed_time(c) return member(c, "slowed_ms", 0) end
function M.hold_slow(c, ms) return monster_write(c, { op = "slow", value = ms }) end

-- The game's stealth of creature `c` (0 to 1). Above 0 the creature is drawn in render's later pass (the pale stealth look) and the
-- combat AI's first scan finds it only nearer; the World step raises it with sneak or drains it each step (mapping/atlas/creatures.md
-- "Stealth"), so a mod that holds it writes it every step. set_stealth is for a creature this side owns.
function M.stealth(c) return member(c, "stealth", 0) end
function M.set_stealth(c, v) return set_state(c, { stealth = v }) end
-- The same look on another player's creature, in this client's own copy of it: no call writes a creature this side does not own.
function M.show_stealth(c, v) ffi.cast("float*", c + C_STEALTH)[0] = v end

-- The stun left on creature `c`, ms (at or below 0: none), read by the loader; 0 when it cannot be read.
function M.stun_time(c)
  local s = M.state(c)
  return s and s.stun_ms or 0
end

-- The weapon creature `c` holds: its sub_type (3 dagger, 4 fist, 5 longsword, ...) from the main hand (equipment slot 7, which
-- the bar, the modes and the model follow), else from the other hand; nil when neither holds a weapon.
function M.weapon(c)
  local h = handle(c)
  if not h then return nil end
  for _, slot in ipairs({ SLOT_MAIN_HAND, SLOT_OFF_HAND }) do
    local item = kyubu.game.creature_equipment_get(h, slot)
    if item and item.type == TYPE_WEAPON then return item.sub_type end
  end
  return nil
end

-- Keeps a creature stunned for at least `ms` (it cannot act): used while a creature is in the air.
function M.keep_stunned(c, ms)
  if M.stun_time(c) < ms then return set_state(c, { stun_ms = ms }) end
  return true
end

-- ---- running inside a World step ---------------------------------------------------------------------------------------
-- One source of World steps serves every ability: an ability calls defer(fn) from its on_step (or any callback), and fn(step) runs
-- in the next World step, with step = { world, player, dt, step_out, effects, server }. every(fn) registers fn to run in every step
-- (for effects that go on after the hit, such as a creature in the air). The source is the loader's sim.world_step event.
local deferred, every_step = {}, {}
local event_id = nil

local function run_step(step)
  local queue = deferred
  deferred = {}
  for _, fn in ipairs(queue) do
    local ok, err = pcall(fn, step)
    if not ok then warn_once("deferred:" .. tostring(err), "deferred call failed: " .. tostring(err)) end
  end
  for _, fn in ipairs(every_step) do
    local ok, err = pcall(fn, step)
    if not ok then warn_once("every:" .. tostring(err), "step call failed: " .. tostring(err)) end
  end
end

-- sim.world_step: one call per World step. step.player is the World's local player (nil on Server.exe).
local function on_world_step(ev)
  local world = ev.world
  if not world or world == 0 then return end
  local player = u32(world + W_PLAYER)
  run_step({ world = world, player = player ~= 0 and player or nil, dt = ev.dt, step_out = ev.step_out, effects = ev.effects,
    server = player == 0 or nil })
end
M._on_world_step = on_world_step             -- for the unit test

-- Subscribes to sim.world_step once. Returns true when it is in place; false (logged once) with a loader that lacks it.
function M.install_hook()
  if event_id then return true end
  local id, err = kyubu.on("sim.world_step", function(ev)
    local ok, e = pcall(on_world_step, ev)
    if not ok then warn_once("step:" .. tostring(e), "world step error: " .. tostring(e)) end
  end)
  if not id then
    warn_once("event", "sim.world_step is unavailable (" .. tostring(err) .. "): nothing runs in a World step")
    return false
  end
  event_id = id
  return true
end

function M.defer(fn) deferred[#deferred + 1] = fn end
function M.every(fn) every_step[#every_step + 1] = fn end

-- Drops what is waiting (a new world, or an ability that ended early).
function M.reset() deferred = {} end

return M
