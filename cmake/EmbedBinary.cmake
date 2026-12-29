# Turns a binary file into a C++ source with its bytes: cmake -DIN=<file> -DOUT=<cpp> -DNAME=<symbol> -P EmbedBinary.cmake
# Defines rm::<NAME>[] and rm::<NAME>Size.
file(READ "${IN}" hex HEX)
string(LENGTH "${hex}" len)
math(EXPR size "${len} / 2")
string(REGEX REPLACE "(................................................................)" "\\1\n" hex "${hex}")
string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," body "${hex}")
file(WRITE "${OUT}" "// Generated from ${IN} (do not edit).\n#include <cstddef>\nnamespace rm {\nextern const unsigned char ${NAME}[] = {\n${body}\n};\nextern const size_t ${NAME}Size = ${size};\n}\n")
