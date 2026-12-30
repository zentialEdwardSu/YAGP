local id = tonumber(yagp.host_state("probe"))
local function check()
  for _, win in ipairs(yagp.windows()) do
    if win.id == id then
      assert(not win.minimized and win.client and win.visible_edges.top)
      assert(win.client.w == 140 and win.client.h == 80)
      assert(win.client.x == tonumber(yagp.host_state("x")))
      assert(win.outer.w > 0 and win.outer.h > 0)
      assert(yagp.save_state("geometry", "seen"))
      return
    end
  end
end
yagp.on("windows_changed", check)
