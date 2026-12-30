assert(yagp.host_state("build.status") == "running")
local t = yagp.local_time()
assert(t.month >= 1 and t.month <= 12 and t.hour >= 0 and t.hour < 24)
assert(type(yagp.media().available) == "boolean")
local peak = yagp.audio_peak()
assert(peak == nil or (peak >= 0 and peak <= 1))
for _, w in ipairs(yagp.windows()) do
  if not w.minimized then
    assert(w.outer.w > 0 and w.outer.h > 0)
    if w.client then assert(w.client.w >= 0) end
    for _, span in ipairs(w.visible_edges.top) do
      assert(w.outer.x <= span.first and span.first < span.last)
      assert(span.last <= w.outer.x + w.outer.w)
    end
  end
end
if yagp.clip_info("main") then assert(yagp.clip("walk", "walk.gif")) end
yagp.on("host", function(e)
  assert(e.name == "build.finished" and e.data == "ok")
  assert(yagp.host_state("build.status") == "finished")
  assert(yagp.load_state("count") == "previous")
  assert(yagp.save_state("count", "next"))
end)
