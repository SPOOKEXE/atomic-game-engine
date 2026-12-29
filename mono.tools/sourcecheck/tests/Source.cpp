#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <sourcecheck/Source.hpp>
#include <string>
#include <string_view>
#include <vector>

TEST_SUITE_ID("tools.sourcecheck.source")

using sourcecheck::Crossings;
using sourcecheck::Enums;
using sourcecheck::Includes;
using sourcecheck::Member;
using sourcecheck::Parse;
using sourcecheck::Record;
using sourcecheck::Records;
using sourcecheck::Strip;
using sourcecheck::Waivers;

namespace {

	const Record *Find(const std::vector<Record> &records, std::string_view name) {
		for (const Record &record : records) {
			if (record.Name == name) {
				return &record;
			}
		}
		return nullptr;
	}

	const Member *Field(const Record &record, std::string_view name) {
		for (const Member &member : record.Members) {
			if (member.Name == name) {
				return &member;
			}
		}
		return nullptr;
	}
}

TEST_CASE("Strip keeps every offset and leaves raw strings alone", "[sourcecheck]") {
	const std::string source = "int A; // a comment\nint B;\n";
	const std::string stripped = Strip(source);

	REQUIRE(stripped.size() == source.size());
	CHECK(stripped.find("comment") == std::string::npos);
	// The offset of `int B` has to be the same in both, or every line number
	// this tool reports is the line number of something else.
	CHECK(stripped.find("int B") == source.find("int B"));

	// The quote that parts the digits of a number opens no character, and what looks like it does.
	const std::string apart = Strip("int C = 1'000 + 0xAB'CD; char D = 'x', E = u8'y'; int F;");
	CHECK(apart.find("1'000 + 0xAB'CD;") != std::string::npos);
	CHECK(apart.find('x', apart.find("char")) == std::string::npos);
	CHECK(apart.find('y') == std::string::npos);
	CHECK(apart.find("int F;") != std::string::npos);

	// The failure this catches is a shader embedded in a `.cpp`: a `}` inside
	// one would close a record the scanner is still reading, and every
	// declaration after it would land in the wrong scope.
	const std::string raw = "struct A { const char *S = R\"(} // not a comment)\"; int X; };";
	const std::vector<Record> records = Records(Strip(raw));
	REQUIRE(records.size() == 1);
	CHECK(Field(records[0], "X") != nullptr);
}

TEST_CASE("Records reads members, namespaces and nesting", "[sourcecheck]") {
	const std::string source = R"CPP(
namespace engine::world {

	struct Envelope {
		core::Name Key;
		std::vector<std::byte> Payload;

		struct Inner {
			int Deep = 0;
		};
	};
}
)CPP";
	const std::vector<Record> records = Records(Strip(source));

	const Record *envelope = Find(records, "Envelope");
	REQUIRE(envelope != nullptr);
	CHECK(envelope->Namespace == "engine::world");
	CHECK(envelope->Enclosing.empty());
	// The nested record contributes itself, not its members.
	CHECK(envelope->Members.size() == 2);
	REQUIRE(Field(*envelope, "Key") != nullptr);
	CHECK(Field(*envelope, "Key")->Type == "core::Name");
	CHECK(Field(*envelope, "Payload")->Type == "std::vector<std::byte>");

	const Record *inner = Find(records, "Inner");
	REQUIRE(inner != nullptr);
	CHECK(inner->Enclosing == "Envelope");
}

