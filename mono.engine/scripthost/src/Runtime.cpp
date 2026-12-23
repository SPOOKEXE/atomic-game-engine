// The one switch on `Language`.
//
// **Here rather than in `script` because `script` may not name a VM, and not in
// either adapter because neither may name the other.** `MakeRuntime` lived in
// `script/src/Runtime.cpp` until v0.19, which is what made the module 33,000
// lines: the file that picks an implementation has to see both implementations,
// so both had to be in the same library, so the VM boundary could only ever be a
// naming convention checked by a bespoke sixty-line CMake closure walk.
//
// Moving this one function up a layer is what deleted that check. The boundary
// is a module boundary now, and the tier and layer checks enforce it for free.
//
// @tier L11 · shared

#include <engine/effects/Registration.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/scriptjs/Runtime.hpp>
#include <engine/scriptluau/Runtime.hpp>
#include <engine/vegetation/Layer.hpp>

namespace engine::script {

	std::unique_ptr<Runtime> MakeRuntime(ecs::Store &store, Language language, const RuntimeLimits &limits) {
		// Neutral script methods probe effect components even when a world has no
		// particle classes yet. Register their stable names before either VM can
		// call those methods, or the first probe would claim the compiler name and
		// a later effect-class registration would abort.
		effects::RegisterEffectComponents();
		vegetation::RegisterVegetationComponents();

		if (language == Language::JavaScript) {
			return MakeJavaScriptRuntime(store, limits);
		}
		return MakeLuauRuntime(store, limits);
	}

	DataScriptPackageRunResult RunDataScriptPackage(
		Runtime &runtime,
		const DataScriptPackageContext &context,
		std::string_view source,
		std::string_view entry
	) {
		return runtime.RunDataScriptPackage(context, source, entry);
	}

	bool CheckDataScriptPackageSource(
		Language language, std::string_view source, std::string_view entry, std::string &error
	) {
		if (language != Language::Luau) {
			error = "data-script package type checking is unavailable for this language";
			return false;
		}
		return CheckLuauDataScriptPackageSource(source, entry, error);
	}

	std::vector<SourceDiagnostic> LintSource(const Language language, const std::string_view source) {
		if (language != Language::Luau) return {};
		return LintLuauSource(source);
	}
}
