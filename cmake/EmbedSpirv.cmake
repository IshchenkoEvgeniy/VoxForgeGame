# cmake -DIN=<x.spv> -DOUT=<x.spv.h> -DNAME=<name> -P EmbedSpirv.cmake
# Turns a SPIR-V binary into a C++ header with an aligned byte array.
file(READ ${IN} bytes HEX)
string(LENGTH "${bytes}" hex_len)
math(EXPR size "${hex_len} / 2")
# 8 bytes per line (CMake regexes have no {n} quantifier, so the pattern repeats the group).
string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," body "${bytes}")
string(REGEX REPLACE "((0x[0-9a-f][0-9a-f],)(0x[0-9a-f][0-9a-f],)(0x[0-9a-f][0-9a-f],)(0x[0-9a-f][0-9a-f],)(0x[0-9a-f][0-9a-f],)(0x[0-9a-f][0-9a-f],)(0x[0-9a-f][0-9a-f],)(0x[0-9a-f][0-9a-f],))"
       "\\1\n    " body "${body}")
file(WRITE ${OUT} "// Generated from ${NAME}.slang by cmake/Shaders.cmake: do not edit.
#pragma once

namespace vf::shaders {
alignas(4) inline constexpr unsigned char k_${NAME}[] = {
    ${body}
};
inline constexpr unsigned k_${NAME}_size = ${size};
} // namespace vf::shaders
")
