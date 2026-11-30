-- skills_unleashed.lib.sites: the game's hits, creature visuals and a few mid hooks, for abilities that mark creatures.
--
--   sites.on_hit(fn)    fn(attacker_id, victim_id, damage, writable) -> a damage, or nil to leave it. From the loader's events
--                       combat.hit (writable: the damage number and the hp follow) and combat.hit_applied (observe only: how a
--                       joined player's hit is seen on Server.exe), and from step_output_push_hit (writable), the push of the
--                       special paths (hit types 3 and 5, blocked and shielded hits), which raise no combat.hit. One hit can reach
--                       a callback twice, writable first.
--   sites.on_tint(fn)   fn(creature) -> { r, g, b } or nil. The factors multiply the colour of the creature's draw
--                       (creature_set_tint); a green creature goes dark more than red.
--   sites.on_mark(want, slot_of, max_scale)   `want(creature)` true draws the stun's mark on that creature with the model of table
--                       slot `slot_of()` (a model of the mod's own, from kyubu.model.add) in place of the stars
--                       (creature_marker_set); `max_scale` caps its size, in the game's own unit (hit box width x 0.1).
--                       Tint and mark are asked for each creature once a World step.
--   sites.on_walk(fn)   cube::GameController::walkLockSite, walkLockEndSite and cube::World::lockOnWalkPenaltySite: fn(player)
--                       -> true keeps the player's full walk speed. While an ability runs (its mode time below its duration +
--                       200 ms) the game clears the player's "full speed" bit (data.flags 0x40), which halves the walk's cap,
--                       and sets lock-on, which cuts the cap again (to 0.5 at worst) when the walk points away from the facing
--                       A true keeps the bit the input gave and the cap whole; lock-on stays.
--   sites.on_scan(fn)   cube::CombatBehavior::targetScanSite: fn(creature) -> true keeps that creature out of the first-target
--                       scan of every monster with no target (the Ninja's true stealth).
--
-- A callback that fails is caught and logged once; the game's own code goes on. Nothing is installed until a callback is given, so
-- a mod that does not mark creatures costs nothing. Several abilities may give callbacks: they run in the order given.
-- Server.exe: on_hit and on_scan only (its twin of targetScanSite).
-- Joined clients: combat.hit runs where the hit is computed, so the local player's hits are seen there and a monster's hits on
-- the player are not (the server computes and cuts those).
local ffi = require("ffi")
local bit = require("bit")
local combat = require("skills_unleashed.lib.combat")

local M = {}

local C_FLAGS = 0x124                                          -- cube::CreatureData.flags
local F_FULL_SPEED = 0x40
local GC_PLAYER = 0x8006D0                                    -- cube::GameController: the player
local EBP_CREATURE = 0x2B14                                   -- cube::World::update: the creature, at [EBP-0x2B14]
local H_ATTACKER, H_VICTIM, H_DAMAGE = 0x00, 0x08, 0x10        -- cube::Hit
local TINT_MAX = 8                                            -- creature_set_tint's limit

local function u32(a) return ffi.cast("uint32_t*", a)[0] end
local function i64(a) return tonumber(ffi.cast("int64_t*", a)[0]) end

local warned = {}
local function warn_once(key, text)
  if warned[key] then return end
  warned[key] = true
  if kyubu and kyubu.warn then kyubu.warn("skills_unleashed: sites: " .. text) end
end

-- Installs a mid hook by symbol name once; the callback is guarded. Returns true when it is in place.
local function install(name, fn)
  local id, err = kyubu.hook_mid(name, function(ctx)
    local ok, e = pcall(fn, ctx)
    if not ok then warn_once("run:" .. name .. tostring(e), name .. ": " .. tostring(e)) end
  end)
  if not id then
    warn_once("install:" .. name, name .. ": the hook failed (" .. tostring(err) .. "): its effect is off")
    return false
  end
  return true
end

-- ---- hits ------------------------------------------------------------------------------------------------------------------

local hit_listeners = {}
local events_on = false
local push_installed = false

-- Runs the callbacks on one hit and returns the damage after them. `writable` false: what they return is dropped.
local function run_hit_listeners(attacker, victim, damage, writable)
  local now = damage
  for _, fn in ipairs(hit_listeners) do
    local ok, out = pcall(fn, attacker, victim, now, writable)
    if ok and writable and type(out) == "number" then now = out
    elseif not ok then warn_once("hit:" .. tostring(out), "a hit callback failed: " .. tostring(out)) end
  end
  return now
end

local function on_combat_hit(ev)
  local was = ev.damage
  local now = run_hit_listeners(ev.attacker_id, ev.target_id, was, true)
  if now ~= was then ev.damage = now end
end

local function on_combat_applied(ev)
  run_hit_listeners(ev.attacker_id, ev.target_id, ev.damage, false)
end

-- The hook of step_output_push_hit(this, const cube::Hit*), thiscall: the damage is cut in the Hit before the game copies it.
local function on_push(next, this, hit)
  if hit ~= nil then
    local addr = tonumber(ffi.cast("uint32_t", hit))
    if addr ~= 0 then
      local ok, e = pcall(function()
        local damage = ffi.cast("float*", addr + H_DAMAGE)
        local was = damage[0]
        local now = run_hit_listeners(i64(addr + H_ATTACKER), i64(addr + H_VICTIM), was, true)
        if now ~= was then damage[0] = now end
      end)
      if not ok then warn_once("push:" .. tostring(e), "the hit push failed: " .. tostring(e)) end
    end
  end
  return next(this, hit)
end
M._on_push = on_push                            -- for the unit test

function M.on_hit(fn)
  hit_listeners[#hit_listeners + 1] = fn
  if not events_on then
    -- "both": single-player raises these on the server side, and the client script listens there too
    events_on = kyubu.on("combat.hit", on_combat_hit, 0, "both") ~= nil
    if events_on then kyubu.on("combat.hit_applied", on_combat_applied, 0, "both")
    else warn_once("events", "combat.hit is not available: hits are not seen") end
  end
  if not push_installed and kyubu.symbol("step_output_push_hit") then
    local id, err = kyubu.hook("step_output_push_hit", "void(__thiscall*)(void*, void*)", on_push)
    if id then push_installed = true
    else warn_once("push-install", "step_output_push_hit: the hook failed (" .. tostring(err) .. "): blocked hits are not cut") end
  elseif not push_installed and not (kyubu.host and kyubu.host().host == "server") then   -- Server.exe shows no number
    warn_once("push-symbol", "step_output_push_hit has no symbol: blocked hits are not cut")
  end
  return events_on
end

-- ---- tint and mark ---------------------------------------------------------------------------------------------------------

local tint_listeners = {}
local mark_wants = {}                           -- { want = fn, slot_of = fn, max_scale = n } in the order given
local looks = {}                                -- id -> { at (address), tint = "r g b", mark = slot, seen }
local looks_world = nil
local looks_on = false
local round = 0

local function tint_of(c)
  local r, g, b = 1, 1, 1
  local any = false
  for _, fn in ipairs(tint_listeners) do
    local ok, f = pcall(fn, c)
    if ok and type(f) == "table" then r, g, b, any = r * f[1], g * f[2], b * f[3], true
    elseif not ok then warn_once("tint:" .. tostring(f), "a tint callback failed: " .. tostring(f)) end
  end
  if not any then return nil end
  return { math.min(r, TINT_MAX), math.min(g, TINT_MAX), math.min(b, TINT_MAX) }
end

local function mark_of(c)
  for _, w in ipairs(mark_wants) do
    local ok, yes = pcall(w.want, c)
    if ok and yes then
      local sok, slot = pcall(w.slot_of)
      if sok and type(slot) == "number" then return slot, w.max_scale or 0 end
      return nil
    end
  end
  return nil
end

-- Makes one visual call on creature `id`. Returns true when it was taken.
local function visual(call, id, ...)
  local g = kyubu.game
  local h = g.creature_find(id)
  if not h then return false end
  local ok, err = g[call](h, ...)
  if not ok then warn_once(call .. ":" .. tostring(err), call .. " was refused: " .. tostring(err)) end
  return ok and true or false
end

-- One World step: each creature's tint and mark are worked out and given to the loader when they changed.
local function refresh(step)
  if step.world ~= looks_world then looks, looks_world = {}, step.world end   -- the loader drops them with the World
  round = round + 1
  combat.each_creature(step.world, function(c)
    local tint = tint_of(c)
    local slot, max_scale = mark_of(c)
    local id = combat.id(c)
    local l = looks[id]
    if l and l.at ~= c then l = nil end           -- another creature under the same id: the loader dropped the old one's
    if not l then
      if not tint and not slot then looks[id] = nil return end
      l = { at = c }
      looks[id] = l
    end
    l.seen = round
    local key = tint and table.concat(tint, " ") or nil
    if key ~= l.tint and visual("creature_set_tint", id, tint) then l.tint = key end
    if slot ~= l.mark and visual("creature_marker_set", id, slot, max_scale) then l.mark = slot end
    if not l.tint and not l.mark and not tint and not slot then looks[id] = nil end
  end)
  for id, l in pairs(looks) do
    if l.seen ~= round then looks[id] = nil end   -- gone from this World
  end
end
M._refresh = refresh                            -- for the unit test

local function start_looks()
  if kyubu.side == "server" then return false end   -- Server.exe draws nothing
  if not looks_on then
    looks_on = true
    combat.every(refresh)
  end
  return true
end

function M.on_tint(fn)
  tint_listeners[#tint_listeners + 1] = fn
  return start_looks()
end

function M.on_mark(want, slot_of, max_scale)
  mark_wants[#mark_wants + 1] = { want = want, slot_of = slot_of, max_scale = max_scale }
  return start_looks()
end

-- ---- the walk while an ability runs ----------------------------------------------------------------------------------------
-- The game clears the full-speed bit at walkLockSite only on its mode rule's path; the bit still holds what the frame's input
-- gave it (the slow-walk key and stamina decide it). When a callback wants the full walk, that value is put back at
-- walkLockEndSite, where every path joins, so the World steps after it keep the doubled cap. The penalty site is reached only
-- while lock-on is set and the walk points away from the facing: XMM0 holds the cap's factor (0.5 to 1), made 1 there.

-- After an ability ends the game may lock the walk of the mode that follows for its first 200 ms (its duration is 0); a callback
-- that keeps the walk through that lock asks for this long, with room to spare.
M.WALK_LOCK_AFTER_MS = 400

local walk_wants = {}
local walk_installed = false
local walk_player = 0                           -- the player seen at the last lock site
local walk_keep = 0                             -- the player whose full-speed bit goes back at the end site

local function walk_wanted(p)
  for _, fn in ipairs(walk_wants) do
    local ok, yes = pcall(fn, p)
    if ok and yes then return true end
    if not ok then warn_once("walk:" .. tostring(yes), "a walk callback failed: " .. tostring(yes)) end
  end
  return false
end

local function flags(c) return ffi.cast("uint16_t*", c + C_FLAGS) end

local function on_walk_lock(ctx)
  local p = u32(ctx.edi + GC_PLAYER)
  walk_player = p
  if p ~= 0 and bit.band(flags(p)[0], F_FULL_SPEED) ~= 0 and walk_wanted(p) then walk_keep = p end
end
M._on_walk_lock = on_walk_lock                  -- for the unit test

local function on_walk_end(ctx)
  if walk_keep == 0 then return end
  if walk_keep == u32(ctx.edi + GC_PLAYER) then flags(walk_keep)[0] = bit.bor(flags(walk_keep)[0], F_FULL_SPEED) end
  walk_keep = 0
end
M._on_walk_end = on_walk_end                    -- for the unit test

local function on_walk_penalty(ctx)
  local c = u32(ctx.ebp - EBP_CREATURE)
  if c == 0 or c ~= walk_player or not walk_wanted(c) then return end
  ctx.xmm[0].f32[0] = 1.0
end
M._on_walk_penalty = on_walk_penalty            -- for the unit test

function M.on_walk(fn)
  walk_wants[#walk_wants + 1] = fn
  if walk_installed then return true end
  -- the end site first: the lock site only notes a player that the end site gives the bit back to
  local done = install("cube::GameController::walkLockEndSite", on_walk_end)
  local lock = done and install("cube::GameController::walkLockSite", on_walk_lock)
  walk_installed = lock and true or false
  if walk_installed then install("cube::World::lockOnWalkPenaltySite", on_walk_penalty) end
  return walk_installed
end

-- ---- the AI's first-target scan ------------------------------------------------------------------------------------------
-- A monster with no target scans every creature for the nearest enemy in range (cube::CombatBehavior::update). At
-- cube::CombatBehavior::targetScanSite EBX is the candidate and XMM2 its squared distance; a huge XMM2 puts it out of range, so
-- the scan never picks it.
-- It does not make a monster drop a target it has: that is its threat map (combat.set_threat).

local FAR = 1.0e30
local scan_wants = {}
local scan_installed = false

local function on_scan_site(ctx)
  local c = ctx.ebx
  if c == 0 then return end
  for _, fn in ipairs(scan_wants) do
    local ok, yes = pcall(fn, c)
    if ok and yes then
      ctx.xmm[2].f32[0] = FAR
      return
    end
    if not ok then warn_once("scan:" .. tostring(yes), "a scan callback failed: " .. tostring(yes)) end
  end
end
M._on_scan_site = on_scan_site                  -- for the unit test

-- sites.on_scan(fn): fn(creature) -> true keeps that creature out of every monster's first-target scan.
function M.on_scan(fn)
  scan_wants[#scan_wants + 1] = fn
  if scan_installed then return true end
  scan_installed = install("cube::CombatBehavior::targetScanSite", on_scan_site)
  return scan_installed
end

return M