TEST_CASE("Records tells behaviour from an argument list", "[sourcecheck]") {
	// The ECS-copy rule turns entirely on this answer, so it is the one thing
	// in this file worth several cases.
	const std::string source = R"CPP(
struct Request {
	int Count = 0;
};

struct Defaulted {
	int Count = Compute();
};

class Object {
  public:
	void Step();

  private:
	int Count = 0;
};

struct Constructed {
	explicit Constructed(int count);
	int Count = 0;
};
)CPP";
	const std::vector<Record> records = Records(Strip(source));

	REQUIRE(Find(records, "Request") != nullptr);
	CHECK_FALSE(Find(records, "Request")->HasBehaviour);
	// An initialiser that calls something is still data.
	CHECK_FALSE(Find(records, "Defaulted")->HasBehaviour);
	CHECK(Find(records, "Object")->HasBehaviour);
	CHECK(Find(records, "Constructed")->HasBehaviour);
	// An access specifier has no `;` after it, so it arrives glued to the
	// declaration below it and has to be taken off the type.
	REQUIRE(Field(*Find(records, "Object"), "Count") != nullptr);
	CHECK(Field(*Find(records, "Object"), "Count")->Type == "int");
}

TEST_CASE("Records reads neither an enumeration nor a forward declaration", "[sourcecheck]") {
	// `enum class X : uint8_t { A, B }` looks exactly like a record with a base
	// list, and reading it as one mints a member out of its last enumerator.
	const std::string source = "namespace n { enum class Kind : uint8_t { First, Second }; }";
	CHECK(Find(Records(Strip(source)), "Kind") == nullptr);

	const std::vector<sourcecheck::Enumeration> enums = Enums(Strip(source));
	REQUIRE(enums.size() == 1);
	CHECK(enums[0].Name == "Kind");
	CHECK(enums[0].Namespace == "n");

	const std::vector<Record> records =
		Records(Strip("struct Later; class Other; struct Real { int X = 0; };"));
	REQUIRE(records.size() == 1);
	CHECK(records[0].Name == "Real");
}

TEST_CASE("Includes reads both delimiters", "[sourcecheck]") {
	const std::string source = "#include <engine/core/Name.hpp>\n#include \"Local.hpp\"\n";
	const std::vector<std::string> found = Includes(source);
	REQUIRE(found.size() == 2);
	CHECK(found[0] == "engine/core/Name.hpp");
	// A quoted include is a string literal, so it survives only because
	// `Includes` reads the original text rather than the stripped one.
	CHECK(found[1] == "Local.hpp");
}

TEST_CASE("Waiver and crossing markers cover the declaration below them", "[sourcecheck]") {
	const std::vector<sourcecheck::Waiver> inside = Waivers(
		"struct A {\n"
		"\t// arch-waiver ecs-copy: the reason, which is what makes it count.\n"
		"\tint X = 0;\n"
		"};\n"
	);
	REQUIRE(inside.size() == 1);
	CHECK(inside[0].Rule == "ecs-copy");
	CHECK(inside[0].Reason == "the reason, which is what makes it count.");
	CHECK(inside[0].Line == 2);
	CHECK(inside[0].Covers == 3);

	// A waiver reaches past the rest of its own comment block, and carries the
	// whole reason. Half a reason in a build log is the half that reads like
	// an excuse.
	const std::vector<sourcecheck::Waiver> block = Waivers(
		"// arch-waiver world-pointer: the first line of a reason,\n"
		"// and the second line of the same one.\n"
		"struct A {\n"
		"};\n"
	);
	REQUIRE(block.size() == 1);
	CHECK(block[0].Covers == 3);
	CHECK(block[0].Reason == "the first line of a reason, and the second line of the same one.");

	const std::vector<size_t> crossings = Crossings(
		"// arch-crossing - what leaves a world.\n"
		"struct Envelope {\n"
		"};\n"
	);
	REQUIRE(crossings.size() == 1);
	CHECK(crossings[0] == 2);

	// A marker is only a marker when the comment starts with it. This keeps
	// the tool's own prose about `// arch-waiver` and its help text, which
	// prints an example, from being read as markers by a scan of the
	// repository that contains them.
	const std::string prose = "// Written `// arch-waiver ecs-copy: a reason` above the declaration.\n"
							  "const char *Help = \"  // arch-crossing\";\n"
							  "struct A {\n"
							  "};\n";
	CHECK(Waivers(prose).empty());
	CHECK(Crossings(prose).empty());
}

