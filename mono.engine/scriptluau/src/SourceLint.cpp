// Live checking for the script editor: the source parses, and every name it
// uses exists, against the same generated declarations scripts run with.
//
// One frontend is built on first use and kept, because loading the engine's
// declarations is the expensive part and the editor asks again after every
// pause in typing. Only the one module is marked dirty between calls.

#include "PackageLuauDeclarations.hpp"

#include <engine/scriptluau/Runtime.hpp>

#include <Luau/BuiltinDefinitions.h>
#include <Luau/Config.h>
#include <Luau/Frontend.h>
#include <Luau/ToString.h>
#include <algorithm>
#include <cctype>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

LUAU_FASTINT(LuauSubtypingIterationLimit)

namespace engine::script {

	namespace {
		constexpr std::string_view MODULE = "Script";

		// Nonstrict, which is what an unannotated game script runs as: an
		// unknown name or a call that cannot work is reported, an untyped
		// local is not.
		struct LintState final : Luau::FileResolver, Luau::ConfigResolver {
			std::string Source;
			Luau::Config Nonstrict;
			std::unique_ptr<Luau::Frontend> Frontend;
			bool Loaded = false;

			LintState() {
				Nonstrict.mode = Luau::Mode::Nonstrict;
				Luau::FrontendOptions options;
				options.runLintChecks = false;
				Frontend = std::make_unique<Luau::Frontend>(Luau::SolverMode::New, this, this, options);
			}

			std::optional<Luau::SourceCode> readSource(const Luau::ModuleName &name) override {
				if (name != MODULE) return std::nullopt;
				return Luau::SourceCode{Source, Luau::SourceCode::Script};
			}

			const Luau::Config &
			getConfig(const Luau::ModuleName &, const Luau::TypeCheckLimits &) const override {
				return Nonstrict;
			}

			// Mirrors `scriptcheck::Checker::Load`, so a name the Check button
			// accepts is a name this accepts.
			bool Load() {
				Luau::registerBuiltinGlobals(*Frontend, Frontend->globals);
				const Luau::LoadDefinitionFileResult loaded = Frontend->loadDefinitionFile(
					Frontend->globals,
					Frontend->globals.globalScope,
					std::string(GENERATED_LUAU_DECLARATIONS),
					"@engine",
					false
				);
				if (!loaded.success) return false;
				auto &bindings = Frontend->globals.globalScope->importedTypeBindings["Enum"];
				for (const auto &[name, binding] : Frontend->globals.globalScope->exportedTypeBindings) {
					constexpr std::string_view PREFIX = "Enum_";
					if (name.size() <= PREFIX.size() || !name.starts_with(PREFIX)) continue;
					bindings[name.substr(PREFIX.size())] = binding;
				}
				Luau::freeze(Frontend->globals.globalTypes);
				return true;
			}
		};

		// Edits between two names, where swapping two neighbouring letters is
		// one edit: `pirnt` is one slip from `print`, not two.
		size_t Distance(const std::string_view left, const std::string_view right) {
			std::vector<std::vector<size_t>> table(left.size() + 1, std::vector<size_t>(right.size() + 1));
			for (size_t row = 0; row <= left.size(); row++)
				table[row][0] = row;
			for (size_t column = 0; column <= right.size(); column++)
				table[0][column] = column;
			for (size_t row = 1; row <= left.size(); row++) {
				for (size_t column = 1; column <= right.size(); column++) {
					const size_t cost = left[row - 1] == right[column - 1] ? 0 : 1;
					size_t best = std::min(
						{table[row - 1][column] + 1,
						 table[row][column - 1] + 1,
						 table[row - 1][column - 1] + cost}
					);
					if (row > 1 && column > 1 && left[row - 1] == right[column - 2] &&
						left[row - 2] == right[column - 1]) {
						best = std::min(best, table[row - 2][column - 2] + 1);
					}
					table[row][column] = best;
				}
			}
			return table[left.size()][right.size()];
		}

