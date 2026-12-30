-- Bound recursion on a broken engine. The host checks the number of entries.
if yagp.save_state("entered", tostring(yagp.id)) then
  yagp.hide()
  yagp.show()
end
assert(yagp.clip("walk", "walk.gif"))
yagp.play("walk")
yagp.set_clickthrough(true)