TEST_CASE("Parse fills a file in one pass", "[sourcecheck]") {
	const sourcecheck::File file = Parse(
		"alpha/include/alpha/A.hpp",
		"#include <beta/B.hpp>\n"
		"// arch-crossing\n"
		"struct A { int X = 0; };\n"
	);
	CHECK(file.Path == "alpha/include/alpha/A.hpp");
	REQUIRE(file.Includes.size() == 1);
	REQUIRE(file.Records.size() == 1);
	REQUIRE(file.Crossings.size() == 1);
	CHECK(file.Crossings[0] == file.Records[0].Line);
}

TEST_CASE("Internals reads the definitions a file keeps to itself", "[sourcecheck]") {
	const std::string text = Strip(R"CPP(
#define HELPER(name) \
	int name(int x) { return x; }
namespace engine::scene {
	namespace {
		constexpr uint64_t LIMIT = (uint64_t{1} << 53) - 1;
		constexpr Vec ORIGIN{0, 0};
		struct Cell { int Width = 0; };
		enum class Mode : uint8_t { A, B };
		using Rows = std::vector<Cell>;
		bool Finite(const Vec &value, float scale = 1.0f) {
			int local = 0;
			return local == 0;
		}
		template <typename T> T Pick(T a, T b) { return a; }
		void Declared(int);
		struct Forward;
	}

	static int Counter = 0;
	static void Reset() {}
	int Public(int value) { return value; }
	void Owner::Method() {}
}
)CPP");
	const std::vector<sourcecheck::Internal> found = sourcecheck::Internals(text);

	std::vector<std::string> names;
	for (const sourcecheck::Internal &name : found) {
		CHECK(name.Namespace == "engine::scene");
		names.push_back(name.Name);
	}
	CHECK(
		names == std::vector<std::string>{
					 "LIMIT", "ORIGIN", "Cell", "Mode", "Rows", "Finite", "Pick", "Counter", "Reset"
				 }
	);

	const auto shape = [&found](std::string_view name) {
		for (const sourcecheck::Internal &internal : found) {
			if (internal.Name == name) {
				return internal.Shape;
			}
		}
		return std::string("missing");
	};
	// Names and defaults drop out, so a renamed parameter is still the same signature.
	CHECK(shape("Finite") == "constVec&,float");
	CHECK(shape("Pick") == "template T,T");
	CHECK(shape("Rows") == "std::vector<Cell>");
	CHECK(found[5].Line == 11);
}

TEST_CASE("NoUnitySources reads the list up to the next keyword", "[sourcecheck]") {
	CHECK(
		sourcecheck::NoUnitySources(
			"mono_add_library(script\n"
			"\tDEPS a b\n"
			"\tNO_UNITY\n"
			"\t\tsrc/A.cpp # kernel\n"
			"\t\tsrc/B.cpp\n"
			"\tVENDOR c\n)\n"
		) == std::vector<std::string>{"src/A.cpp", "src/B.cpp"}
	);
	CHECK(sourcecheck::NoUnitySources("mono_add_library(core)\n").empty());
	// A source with compile settings of its own is out too, and one with another property is not.
	CHECK(
		sourcecheck::NoUnitySources(
			"mono_add_library(scene)\n"
			"set(same_bits "
			"\"${CMAKE_CURRENT_SOURCE_DIR}/src/A.cpp\"\n\t\"${CMAKE_CURRENT_SOURCE_DIR}/src/B.cpp\")\n"
			"if(MSVC)\n\tset_source_files_properties(${same_bits} PROPERTIES COMPILE_OPTIONS "
			"\"/fp:precise\")\n"
			"else()\n\tset_source_files_properties(${same_bits} PROPERTIES COMPILE_OPTIONS "
			"\"-ffp-contract=off\")\nendif()\n"
			"set_source_files_properties(src/C.cpp PROPERTIES SKIP_UNITY_BUILD_INCLUSION ON)\n"
			"set_source_files_properties(src/D.cpp PROPERTIES HEADER_FILE_ONLY ON)\n"
		) == std::vector<std::string>{"src/A.cpp", "src/B.cpp", "src/C.cpp"}
	);
}
