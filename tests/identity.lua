assert(yagp.save_state("runtime", tostring(yagp.id)))
local previous = yagp.load_state("name")
if previous then assert(previous == yagp.name) end
assert(yagp.save_state("name", yagp.name))
