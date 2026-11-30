-- skills_unleashed.lib.shadow: the local player drawn again elsewhere, tinted, see-through and in another pose: the Assassin's shadow
-- clones and their afterimages. Each shadow is a creature_copy_set copy: the game draws the creature once more, so it carries the
-- player's looks and items and passes through walls, and nothing but the picture exists. A shadow may be of another creature
-- (`owner`, its address): a bystander draws another player's clones on that player's own model. Client only; nothing is sent.
-- The loader draws at most 64 copies, all mods together.
--
--   shadow.install()                          true when the loader has the call
--   shadow.set_player(addr)                   the local player (each World step)
--   shadow.set_pose(mode, time_ms)            the default pose: the ability number whose clip the shadows wear, and the clip time
--   shadow.set_color(r, g, b)                 the colour multiplies: black is a black silhouette
--   shadow.show(key, pos, yaw, opacity, mode, time_ms, owner)   pos {x, y, z} blocks (the middle of the body), yaw degrees,
--                                             opacity 0..1; mode and time_ms (optional) the shadow's own pose, else the default;
--                                             owner (optional) the creature drawn again, else the local player
--   shadow.hide(key), shadow.clear()
local combat = require("skills_unleashed.lib.combat")
local units = require("skills_unleashed.lib.units")

local M = {}

local shadows = {}                        -- key -> { id (the loader's copy), of (the creature id it copies) }
local count = 0
local player = 0
local pose_mode, pose_ms = nil, 0
local colour = { 0, 0, 0 }

local warned = {}
local function warn_once(key, text)
  if warned[key] then return end
  warned[key] = true
  if kyubu and kyubu.warn then kyubu.warn("skills_unleashed: shadow: " .. text) end
end

function M.install()
  local g = kyubu and kyubu.game
  if g and g.creature_find and g.creature_copy_set and g.creature_copy_remove then return true end
  warn_once("calls", "this Kyubu has no creature_copy_set: no shadows")
  return false
end

function M.set_player(addr) player = addr or 0 end
function M.set_pose(mode, time_ms) pose_mode, pose_ms = mode, time_ms or 0 end
function M.set_color(r, g, b) colour = { r, g, b } end

local function drop(s)
  if s.id then kyubu.game.creature_copy_remove(s.id) end   -- already gone with its creature or World: nothing to say
  s.id = nil
end

function M.show(key, pos, yaw, opacity, mode, time_ms, owner)
  local s = shadows[key]
  if not s then
    s = {}
    shadows[key] = s
    count = count + 1
  end
  local c = (owner and owner ~= 0) and owner or player
  if c == 0 then return drop(s) end
  local g = kyubu.game
  if not g.creature_copy_set then return end
  local of = combat.id(c)
  local h = g.creature_find(of)
  if not h then return drop(s) end
  local m = mode or pose_mode
  local ms = time_ms and math.floor(time_ms + 0.5) or pose_ms
  local look = { pos = { pos.x * units.BLOCK, pos.y * units.BLOCK, pos.z * units.BLOCK }, yaw = yaw, color = colour,
    opacity = math.max(0, math.min(1, opacity)), mode = m or -1, mode_ms = m and math.max(0, ms) or 0 }
  local id, err = g.creature_copy_set(h, look, s.id)
  if not id and s.id then id, err = g.creature_copy_set(h, look) end   -- the old copy went with its creature or World
  s.id, s.of = id, of
  if not id then warn_once("set:" .. tostring(err), "a shadow was refused: " .. tostring(err)) end
end

function M.hide(key)
  local s = shadows[key]
  if not s then return end
  drop(s)
  shadows[key] = nil
  count = count - 1
end

function M.clear()
  for _, s in pairs(shadows) do drop(s) end
  shadows, count = {}, 0
end

function M.count() return count end

return M
