-- (W12 SWEEP: written by the in-game Claude in the 17:48 sweep test ask "revive all humans" on the fixed Lua API: keeps the
-- mode tag so a mode switch / key H does not double the people; replaces the 11:20 one-off that turned everyone 180 deg.)
-- Revive every spawned person: replace each one with a fresh, unhurt copy on the same spot,
-- facing the player. Other objects (melons, tables, targets) are left alone.
local ids = {"human_m01", "human_m02", "human_m03", "human_m04", "human_f01", "human_f02", "human_f03"}
local p = br.player()
local todo = {}
for _, id in ipairs(ids) do
  for _, o in ipairs(br.objects(id)) do
    if o:valid() then
      local pos = o:pos()
      local d = p.pos - pos
      todo[#todo + 1] = {obj = o, id = id, pos = pos, yaw = math.deg(math.atan(d.y, d.x)), mode = o:has_tag("BRModeProp")}
    end
  end
end
for _, t in ipairs(todo) do br.despawn(t.obj) end
local n = 0
for _, t in ipairs(todo) do
  local tags = {"BRHuman"}
  if t.mode then tags[#tags + 1] = "BRModeProp" end
  local o, err = br.spawn(t.id, {pos = t.pos, yaw = t.yaw, tags = tags})
  if o then n = n + 1 else print("spawn failed", t.id, err) end
end
print("revived", n, "of", #todo)
