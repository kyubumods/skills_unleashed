-- skills_unleashed.lib.sound: the mod's own sounds, the .wav files of assets/sounds/ (Kyubu serves them by file name), played
-- with sound_play, which applies the player's sound option.
-- A sound has no place: play() is heard at the volume asked for, as the player's own. A sound of something in the world (another
-- player's ability, a burst away from the player) goes through play_at(), which makes it quieter with its distance from the
-- local player (sound_play's own place would fade from the camera) and silent from RANGE on.
local M = {}

local warned = {}
local function warn_once(key, text)
  if warned[key] then return end
  warned[key] = true
  if kyubu and kyubu.warn then kyubu.warn("skills_unleashed: sound: " .. text) end
end

-- Plays the mod's sound `name` (a file of assets/sounds/) at `volume` (1 is the file as it is; default 1) and `pitch`
-- (default 1). Returns true when it played, else false and the reason (logged once per name).
function M.play(name, volume, pitch)
  local g = kyubu and kyubu.game
  if not (g and g.sound_play) then return false, "no sound_play" end
  local ok, why = g.sound_play(name, { volume = volume or 1, pitch = pitch or 1 })
  if not ok then
    warn_once("play:" .. tostring(name), tostring(name) .. ": " .. tostring(why))
    return false, why
  end
  return true
end

M.RANGE = 40.0                    -- blocks: a placed sound is silent from here on

-- The share of the volume heard `d` blocks away: 1 at the listener, falling in a straight line to 0 at `range` (default RANGE).
function M.fade(d, range)
  local f = 1 - d / (range or M.RANGE)
  if f < 0 then return 0 end
  return f
end

-- Plays `name` from `at` ({x, y, z}, blocks) as heard at `ear` ({x, y, z}: the local player), quieter with the distance. Without
-- `ear` it is played as the player's own. Returns what play() returns, or false and "far" when nothing would be heard.
function M.play_at(name, volume, at, ear, pitch, range)
  local v = volume or 1
  if ear then
    local dx, dy, dz = at.x - ear.x, at.y - ear.y, at.z - ear.z
    v = v * M.fade(math.sqrt(dx * dx + dy * dy + dz * dz), range)
  end
  if v <= 0 then return false, "far" end
  return M.play(name, v, pitch)
end

return M
