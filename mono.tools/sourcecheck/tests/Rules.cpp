#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <sourcecheck/Rules.hpp>
#include <sourcecheck/Source.hpp>
#include <string>
#include <string_view>
#include <vector>

TEST_SUITE_ID("tools.sourcecheck.rules")

using sourcecheck::CheckEcsCopy;
using sourcecheck::CheckNameId;
using sourcecheck::CheckPublicHeader;
using sourcecheck::CheckWorldPointer;
using sourcecheck::Finding;
using sourcecheck::State;
using sourcecheck::Tree;

namespace {

	// A tree assembled in memory, so a rule can be exercised without a directory
	// on disk. `tests/fixtures/` is the other half: this decides what a rule
	// says, and those decide that the program around it still reaches the rule.
	struct Builder {
		Tree Result;

		// `path` is `<module>/include/<module>/<name>` for a public header and
		// anything else for a private one.
		Builder &Add(std::string_view path, std::string_view text) {
			sourcecheck::File file = sourcecheck::Parse(path, text);
			const size_t slash = file.Path.find('/');
			file.ModuleDir = file.Path.substr(0, slash);
			file.Module = file.ModuleDir;
			const std::string prefix = file.ModuleDir + "/include/";
			if (file.Path.starts_with(prefix)) {
				file.IncludePath = file.Path.substr(prefix.size());
			}
			Result.Files.push_back(std::move(file));
			return *this;
		}
	};

	bool Mentions(const std::vector<Finding> &findings, std::string_view text) {
		for (const Finding &finding : findings) {
			if (finding.Message.find(text) != std::string::npos) {
				return true;
			}
		}
		return false;
	}

	constexpr std::string_view COMPONENT = R"CPP(
namespace alpha {
	enum class Stance : uint8_t { Standing, Crouched };

	struct Health {
		float Current = 100.0f;
		Stance Posture = Stance::Standing;
	};
}
)CPP";

	constexpr std::string_view REGISTER = R"CPP(
#include <alpha/Health.hpp>
namespace alpha {
	inline void RegisterAlpha() {
		engine::ecs::Components::Register<Health>("alpha.Health");
	}
}
)CPP";

	Builder WithComponent() {
		Builder builder;
		builder.Add("alpha/include/alpha/Health.hpp", COMPONENT);
		builder.Add("alpha/src/Register.hpp", REGISTER);
		return builder;
	}
}

TEST_CASE("A long-lived object holding a component is a copy", "[sourcecheck]") {
	Builder builder = WithComponent();
	builder.Add("beta/include/beta/Panel.hpp", R"CPP(
#include <alpha/Health.hpp>
namespace beta {
	class Panel {
	  public:
		void Draw();
	  private:
		alpha::Health Bar;
	};
}
)CPP");

	const std::vector<Finding> findings = CheckEcsCopy(builder.Result);
	REQUIRE(findings.size() == 1);
	CHECK(findings[0].Status == State::Open);
	CHECK(Mentions(findings, "`Health` is a registered component"));
}

TEST_CASE("An argument list holding a component is not a copy", "[sourcecheck]") {
	// The discriminator the whole rule turns on. `render::View` carries a
	// camera because a draw call needs one, and a value passed to a call is not
	// a second authority for it.
	Builder builder = WithComponent();
	builder.Add("beta/include/beta/Request.hpp", R"CPP(
#include <alpha/Health.hpp>
namespace beta {
	struct DrawRequest {
		alpha::Health Snapshot;
	};
}
)CPP");

	CHECK(CheckEcsCopy(builder.Result).empty());
}

TEST_CASE("A component's companion enumeration is the same fact", "[sourcecheck]") {
	// `docs/retired/ARCH_REVIEW.md` A4 in miniature: the copy was the enumeration a
	// component declares a field with, not the component, so a rule matching
	// whole components would have missed the instance it was written from.
	Builder builder = WithComponent();
	builder.Add("beta/include/beta/Panel.hpp", R"CPP(
#include <alpha/Health.hpp>
namespace beta {
	class Panel {
	  public:
		void Draw();
	  private:
		alpha::Stance Posture = alpha::Stance::Standing;
	};
}
)CPP");

	CHECK(Mentions(CheckEcsCopy(builder.Result), "declares its own field with"));
}

