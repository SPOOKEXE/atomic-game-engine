#pragma once

// Architecture rules that require source-text analysis.
//
// `mono.tools/architecture/CheckTargetGraph.cmake` checks module, tier, link
// and layer relationships. These rules inspect declarations instead:
//
// | Rule | Root `AGENTS.md` | What this decides |
// |---|---|---|
// | `ecs-copy` | rule 2 | a long-lived object holding data the store owns |
// | `world-pointer` | rule 3 | a type marked as crossing that reaches a pointer |
// | `name-id` | rule 4 | `core::Name::Id()` reaching a serialiser |
// | `public-header` | §3 | a header in `include/` unreachable from external or application demand |
// | `unity-name` | none | two sources in one unity batch defining the same private name |
// | `suite-id` | none | a test file the test runner would refuse: no `TEST_SUITE_ID`, or one another file has
// |
// | `depth-sense` | none | a shader that writes a bare 0 or 1 where a stored depth belongs |
//
// `unity-name` is a build rule rather than an architecture one: it guards the
// `release` and `ci` presets, which concatenate sources, from a name that
// only collides once they do. `suite-id` is a test rule: one such file stops
// `just test` at discovery, before it has run anything. `depth-sense` is a rule
// for shaders: such a number is right for one direction of the depth only.
//
// Each rule documents its limits. Fixtures cover both a named refusal and a
// permitted input.
//
// @tier L0 · shared

#include <cstddef>
#include <sourcecheck/Source.hpp>
#include <string>
#include <string_view>
#include <vector>

namespace sourcecheck {

	// What a finding's `// arch-waiver` comment, if any, said about it.
	enum class State : uint8_t {
		// No waiver. Fails the build for a gating rule.
		Open,

		// Waived with a reason. The design is deliberate and the reason says so.
		Waived,

		// Waived with a reason beginning `known violation`.
		//
		// **A third state, because without it a rule can only gate by lying.** A
		// violation everybody agrees is one and nobody can fix this afternoon
		// leaves two choices: an ordinary waiver, which files it under
		// "deliberate" and hides it, or a permanently red check, which is the one
		// people learn to skip. This is the third - printed on every run, counted
		// apart from the waived, and not fatal, so a *new* copy still cannot land
		// while the old one stays in front of whoever reads the output.
		//
		// Existing known violations remain visible without blocking unrelated work.
		Known,
	};

	// One thing wrong with one declaration, phrased for somebody reading a
	// build log.
	struct Finding {
		// `ecs-copy`, `world-pointer`, `name-id`, `public-header`,
		// `unity-name`, `suite-id` or `depth-sense`.
		std::string Rule;

		// Relative to the scanned root.
		std::string Path;

		// One-based. The declaration, not the record that holds it.
		size_t Line = 0;

		// One sentence, naming what was found and why it is a problem.
		std::string Message;

		// Whether a waiver covers it, and which kind.
		State Status = State::Open;

		// The waiver's reason, when there is one.
		std::string Reason;
	};

	// What one scan found, and what it had to work with.
	struct Report {
		// In rule order, then file order.
		std::vector<Finding> Findings;

		// First-party files read.
		size_t Scanned = 0;

		// GLSL sources read, for `depth-sense`.
		size_t Shaders = 0;

		// Distinct types passed to `ecs::Components::Register`.
		size_t Components = 0;

		// Records marked `// arch-crossing`.
		size_t Crossings = 0;

		// Headers under an `include/` directory.
		size_t PublicHeaders = 0;
	};

	// A module does not keep a private copy of data the ECS owns.
	//
	// **Catches** a record that declares a function, so it is an object that
	// lives across frames rather than an argument list - holding, by value or
	// inside a container, either a type registered with
	// `ecs::Components::Register` or an enumeration declared beside a registered
	// component and used as one of its fields.
	//
	// **Does not catch** a copy whose type is a primitive. `InputState` carries
	// `MouseIconEnabled` as a `bool`, and a `bool` beside it somewhere else
	// carries no identity for a scanner to match on. It also does not catch a
	// copy reached through a macro or a `using` alias, and it does not know how
	// long a holder actually lives - the function test is a proxy for that, and
	// the nine waivers in this tree are where the proxy is wrong.
	//
	// @param tree The scanned tree.
	// @return Findings, waived or open.
	std::vector<Finding> CheckEcsCopy(const Tree &tree);

