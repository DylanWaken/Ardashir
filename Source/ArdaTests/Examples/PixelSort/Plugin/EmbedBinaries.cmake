file(READ "${INPUT}" Hex HEX)
string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," Bytes "${Hex}")
file(WRITE "${OUTPUT}" "static constexpr uint8_t ${SYMBOL}[] = {${Bytes}};\n")