TEST_CASE("An unqualified name matches only inside its own module", "[sourcecheck]") {
	// There are four unrelated structs named `Entry` in this repository. Before
	// the qualification rule this check reported eighteen findings and twelve of
	// them were two modules sharing a common noun.
	Builder builder = WithComponent();
	builder.Add("beta/include/beta/Panel.hpp", R"CPP(
namespace beta {
	struct Health {
		int Unrelated = 0;
	};

	class Panel {
	  public:
		void Draw();
	  private:
		Health Bar;
	};
}
)CPP");

	CHECK(CheckEcsCopy(builder.Result).empty());
}

TEST_CASE("A waiver needs a reason to count", "[sourcecheck]") {
	Builder waived = WithComponent();
	waived.Add("beta/include/beta/Panel.hpp", R"CPP(
#include <alpha/Health.hpp>
namespace beta {
	class Panel {
	  public:
		void Draw();
	  private:
		// arch-waiver ecs-copy: a reason, which is what makes it count.
		alpha::Health Bar;
	};
}
)CPP");
	const std::vector<Finding> honoured = CheckEcsCopy(waived.Result);
	REQUIRE(honoured.size() == 1);
	CHECK(honoured[0].Status == State::Waived);
	CHECK(honoured[0].Reason == "a reason, which is what makes it count.");

	Builder bare = WithComponent();
	bare.Add("beta/include/beta/Panel.hpp", R"CPP(
#include <alpha/Health.hpp>
namespace beta {
	class Panel {
	  public:
		void Draw();
	  private:
		// arch-waiver ecs-copy:
		alpha::Health Bar;
	};
}
)CPP");
	const std::vector<Finding> refused = CheckEcsCopy(bare.Result);
	REQUIRE(refused.size() == 1);
	CHECK(refused[0].Status == State::Open);
	CHECK(Mentions(refused, "no reason after the colon"));
}

TEST_CASE("A known violation is reported and does not gate", "[sourcecheck]") {
	// The third state, and the reason it exists: a violation somebody cannot fix
	// this afternoon must stay in front of whoever reads the output rather than
	// disappearing into the waived count.
	Builder builder = WithComponent();
	builder.Add("beta/include/beta/Panel.hpp", R"CPP(
#include <alpha/Health.hpp>
namespace beta {
	class Panel {
	  public:
		void Draw();
	  private:
		// arch-waiver ecs-copy: known violation - the fix needs a decision
		// about which world owns this, which is not this change.
		alpha::Health Bar;
	};
}
)CPP");
	const std::vector<Finding> findings = CheckEcsCopy(builder.Result);
	REQUIRE(findings.size() == 1);
	CHECK(findings[0].Status == State::Known);
}

TEST_CASE("A crossing type's pointers and views are found through its fields", "[sourcecheck]") {
	Builder nested;
	nested.Add("world/include/world/Bus.hpp", R"CPP(
namespace world {
	struct Payload {
		const uint8_t *Bytes = nullptr;
	};

	// arch-crossing
	struct Envelope {
		Payload Body;
	};
}
)CPP");
	const std::vector<Finding> pointer = CheckWorldPointer(nested.Result);
	REQUIRE(pointer.size() == 1);
	CHECK(Mentions(pointer, "Envelope::Body::Bytes is a pointer"));

	// A view is a pointer with a nicer name; an owning vector is not.
	Builder view;
	view.Add("world/include/world/Bus.hpp", R"CPP(
namespace world {
	// arch-crossing
	struct Envelope {
		std::span<const uint8_t> Bytes;
		std::vector<uint8_t> Copy;
	};
}
)CPP");
	const std::vector<Finding> span = CheckWorldPointer(view.Result);
	REQUIRE(span.size() == 1);
	CHECK(Mentions(span, "std::span"));

	// Said out loud because it is the rule's limit: an unmarked type that
	// starts crossing is invisible here, which is why the marker sits beside
	// the paragraph in `world/Bus.hpp` that already claims the same thing.
	Builder unmarked;
	unmarked.Add("world/include/world/Bus.hpp", R"CPP(
namespace world {
	struct Envelope {
		const uint8_t *Bytes = nullptr;
	};
}
)CPP");
	CHECK(CheckWorldPointer(unmarked.Result).empty());
}

