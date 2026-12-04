# cmake -DIN=<file> -DOUT=<x.h> -DNAME=<name> -DNAMESPACE=<ns> -P EmbedBinary.cmake
# Turns any binary file (fonts, icons) into a C++ header with a byte array.
file(READ ${IN} bytes HEX)
string(LENGTH "${bytes}" hex_len)
math(EXPR size "${hex_len} / 2")
string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," body "${bytes}")
# 16 bytes per line (CMake regexes have no {n} quantifier, so the pattern repeats the group).
set(byte "0x[0-9a-f][0-9a-f],")
string(REGEX REPLACE "(${byte}${byte}${byte}${byte}${byte}${byte}${byte}${byte}${byte}${byte}${byte}${byte}${byte}${byte}${byte}${byte})"
       "\\1\n" body "${body}")
get_filename_component(file_name ${IN} NAME)
file(WRITE ${OUT} "// Generated from ${file_name} by cmake/EmbedBinary.cmake: do not edit.
#pragma once

namespace ${NAMESPACE} {
alignas(4) inline constexpr unsigned char k_${NAME}[] = {
${body}
};
inline constexpr unsigned k_${NAME}_size = ${size};
} // namespace ${NAMESPACE}
")