		// The closest known name to a misspelt one: a global, or a word the
		// script itself uses. Empty when nothing is close enough to be a typo.
		std::string Nearest(const std::string_view unknown, const LintState &state) {
			std::unordered_set<std::string> candidates;
			for (const auto &[name, binding] : state.Frontend->globals.globalScope->bindings) {
				if (name.global.value != nullptr) candidates.emplace(name.global.value);
			}
			const std::string_view source = state.Source;
			for (size_t at = 0; at < source.size();) {
				const auto letter = static_cast<unsigned char>(source[at]);
				if (!std::isalpha(letter) && source[at] != '_') {
					at++;
					continue;
				}
				size_t end = at + 1;
				while (end < source.size() &&
					   (std::isalnum(static_cast<unsigned char>(source[end])) || source[end] == '_')) {
					end++;
				}
				candidates.emplace(source.substr(at, end - at));
				at = end;
			}
			candidates.erase(std::string(unknown));

			const size_t allowed = std::min<size_t>(2, std::max<size_t>(1, unknown.size() / 3));
			std::string best;
			size_t bestDistance = allowed + 1;
			for (const std::string &candidate : candidates) {
				const size_t lengthGap = candidate.size() > unknown.size()
											 ? candidate.size() - unknown.size()
											 : unknown.size() - candidate.size();
				if (lengthGap > allowed) continue;
				const size_t distance = Distance(unknown, candidate);
				if (distance < bestDistance || (distance == bestDistance && candidate < best)) {
					best = candidate;
					bestDistance = distance;
				}
			}
			return bestDistance <= allowed ? best : std::string();
		}

		SourceDiagnostic Make(const Luau::Location &location, const bool syntax, std::string message) {
			SourceDiagnostic out;
			out.Line = static_cast<int>(location.begin.line) + 1;
			out.Column = static_cast<int>(location.begin.column) + 1;
			out.EndLine = static_cast<int>(location.end.line) + 1;
			out.EndColumn = static_cast<int>(location.end.column) + 1;
			out.Syntax = syntax;
			out.Message = std::move(message);
			return out;
		}
	}

	std::vector<SourceDiagnostic> LintLuauSource(const std::string_view source) {
		// The editor is one thread today; the lock keeps a second caller from
		// sharing the frontend mid-check rather than promising concurrency.
		static std::mutex guard;
		static std::unique_ptr<LintState> state;
		const std::lock_guard lock(guard);
		if (state == nullptr) {
			FInt::LuauSubtypingIterationLimit.value =
				std::max(FInt::LuauSubtypingIterationLimit.value, 200000);
			state = std::make_unique<LintState>();
			state->Loaded = state->Load();
		}
		if (!state->Loaded) return {};

		state->Source.assign(source);
		const std::string module(MODULE);
		state->Frontend->markDirty(module);
		const Luau::CheckResult checked = state->Frontend->check(module);

		std::vector<SourceDiagnostic> found;
		if (const Luau::SourceModule *parsed = state->Frontend->getSourceModule(module);
			parsed != nullptr && !parsed->parseErrors.empty()) {
			// A parse error makes every later type error a guess, so only the
			// syntax is reported until it parses.
			for (const Luau::ParseError &error : parsed->parseErrors) {
				found.push_back(Make(error.getLocation(), true, error.what()));
			}
			return found;
		}
		for (const Luau::TypeError &error : checked.errors) {
			if (const auto *unknown = Luau::get_if<Luau::UnknownSymbol>(&error.data)) {
				std::string message =
					"unknown " +
					std::string(unknown->context == Luau::UnknownSymbol::Type ? "type" : "name") + " '" +
					unknown->name + "'";
				if (const std::string near = Nearest(unknown->name, *state); !near.empty()) {
					message += ", did you mean '" + near + "'?";
				}
				found.push_back(Make(error.location, false, std::move(message)));
				continue;
			}
			found.push_back(Make(
				error.location,
				false,
				Luau::toString(error, Luau::TypeErrorToStringOptions{state->Frontend->fileResolver})
			));
		}
		return found;
	}
}