TEST_CASE(
	"An id reaching a writer is a name that will not survive, unlike the sanctioned paths", "[sourcecheck]"
) {
	Builder builder;
	builder.Add("codec/src/Write.hpp", "void W() { writer.WriteUInt32(name.Id()); }");
	CHECK(Mentions(CheckNameId(builder.Result), "Ids are assigned in first-seen order"));

	Builder raw;
	raw.Add("codec/src/Write.hpp", "void W() { writer.WriteRaw(&name, sizeof(engine::core::Name)); }");
	CHECK(Mentions(CheckNameId(raw.Result), "object representation"));

	Builder read;
	read.Add("codec/src/Read.hpp", "Name R() { return Name::FromId(reader.ReadUInt32()); }");
	CHECK(Mentions(CheckNameId(read.Result), "fed straight from a reader"));

	// The sanctioned name paths are not findings.
	Builder sanctioned;
	sanctioned.Add(
		"codec/src/Write.hpp",
		"void W() {\n"
		"\twriter.WriteName(name);\n"
		"\twriter.WriteString(name.Text());\n"
		"\tTable[name.Id()] = value;\n"
		"}\n"
	);
	CHECK(CheckNameId(sanctioned.Result).empty());
}

TEST_CASE("Only another module or a program's main makes a header public", "[sourcecheck]") {
	Builder builder;
	builder.Add("alpha/include/alpha/Public.hpp", "void Reachable();");
	builder.Add("alpha/include/alpha/Private.hpp", "void OnlyAlphaCallsThis();");
	builder.Add("alpha/src/Alpha.hpp", "#include <alpha/Private.hpp>\n#include <alpha/Public.hpp>\n");
	builder.Add("beta/src/Beta.hpp", "#include <alpha/Public.hpp>\n");
	const std::vector<Finding> findings = CheckPublicHeader(builder.Result);
	REQUIRE(findings.size() == 1);
	CHECK(findings[0].Path == "alpha/include/alpha/Private.hpp");

	// Without this, every header of every program in the repository reports as
	// private - a program's surface is what its `main.cpp` consumes, and there
	// is no module above it to consume anything.
	Builder program;
	program.Add("studio/include/studio/Editor.hpp", "void Run();");
	program.Add("studio/app/main.hpp", "#include <studio/Editor.hpp>\n");
	CHECK(CheckPublicHeader(program.Result).empty());

	// Same-module sources and tests do not root a public dependency chain.
	Builder own;
	own.Add("alpha/include/alpha/Api.hpp", "#include <alpha/Value.hpp>\n");
	own.Add("alpha/include/alpha/Value.hpp", "struct Value {};");
	own.Add("alpha/src/Alpha.hpp", "#include <alpha/Api.hpp>\n");
	own.Add("alpha/tests/Alpha.hpp", "#include <alpha/Api.hpp>\n#include <alpha/Value.hpp>\n");
	own.Result.Files.back().Test = true;
	const auto unrooted = CheckPublicHeader(own.Result);
	REQUIRE(unrooted.size() == 2);
	CHECK(unrooted[0].Path == "alpha/include/alpha/Api.hpp");
	CHECK(unrooted[1].Path == "alpha/include/alpha/Value.hpp");
}

TEST_CASE("External demand reaches every published dependency of a public API", "[sourcecheck]") {
	Builder builder;
	// Reverse dependency order also checks that the traversal does not depend on file order.
	builder.Add("alpha/include/alpha/Value.hpp", "struct Value {};");
	builder.Add(
		"alpha/include/alpha/Result.hpp", "#include <alpha/Value.hpp>\nstruct Result { Value Data; };"
	);
	builder.Add("alpha/include/alpha/Api.hpp", "#include <alpha/Result.hpp>\nResult Read();");
	builder.Add("beta/src/Beta.hpp", "#include <alpha/Api.hpp>\n");
	CHECK(CheckPublicHeader(builder.Result).empty());

	// A test in another module is demand too.
	Builder tested;
	tested.Add("alpha/include/alpha/Api.hpp", "#include <alpha/Value.hpp>\n");
	tested.Add("alpha/include/alpha/Value.hpp", "struct Value {};");
	tested.Add("beta/tests/Alpha.hpp", "#include <alpha/Api.hpp>\n");
	tested.Result.Files.back().Test = true;
	CHECK(CheckPublicHeader(tested.Result).empty());

	// An include from another module's own public header roots what it names,
	// and that header still needs a reader of its own.
	Builder published;
	published.Add("alpha/include/alpha/Api.hpp", "#include <alpha/Value.hpp>\n");
	published.Add("alpha/include/alpha/Value.hpp", "struct Value {};");
	published.Add("beta/include/beta/Unused.hpp", "#include <alpha/Api.hpp>\n");
	const auto findings = CheckPublicHeader(published.Result);
	REQUIRE(findings.size() == 1);
	CHECK(findings[0].Path == "beta/include/beta/Unused.hpp");
}