	// Nothing crossing a world boundary is a pointer.
	//
	// **Catches** a pointer, a reference, a `unique_ptr`, `shared_ptr`,
	// `weak_ptr`, `span`, `string_view`, `function`, `reference_wrapper` or
	// `any`, anywhere in the transitive field closure of a record marked
	// `// arch-crossing`. The marker is a comment above the declaration rather
	// than a list in a build file, so a type that starts crossing declares that
	// where it is defined.
	//
	// **Does not catch** a type that crosses without the marker. That is the
	// price of not having a front end, and it is why the marker sits in
	// `world/Bus.hpp` beside the paragraph that already says the same thing in
	// prose. It also stops at a type it cannot resolve to a declaration in the
	// tree - a vendor type in a message would be invisible, which is one more
	// reason `VENDOR_PUBLIC` is rationed.
	//
	// @param tree The scanned tree.
	// @return Findings, waived or open.
	std::vector<Finding> CheckWorldPointer(const Tree &tree);

	// A name crosses boundaries. A number does not.
	//
	// **Catches** `Id()` inside the arguments of a call whose name begins
	// `Write`, `Encode`, `Serialise`, `Serialize`, `Emit` or `Put`; a
	// `sizeof(...Name...)` inside one of those, which writes an object
	// representation; and
	// `Name::FromId` fed from a `Read` call, which is the same violation while
	// decoding.
	//
	// **The compiler already owns half of this rule.** `core::Name` has no
	// implicit conversion to an integer - its only conversion operator is an
	// `explicit operator bool` - so `WriteUInt32(name)` does not compile and
	// never has. What is left is the spelling somebody reaches for when it does
	// not: `.Id()`, written out, which is what this reads.
	//
	// **Does not catch** an id that reaches a writer through a variable, a
	// struct field or another function. The type system would catch those too if
	// `Id()` returned something a writer refused, and it returns a `uint32_t`
	// instead: changing that would touch all one hundred and sixty-nine call
	// sites, and all but a handful of them are the map keys, sorts and
	// comparisons the dense integer exists to make cheap. So this is the direct
	// path only, and the direct path is the one somebody writes by accident.
	//
	// @param tree The scanned tree.
	// @return Findings, waived or open.
	std::vector<Finding> CheckNameId(const Tree &tree);

	// A public header is consumed outside its module, or required by a consumed public header.
	//
	// **Catches** a header under a module's `include/` unreachable through published
	// header includes from an external-module or own-`app/` include. A program consumes
	// its own surface from its `main.cpp`, so that is a demand root too. Same-module
	// sources and tests do not create roots. A cycle without a root remains advisory.
	//
	// **Does not fail the build, ever.** Root `AGENTS.md` warns that an unwired
	// subsystem is not dead code: `IssueContentGrant` and the viewpoint pair are
	// deliberate forward API, complete and frozen with nothing calling them, and
	// decision 16 says that is a state rather than a stage. So this reports, and
	// `// arch-waiver public-header: <reason>` anywhere in a header takes it off
	// the list with the reason in the file rather than in a build script.
	//
	// **Does not catch** a header that one other module includes once and should
	// not, which is the other half of §3's judgement and is not mechanical.
	//
	// @param tree The scanned tree.
	// @return Findings, waived or open.
	std::vector<Finding> CheckPublicHeader(const Tree &tree);

	// Two sources the unity build concatenates do not define the same private name.
	//
	// **Catches** a function, record, alias or variable declared in an
	// anonymous namespace or `static` at namespace scope, defined in two `.cpp`
	// files that land in one batch. The batches are worked out the way CMake
	// cuts them: a `mono_add_library` module's `src/**/*.cpp` sorted as
	// strings, less its `NO_UNITY` list, sources including `<spdlog/...>`
	// and other platforms' `src/platform/<os>/` files, in runs of
	// `MONO_UNITY_BATCH`. Linux and Windows batches are both checked.
	//
	// Batches move whenever a source is added or removed, so a collision can
	// surface in two files the change never touched. Renaming either is the fix.
	//
	// **Does not catch** a clash with a name a header declares, two overloads
	// that are ambiguous at a call, or a record whose head has a `(` such as
	// `alignas(16)`. Two functions with different parameter types are taken to
	// be overloads and pass.
	//
	// @param tree The scanned tree.
	// @return Findings, waived or open.
	std::vector<Finding> CheckUnityName(const Tree &tree);

	// Every test file the runner builds declares its suite.
	//
	// **Catches** a file under a module's `tests/` that has a Catch test case
	// and no `TEST_SUITE_ID`, where the module's `CMakeLists.txt` calls
	// `mono_add_library` or `mono_add_tests`. Those are the binaries the runner
	// asks for their suites, and one such file makes the binary refuse to answer.
	// The same goes for a name that an earlier file already declares.
	// Other test programs, such as `mono.complexsims/tests`, are left alone.
	//
	// There is no waiver, because the runner would not honour one.
	//
	// **Does not catch** a test case made by a macro whose name holds neither
	// `TEST_CASE` nor `SCENARIO`.
	//
	// @param tree The scanned tree.
	// @return Findings, all open.
	std::vector<Finding> CheckSuiteId(const Tree &tree);

