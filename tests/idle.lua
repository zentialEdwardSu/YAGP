-- No update() and no animation deadline. Contact changes must still wake the engine.
yagp.set_pos(200, 180)
yagp.on("collide", function() assert(yagp.save_state("contact", "begin")) end)
yagp.on("separate", function() assert(yagp.save_state("contact", "end")) end)