TEST_CASE("Public include cycles need an external demand root", "[sourcecheck]") {
	Builder builder;
	builder.Add("alpha/include/alpha/A.hpp", "#include <alpha/B.hpp>\n");
	builder.Add("alpha/include/alpha/B.hpp", "#include <alpha/C.hpp>\n");
	builder.Add("alpha/include/alpha/C.hpp", "#include <alpha/A.hpp>\n");
	builder.Add("alpha/src/Alpha.hpp", "#include <alpha/A.hpp>\n");
	SECTION("a rooted cycle is fully consumed") {
		builder.Add("beta/src/Beta.hpp", "#include <alpha/A.hpp>\n");
		CHECK(CheckPublicHeader(builder.Result).empty());
	}
	SECTION("an unrooted cycle remains advisory in stable order") {
		const auto findings = CheckPublicHeader(builder.Result);
		REQUIRE(findings.size() == 3);
		CHECK(findings[0].Path == "alpha/include/alpha/A.hpp");
		CHECK(findings[1].Path == "alpha/include/alpha/B.hpp");
		CHECK(findings[2].Path == "alpha/include/alpha/C.hpp");
		for (const auto &finding : findings) {
			CHECK(finding.Status == State::Open);
			CHECK_FALSE(sourcecheck::Gating(finding.Rule));
		}
	}
}

TEST_CASE("An application roots its public dependencies but a module source does not", "[sourcecheck]") {
	Builder builder;
	builder.Add("studio/include/studio/Editor.hpp", "#include <studio/Options.hpp>\n");
	builder.Add("studio/include/studio/Options.hpp", "struct Options {};");
	SECTION("application entry point") {
		builder.Add("studio/app/main.hpp", "#include <studio/Editor.hpp>\n");
		CHECK(CheckPublicHeader(builder.Result).empty());
	}
	SECTION("module implementation") {
		builder.Add("studio/src/Editor.hpp", "#include <studio/Editor.hpp>\n");
		CHECK(CheckPublicHeader(builder.Result).size() == 2);
	}
}

TEST_CASE("Public header waivers do not create dependency demand", "[sourcecheck]") {
	Builder builder;
	std::string reason;
	State status = State::Open;
	SECTION("a reason waives the advisory") {
		reason = "reserved forward API";
		status = State::Waived;
	}
	SECTION("a known violation remains distinct") {
		reason = "known violation - retained for a planned consumer";
		status = State::Known;
	}
	SECTION("an empty reason is refused") {}
	builder.Add(
		"alpha/include/alpha/Api.hpp",
		"#include <alpha/Value.hpp>\n// arch-waiver public-header: " + reason + "\nvoid Read();\n"
	);
	builder.Add("alpha/include/alpha/Value.hpp", "struct Value {};");
	const auto findings = CheckPublicHeader(builder.Result);
	REQUIRE(findings.size() == 2);
	CHECK(findings[0].Path == "alpha/include/alpha/Api.hpp");
	CHECK(findings[0].Status == status);
	CHECK(findings[1].Path == "alpha/include/alpha/Value.hpp");
	CHECK(findings[1].Status == State::Open);
	CHECK_FALSE(sourcecheck::Gating(findings[0].Rule));
	if (reason.empty())
		CHECK(Mentions(findings, "no reason"));
	else
		CHECK(findings[0].Reason == reason);
}

TEST_CASE("Only the reporting rule declines to gate", "[sourcecheck]") {
	CHECK(sourcecheck::Gating("ecs-copy"));
	CHECK(sourcecheck::Gating("world-pointer"));
	CHECK(sourcecheck::Gating("name-id"));
	CHECK_FALSE(sourcecheck::Gating("public-header"));
	CHECK(sourcecheck::Gating("unity-name"));
	CHECK(sourcecheck::Gating("depth-sense"));
	CHECK(sourcecheck::Gating("environment-read"));
	CHECK(sourcecheck::Gating("gpu-transfer"));
	CHECK(sourcecheck::Gating("delta-name"));
	CHECK(sourcecheck::RuleNames().size() == 10);
}

TEST_CASE("A tests directory is read for includes and never reported against", "[sourcecheck]") {
	Builder builder = WithComponent();
	builder.Add("beta/tests/Panel.hpp", R"CPP(
#include <alpha/Health.hpp>
namespace beta {
	class Fixture {
	  public:
		void Run();
	  private:
		alpha::Health Bar;
	};
}
)CPP");
	builder.Result.Files.back().Test = true;

	CHECK(CheckEcsCopy(builder.Result).empty());

	// The include still counts. A suite in *another* module consuming a header
	// is real use of a public surface - `mono.unified_tests` is nothing else -
	// so the header is not reported even though its only outside reader is a
	// test.
	CHECK_FALSE(Mentions(CheckPublicHeader(builder.Result), "alpha/Health.hpp"));
}