	// A shader names the near and the far plane. It does not write what they are stored as.
	//
	// The depth of a scene is stored with its near plane at one and its far plane at nought, and
	// `scene-depth.glsl` holds that. A bare number beside a stored depth is right for one direction
	// only, compiles for both, and shows as a fault in one effect.
	//
	// **Catches**, in a GLSL source under a `shaders` directory, a bare `0` or `1`
	// - as the depth of a clip position that an inverse projection is multiplied with, which is a
	//   matrix whose name holds `Inverse` and `Projection`, or `ClipTo`;
	// - as the depth argument of a function that puts it in such a place or hands it to another
	//   that does, and of `Nearer`, `NothingDrawn` and the rest of `scene-depth.glsl`;
	// - compared with, given to, or put into a `min` or `max` with a variable that the same function
	//   hands to one of those, or with `gl_FragCoord.z` and `gl_FragDepth` where
	//   `scene-depth.glsl` is included.
	//
	// **Does not catch** a stored depth that reaches none of those functions, and a number that
	// first goes through a variable of its own. Linear depth, in metres, reaches none of them, and
	// so gives no false alarm. A number that is no depth, as the start of a line that is solved,
	// takes a waiver.
	//
	// @param tree The scanned tree.
	// @return Findings, waived or open.
	std::vector<Finding> CheckDepthSense(const Tree &tree);

	// A module or a program does not read the environment for a setting.
	//
	// A setting read with `getenv` is missing from `--flags`, cannot be set from a
	// config file, and a wrong spelling of it is silence. A declared flag has
	// none of those faults, and `core::Config::Read` answers for it in a test
	// binary as well, which declares no flags.
	//
	// **Catches** a call of `getenv` and of its relatives in the C library, SDL
	// and Windows. What the operating system says, such as a home folder, is no
	// setting and takes a waiver. Tests, benchmarks, fuzzers, `mono.tools` and
	// `mono.build` are left alone.
	//
	// **Does not catch** a walk over `environ`, or a read inside a vendored library.
	//
	// @param tree The scanned tree.
	// @return Findings, waived or open.
	std::vector<Finding> CheckEnvironmentRead(const Tree &tree);

	// Bytes between memory and the device go through one counted call.
	//
	// F7, the frame profiler's GPU tab and `just bench` list what crossed the bus
	// by label. A copy that calls SDL itself is missing from all of them, and a
	// readback that stalls every frame then looks free.
	//
	// **Catches** the four SDL copy calls anywhere but in the header that counts
	// them. Tests, benchmarks and `mono.tools` are left alone.
	//
	// **Does not catch** a raw wait for a fence, or a copy recorded through Vulkan.
	//
	// @param tree The scanned tree.
	// @return Findings, waived or open.
	std::vector<Finding> CheckGpuTransfer(const Tree &tree);

	// A mark of the update profiler has a name that the tree of names can hold, and
	// honest counts.
	//
	// **Catches**, at `ENGINE_DELTA` and `ENGINE_DELTA_ROWS`,
	// - a name that is not one literal, is over 96 bytes, or is not lower case parts
	//   of letters, digits and dashes with dots between;
	// - a name whose first part is not the folder under `mono.engine`, or the program,
	//   that the file is in;
	// - the same expression for the rows visited and the rows changed. Where every row
	//   is known to be new, say so in a waiver.
	//
	// It also refuses `DeltaProfile::Read` and `JudgeDelta` in `mono.engine` outside
	// `core`, `control` and files named after a panel, because no engine code may decide by these counts.
	// Tests and benchmarks are left alone.
	//
	// **Does not catch** two different expressions that hold the same number, a name
	// given to `DeltaProfile::Record`, or a mark put before the test that skips the work.
	//
	// @param tree The scanned tree.
	// @return Findings, waived or open.
	std::vector<Finding> CheckDeltaName(const Tree &tree);

	// Every rule: §11's four in the order `docs/CODE_ARCH.md` lists them, then
	// `unity-name`, `suite-id`, `depth-sense`, `environment-read`, `gpu-transfer` and
	// `delta-name`.
	//
	// @param tree The scanned tree.
	// @return The findings and what the scan had to work with.
	Report Check(const Tree &tree);

	// Whether an open finding for a rule fails the build.
	//
	// `public-header` does not, and says why above.
	//
	// @param rule The rule name.
	// @return `true` when an open finding is fatal.
	bool Gating(std::string_view rule);

	// The rule names, in §11's order, then `unity-name`, `suite-id`, `depth-sense`,
	// `environment-read`, `gpu-transfer` and `delta-name`.
	//
	// @return Ten names.
	std::vector<std::string> RuleNames();
}
