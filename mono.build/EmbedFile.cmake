# Writes one file into a C++ source as a byte array, for a program that ships
# without the file beside it. Run as a script:
#   cmake -DINPUT=... -DOUTPUT=... -DHEADER=<declaring header> -DNAMESPACE=... -DSYMBOL=... -P EmbedFile.cmake
#
# The header declares `extern const unsigned char SYMBOL[];` and
# `extern const std::size_t SYMBOL_SIZE;`.
file(READ "${INPUT}" bytes HEX)
string(LENGTH "${bytes}" digits)
math(EXPR size "${digits} / 2")
# An array rather than a string, because MSVC refuses a literal over 64 KB.
string(REGEX REPLACE "(................................)" "\\1\n" bytes "${bytes}")
string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," bytes "${bytes}")
file(WRITE "${OUTPUT}"
	"#include <${HEADER}>\n\nnamespace ${NAMESPACE} {\n"
	"\tconst unsigned char ${SYMBOL}[] = {\n${bytes}\n};\n"
	"\tconst std::size_t ${SYMBOL}_SIZE = ${size};\n}\n")