TEST_CASE("Two private definitions of one name in a unity batch collide", "[sourcecheck]") {
	constexpr std::string_view FINITE =
		"namespace mod {\n\tnamespace {\n\t\tbool Finite(float v) { return true; }\n\t}\n}\n";
	constexpr std::string_view OVERLOAD =
		"namespace mod {\n\tnamespace {\n\t\tbool Finite(double v) { return true; }\n\t}\n}\n";
	constexpr std::string_view OTHER_NAMESPACE =
		"namespace mod::detail {\n\tnamespace {\n\t\tbool Finite(float v) { return true; }\n\t}\n}\n";

	const auto tree = [](std::vector<std::pair<std::string_view, std::string_view>> sources) {
		Builder builder;
		for (const auto &[path, text] : sources) {
			builder.Add(path, text);
		}
		builder.Result.UnityTargets = {"mod"};
		builder.Result.UnityBatch = 2;
		return builder.Result;
	};

	const std::vector<Finding> clash =
		sourcecheck::CheckUnityName(tree({{"mod/src/A.cpp", FINITE}, {"mod/src/B.cpp", FINITE}}));
	REQUIRE(clash.size() == 1);
	CHECK(clash[0].Path == "mod/src/B.cpp");
	CHECK(clash[0].Line == 3);
	CHECK(Mentions(clash, "`mod::Finite` is also defined privately at mod/src/A.cpp:3"));

	// Overloads, another namespace, another batch, a header, a test, NO_UNITY
	// and a target that is not a library all compile.
	CHECK(
		sourcecheck::CheckUnityName(tree({{"mod/src/A.cpp", FINITE}, {"mod/src/B.cpp", OVERLOAD}})).empty()
	);
	CHECK(
		sourcecheck::CheckUnityName(
			tree({{"mod/src/A.cpp", FINITE}, {"mod/src/B.cpp", OTHER_NAMESPACE}})
		).empty()
	);
	CHECK(
		sourcecheck::CheckUnityName(
			tree({{"mod/src/A.cpp", FINITE}, {"mod/src/B.cpp", ""}, {"mod/src/C.cpp", FINITE}})
		).empty()
	);
	CHECK(sourcecheck::CheckUnityName(tree({{"mod/src/A.cpp", FINITE}, {"mod/src/B.hpp", FINITE}})).empty());
	Tree skipped = tree({{"mod/src/A.cpp", FINITE}, {"mod/src/B.cpp", FINITE}});
	skipped.NoUnity = {"mod/src/B.cpp"};
	CHECK(sourcecheck::CheckUnityName(skipped).empty());
	skipped.NoUnity.clear();
	skipped.UnityTargets.clear();
	CHECK(sourcecheck::CheckUnityName(skipped).empty());

	// Batches follow CMake's string order, where `B.cpp` sorts before `B/C.cpp`,
	// so `A.cpp` and `B/C.cpp` are in different batches.
	CHECK(
		sourcecheck::CheckUnityName(
			tree({{"mod/src/A.cpp", FINITE}, {"mod/src/B/C.cpp", FINITE}, {"mod/src/B.cpp", ""}})
		)
			.empty()
	);

	// Only the other platform's files leave a batch, so each platform is checked.
	CHECK(
		sourcecheck::CheckUnityName(
			tree({{"mod/src/platform/windows/A.cpp", FINITE}, {"mod/src/platform/windows/B.cpp", FINITE}})
		).size() == 1
	);
}

