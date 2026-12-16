# Writes script files into a C++ source as a table of {file, source} rows, for
# scripts the engine ships inside its binaries. Run as a script:
#   cmake -DSOURCE_DIR=... -DOUTPUT=... -DHEADER=... -DNAMESPACE=... -DFUNCTION=...
#         -DFILES="a.luau|b/c.luau" -P EmbedScripts.cmake
# FILES are relative to SOURCE_DIR and written in the order given. HEADER
# declares `FUNCTION` returning `std::span<const ROW>`, where ROW is an aggregate
# of those two and is `EmbeddedScriptFile` unless `-DROW=` says otherwise.

if(NOT ROW)
	set(ROW EmbeddedScriptFile)
endif()

string(REPLACE "|" ";" files "${FILES}")
set(rows "")
set(count 0)
foreach(file IN LISTS files)
	file(READ "${SOURCE_DIR}/${file}" body)
	# A compiler may refuse a literal over 16 KB, so the text is several adjacent ones.
	string(LENGTH "${body}" length)
	string(APPEND rows "\t\t\t{\"${file}\",\n")
	if(length EQUAL 0)
		string(APPEND rows "\t\t\t \"\"")
	endif()
	set(at 0)
	while(at LESS length)
		string(SUBSTRING "${body}" ${at} 8000 part)
		string(APPEND rows "R\"~script~(${part})~script~\"\n")
		math(EXPR at "${at} + 8000")
	endwhile()
	string(APPEND rows "\t\t\t},\n")
	math(EXPR count "${count} + 1")
endforeach()

set(generated "#include <${HEADER}>\n\n#include <array>\n\nnamespace ${NAMESPACE} {\n")
string(APPEND generated "\tstd::span<const ${ROW}> ${FUNCTION}() {\n")
string(APPEND generated "\t\tstatic constexpr std::array<${ROW}, ${count}> FILES{{\n${rows}\t\t}};\n")
string(APPEND generated "\t\treturn FILES;\n\t}\n}\n")

file(WRITE "${OUTPUT}" "${generated}")
