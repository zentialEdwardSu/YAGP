# Static embedders need no .rc in their executable. Keep one source for
# embedded Lua and the presets that the CLI can export for editing.
set(header "#pragma once\n#include <string.h>\n")
set(body "static const char *builtin_script(const char *name, size_t *len)\n{\n")
foreach(preset patrol wander bounce follow flee look)
    set(path "${CMAKE_CURRENT_SOURCE_DIR}/scripts/${preset}.lua")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${path}")
    file(READ "${path}" bytes HEX)
    string(REGEX REPLACE "(..)" "0x\\1," bytes "${bytes}")
    string(APPEND header "static const unsigned char src_${preset}[] = {${bytes}0};\n")
    string(APPEND body "    if (!strcmp(name,\"${preset}.lua\")) { *len=sizeof(src_${preset})-1; return (const char *)src_${preset}; }\n")
endforeach()
file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/builtin_scripts.h" CONTENT "${header}${body}    return NULL;\n}\n" @ONLY)