TEST_CASE("a test file the runner builds declares its suite", "[tools][sourcecheck]") {
	constexpr std::string_view BARE = "#include <x>\n\nTEST_CASE(\"adds\", \"[x]\") {}\n";
	const auto check = [](std::string_view path, std::string_view text) {
		Builder builder;
		builder.Add(path, text);
		builder.Result.TestTargets = {"mod"};
		return sourcecheck::CheckSuiteId(builder.Result);
	};

	const std::vector<Finding> bare = check("mod/tests/deep/Adds.cpp", BARE);
	REQUIRE(bare.size() == 1);
	CHECK(bare[0].Rule == "suite-id");
	CHECK(bare[0].Line == 3);
	CHECK(bare[0].Status == State::Open);
	CHECK(sourcecheck::Gating("suite-id"));

	// The other ways to write a case, and a suite id that is only a comment, a
	// string, or another name. A waiver changes nothing.
	CHECK(check("mod/tests/A.cpp", "TEMPLATE_TEST_CASE(\"a\", \"[x]\", int) {}\n").size() == 1);
	CHECK(check("mod/tests/A.cpp", "SCENARIO(\"a\") {}\n").size() == 1);
	const std::string body(BARE);
	CHECK(check("mod/tests/A.cpp", "// TEST_SUITE_ID(\"a\")\n" + body).size() == 1);
	CHECK(check("mod/tests/A.cpp", "auto s = \"TEST_SUITE_ID(a)\";\n" + body).size() == 1);
	CHECK(check("mod/tests/A.cpp", "// arch-waiver suite-id: no\n" + body)[0].Status == State::Open);

	// Declared before or after the case, no case at all, outside `tests/`, and a
	// test program the runner does not build.
	CHECK(check("mod/tests/A.cpp", "TEST_SUITE_ID(\"a\")\n" + body).empty());
	CHECK(check("mod/tests/A.cpp", body + "TEST_SUITE_ID(\"a\")\n").empty());
	CHECK(check("mod/tests/Shared.hpp", "// TEST_CASE(\"a\")\nint Shared();\n").empty());
	CHECK(check("mod/src/A.cpp", BARE).empty());
	CHECK(check("other/tests/A.cpp", BARE).empty());
}

TEST_CASE("two test files cannot share a suite name", "[tools][sourcecheck]") {
	Builder builder;
	builder.Add("mod/tests/A.cpp", "TEST_SUITE_ID(\"mod.a\")\nTEST_CASE(\"a\", \"[x]\") {}\n");
	builder.Add("mod/tests/B.cpp", "\nTEST_SUITE_ID(\"mod.a\");\nTEST_CASE(\"b\", \"[x]\") {}\n");
	builder.Add("mod/tests/C.cpp", "TEST_SUITE_ID(\"mod.c\")\nTEST_CASE(\"c\", \"[x]\") {}\n");
	builder.Result.TestTargets = {"mod"};

	const std::vector<Finding> shared = sourcecheck::CheckSuiteId(builder.Result);
	REQUIRE(shared.size() == 1);
	CHECK(shared[0].Path == "mod/tests/B.cpp");
	CHECK(shared[0].Line == 2);
	CHECK(shared[0].Status == State::Open);
	CHECK(shared[0].Message.find("mod/tests/A.cpp") != std::string::npos);
}

TEST_CASE("a shader names the planes of a stored depth", "[tools][sourcecheck]") {
	Tree tree;
	const auto add = [&](std::string_view path, std::string_view text) {
		tree.Shaders.push_back(sourcecheck::Parse(path, text));
	};
	const auto lines = [&] {
		std::vector<size_t> found;
		for (const Finding &finding : sourcecheck::CheckDepthSense(tree)) {
			CHECK(finding.Rule == "depth-sense");
			if (finding.Status == State::Open) {
				found.push_back(finding.Line);
			}
		}
		return found;
	};

	// The file that says what the planes are may write numbers.
	add("m/shaders/scene-depth.glsl",
		"const float DEPTH_NEAR = 1.0;\nbool NothingDrawn(float raw) { return raw <= 0.0; }\n");
	add("m/shaders/place.glsl", R"(#include "scene-depth.glsl"
vec3 PlaceAt(mat4 inverseViewProjection, vec2 clip, float raw) {
	vec4 world = inverseViewProjection * vec4(clip, raw, 1.0);
	return world.xyz / world.w;
}
vec3 Middle(mat4 m, float depth) { return PlaceAt(m, vec2(0.0), depth); }
)");
	CHECK(lines().empty());

	SECTION("where a number is a plane") {
		add("m/shaders/bad.frag", R"(#include "place.glsl"
void main() {
	vec4 far = pass.ClipToEye * vec4(clip.x, clip.y, 1.0, 1.0);
	vec4 near = inverse(pass.ViewProjection) * vec4(clip, 0, 1);
	vec3 a = PlaceAt(pass.Back, clip, 0.0);
	vec3 b = Middle(pass.Back, 1.0);
	float raw = 1.0;
	raw = texture(depthImage, uv).r;
	if (raw >= 1.0) discard;
	if (1.0 == raw) discard;
	float c = min(raw, 1.0);
	vec3 d = PlaceAt(pass.Back, clip, raw);
	if (gl_FragCoord.z < 1.0) discard;
	gl_FragDepth = 0.0;
	if (NothingDrawn(0.0)) discard;
}
)");
		CHECK(lines() == std::vector<size_t>{3, 4, 5, 6, 7, 9, 10, 11, 13, 14, 15});
	}

	SECTION("where it is not") {
		add("m/shaders/good.frag", R"(#include "place.glsl"
void main() {
	// PlaceAt(pass.Back, clip, 0.0)
	vec4 clip = pass.ViewProjection * vec4(place, 1.0);
	vec4 local = pass.InverseModel * vec4(x, y, 0.0, 1.0);
	vec3 a = PlaceAt(pass.Back, vec2(0.0, 1.0), DEPTH_FAR);
	float raw = texture(depthImage, uv).r;
	vec3 b = PlaceAt(pass.Back, clip.xy, raw);
	float turned = 1.0 - raw;
	float shade = raw < pass.Edge ? 1.0 : 0.0;
	float metres = texture(linearDepth, uv).r;
	if (metres <= 0.0) discard;
	depth.raw = 1.0;
	float other = raw * 1.0002;
	// arch-waiver depth-sense: any point of the line will do
	vec4 start = pass.InverseViewProjection * vec4(clip.xy, 0.0, 1.0);
}
)");
		// Same name, and nothing here says it is a stored depth.
		add("m/shaders/apart.frag",
			"vec3 PlaceAt(vec2 uv, float metres, int n) { return vec3(uv, metres); }\n"
			"void main() { vec3 a = PlaceAt(uv, 0.0, 1); gl_FragDepth = 1.0; }\n");
		CHECK(lines().empty());
		CHECK(sourcecheck::CheckDepthSense(tree).size() == 1);
	}
}

