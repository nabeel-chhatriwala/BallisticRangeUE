-- Example object script (ASK). Give it to a spawnable:
--   "behaviours": [{"type": "script", "file": "Scripts/examples/hop.lua", "hop": 450}]
-- or at runtime from the console:  lua br.find("steel_drum"):add_script("Scripts/examples/hop.lua")
-- `self` is the object, `params` the behaviour JSON. Units: cm, cm/s, kg, s.

local hops = 0

function on_spawn(reloaded)
  self.data.hops = self.data.hops or 0
end

function on_hit(hit)
  if not self:physics() then return end          -- static objects cannot be pushed
  hops = hops + 1
  self.data.hops = self.data.hops + 1
  local up = params.hop or 450                   -- cm/s straight up
  self:add_vel(br.vec(0, 0, up) + hit.dir * 150)  -- plus a little push along the bullet
  -- returning nothing lets the normal bullet damage / FX happen too (return true = "handled")
end
