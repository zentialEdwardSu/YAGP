-- Edit these values and reload the script from the tray.
local speed, walk_seconds, rest_seconds = 125, 6, 4
local use_windows = true
local direction = yagp.load_state("direction") == "left" and -1 or 1
local target, watcher

assert(yagp.clip("walk", "walk.gif"))
assert(yagp.clip("sit", "sit.gif"))

-- The visible feet can be offset from the image's lower edge.
local function place(x, floor, left, right)
  local dx, dy, w, h = yagp.hitbox()
  x = math.max(left - dx, math.min(right - dx - w, x))
  yagp.set_pos(x, floor - dy - h)
end

local function ground()
  local r = yagp.monitor().work
  place(yagp.pos(), r.y + r.h, r.x, r.x + r.w)
end

local function step(dt)
  local r = yagp.monitor().work
  local dx, _, w = yagp.hitbox()
  local x = yagp.pos() + direction * speed * dt
  if x + dx <= r.x then direction = 1
  elseif x + dx + w >= r.x + r.w then direction = -1 end
  yagp.set_flip(direction < 0)
  place(x, r.y + r.h, r.x, r.x + r.w)
end

-- During a rest, follow one visible edge. Stay on the ground if it disappears.
local function perch()
  local r = yagp.monitor().work
  local dx, _, width, height = yagp.hitbox()
  for _, win in ipairs(yagp.windows()) do
    if not win.minimized and (not target or (target.id == win.id and target.pid == win.pid)) then
      local y = win.outer.y
      if y >= r.y + height and y <= r.y + r.h then
        for _, edge in ipairs(win.visible_edges.top) do
          local left = math.max(edge.first, r.x)
          local right = math.min(edge.last, r.x + r.w)
          if right - left >= width then
            target = win
            place(left + (right - left - width) / 2 - dx, y, left, right)
            return
          end
        end
      end
    end
  end
  if watcher then yagp.off(watcher) end
  target, watcher = nil, nil
  ground()
end

local walk
local function rest()
  update = nil
  yagp.play("sit", {loop = false})
  yagp.save_state("direction", direction < 0 and "left" or "right")
  if use_windows then
    watcher = yagp.on("windows_changed", perch)
    perch()
  else
    ground()
  end
  yagp.after(rest_seconds, walk)
end

walk = function()
  if watcher then yagp.off(watcher) end
  watcher, target = nil, nil
  yagp.play("walk")
  yagp.set_flip(direction < 0)
  ground()
  update = step
  yagp.after(walk_seconds, rest)
end

on_screens_changed = function()
  if target then perch() else ground() end
end
on_moved = on_screens_changed
yagp.on("host", function(e)
  if e.name == "build.finished" and yagp.host_state("build.status") == "finished" then
    direction = -direction
  end
end)
walk()