TEST_CASE("a setting is declared and not read with getenv", "[tools][sourcecheck]") {
	const auto open = [](std::string_view path, std::string_view text) {
		Builder builder;
		builder.Add(path, text);
		// `Scan` marks these from the path. `Builder` does not.
		builder.Result.Files.back().Test = path.find("/tests/") != std::string_view::npos;
		std::vector<size_t> lines;
		for (const Finding &finding : sourcecheck::CheckEnvironmentRead(builder.Result)) {
			CHECK(finding.Rule == "environment-read");
			if (finding.Status == State::Open) {
				lines.push_back(finding.Line);
			}
		}
		return lines;
	};
	using Lines = std::vector<size_t>;

	CHECK(open("mod/src/A.cpp", "int a;\nbool On() { return std::getenv (\"ON\"); }\n") == Lines{2});
	CHECK(open("mod/app/main.cpp", "auto a = SDL_GetEnvironmentVariable(all, \"ON\");\n") == Lines{1});
	CHECK(open("mod/src/A.cpp", "auto a = secure_getenv(\"ON\");\n") == Lines{1});

	// A name that only contains it, a mention, and an address are no reads.
	CHECK(open("mod/src/A.cpp", "// getenv(\"ON\")\nauto a = my_getenv(b);\nauto c = &getenv;\n").empty());
	CHECK(open("mod/tests/A.cpp", "auto a = getenv(\"ON\");\n").empty());
	CHECK(open("mono.tools/a/src/A.cpp", "auto a = getenv(\"ON\");\n").empty());

	CHECK(open(
			  "mod/src/A.cpp",
			  "// arch-waiver environment-read: the home folder\nauto a = getenv(\"HOME\");\n"
	)
			  .empty());
	CHECK(
		open("mod/src/A.cpp", "// arch-waiver environment-read:\nauto a = getenv(\"HOME\");\n") == Lines{2}
	);
}

TEST_CASE("bytes reach the device through the counted calls", "[tools][sourcecheck]") {
	const auto found = [](std::string_view path, std::string_view text) {
		Builder builder;
		builder.Add(path, text);
		builder.Result.Files.back().Test = path.find("/tests/") != std::string_view::npos;
		size_t open = 0;
		for (const Finding &finding : sourcecheck::CheckGpuTransfer(builder.Result)) {
			CHECK(finding.Rule == "gpu-transfer");
			open += finding.Status == State::Open;
		}
		return open;
	};
	const std::string copies = "void A() { SDL_UploadToGPUBuffer(c, &f, &t, false); }\n"
							   "void B() { SDL_DownloadFromGPUTexture (c, &f, &t); }\n"
							   "// SDL_UploadToGPUTexture(c)\n"
							   "void C() { SDL_CopyGPUBufferToBuffer(c, &f, &t, 4, false); }\n";
	CHECK(found("mod/src/A.cpp", copies) == 2);
	CHECK(found("mono.engine/render/src/diagnostics/GpuTransfers.hpp", copies) == 0);
	CHECK(found("mod/benchmarks/A.cpp", copies) == 0);
	CHECK(found("mod/tests/A.cpp", copies) == 0);
	CHECK(
		found(
			"mod/src/A.cpp",
			"// arch-waiver gpu-transfer: before the table is made\nvoid A() { SDL_UploadToGPUBuffer(c); }\n"
		) == 0
	);
}

TEST_CASE(
	"a mark of the update profiler has a name of its module and honest counts", "[tools][sourcecheck]"
) {
	const auto open = [](std::string_view path, std::string_view text) {
		Builder builder;
		builder.Add(path, text);
		builder.Result.Files.back().Test = path.find("/tests/") != std::string_view::npos;
		std::vector<size_t> lines;
		for (const Finding &finding : sourcecheck::CheckDeltaName(builder.Result)) {
			CHECK(finding.Rule == "delta-name");
			if (finding.Status == State::Open) {
				lines.push_back(finding.Line);
			}
		}
		return lines;
	};
	using Lines = std::vector<size_t>;
	constexpr std::string_view RENDER = "mono.engine/render/src/A.cpp";

	// The module or the program comes first, and digits and dashes are fine after it.
	CHECK(open(RENDER, "ENGINE_DELTA(\"render.terrain.lod-2.upload\");\n").empty());
	CHECK(open("mono.client/src/A.cpp", "ENGINE_DELTA(\"client.views.gather\");\n").empty());
	CHECK(open(RENDER, "ENGINE_DELTA_ROWS(\"render.a\", rows.size(), Count(rows, 1));\n").empty());
	CHECK(open(RENDER, "ENGINE_DELTA(\"scene.a.b\");\n") == Lines{1});
	CHECK(open("mono.client/src/A.cpp", "ENGINE_DELTA(\"render.a\");\n") == Lines{1});

	for (const std::string name :
		 {"render", "Render.a", "render..a", "render.a.", "render.-a", "render.a b", "render.a_b", ""}) {
		CAPTURE(name);
		CHECK(open(RENDER, "ENGINE_DELTA(\"" + name + "\");\n") == Lines{1});
	}
	const std::string longest = "render." + std::string(89, 'a');
	CHECK(open(RENDER, "ENGINE_DELTA(\"" + longest + "\");\n").empty());
	CHECK(open(RENDER, "ENGINE_DELTA(\"" + longest + "a\");\n") == Lines{1});

	// One literal, and not a name put together.
	CHECK(open(RENDER, "ENGINE_DELTA(name);\nENGINE_DELTA(\"render.\" \"a\");\n") == Lines{1, 2});

	// Spelled twice, over two lines and with other spaces as well.
	CHECK(
		open(RENDER, "int a;\nENGINE_DELTA_ROWS(\"render.a\", rows.size(),\n\trows.size( ));\n") == Lines{2}
	);
	CHECK(open(RENDER, "ENGINE_DELTA_ROWS(\"render.a\", At(\"x\"), At(\"y\"));\n").empty());
	CHECK(open(
			  RENDER,
			  "// arch-waiver delta-name: only the changed rows are gathered\n"
			  "ENGINE_DELTA_ROWS(\"render.a\", n, n);\n"
	)
			  .empty());
	CHECK(open(RENDER, "// arch-waiver delta-name:\nENGINE_DELTA_ROWS(\"render.a\", n, n);\n") == Lines{2});

	// The macros, a mention and a name that only contains one are no marks.
	CHECK(
		open(
			"mono.engine/core/include/A.hpp",
			"#define ENGINE_DELTA(name) \\\n\tdo {} while (false)\n// ENGINE_DELTA(x)\nMY_ENGINE_DELTA(x);\n"
		)
			.empty()
	);
	CHECK(open("mono.engine/render/tests/A.cpp", "ENGINE_DELTA(name);\n").empty());

	// Reading is for reports.
	const std::string reads = "void A() { core::DeltaProfile::Read(sample); }\nauto b = JudgeDelta(s, 9);\n";
	CHECK(open(RENDER, reads) == Lines{1, 2});
	CHECK(open("mono.engine/core/src/A.cpp", reads).empty());
	CHECK(open("mono.engine/control/src/A.cpp", reads).empty());
	CHECK(open("mono.engine/dashboard/src/A.cpp", reads).empty());
	CHECK(open("mono.studio/src/A.cpp", reads).empty());
	CHECK(open("mono.engine/render/src/diagnostics/DebugPanels.cpp", reads).empty());
	CHECK(open(RENDER, "if (core::DeltaProfile::IsEnabled()) changed = Count();\n").empty());
}
