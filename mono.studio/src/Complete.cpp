#include "ApiDump.hpp"
#include "CompleteResolve.hpp"

#include <engine/ecs/EnumTable.hpp>
#include <engine/script/Vocabulary.hpp>

#include <algorithm>
#include <cctype>
#include <string>
#include <studio/Complete.hpp>
#include <studio/Widgets.hpp>
#include <unordered_set>

namespace studio {

	using engine::core::Name;
	using engine::ecs::Classes;
	using engine::ecs::ClassId;
	using engine::ecs::ClassInfo;
	using engine::ecs::EnumTable;
	using engine::ecs::PropertyDescriptor;
	using engine::script::Language;
	using engine::script::NameKind;
	using engine::script::ScriptSurface;
	using engine::script::VocabularyEntry;

	namespace {

		// The calls whose first string argument is a class name.
		//
		// **Named rather than inferred**, because there is no way to tell a
		// string that wants a class from any other string, and offering eighty
		// class names inside every quoted literal would make the popup useless
		// exactly where somebody is typing prose.
		bool WantsClassName(std::string_view call) {
			// The receiver does not matter - `part:IsA` and `thing:IsA` are the
			// same question - so only the last segment is compared.
			if (const size_t separator = call.find_last_of(".:"); separator != std::string_view::npos) {
				call.remove_prefix(separator + 1);
			}

			return call == "new" || call == "GetService" || call == "IsA" ||
				   call == "FindFirstChildOfClass" || call == "FindFirstChildWhichIsA" ||
				   call == "FindFirstAncestorOfClass" || call == "FindFirstAncestorWhichIsA";
		}

		// Whether the caret sits inside a string literal, and where that
		// literal began.
		//
		// **Counted from the start of the line rather than the start of the
		// file.** A quote count over a whole script is wrong the moment
		// anything contains an apostrophe in a comment, and being wrong there
		// would silently switch completion off for everything below it.
		bool InsideString(std::string_view text, const size_t caret, size_t &openedAt) {
			size_t lineStart = text.rfind('\n', caret == 0 ? 0 : caret - 1);
			lineStart = lineStart == std::string_view::npos ? 0 : lineStart + 1;

			bool inside = false;
			char quote = '\0';

			for (size_t at = lineStart; at < caret; at++) {
				const char character = text[at];

				// A quote after a backslash is content. Two backslashes are an
				// escaped backslash and leave the next quote real, which is why
				// this counts them rather than looking at one.
				if (inside && character == '\\') {
					size_t slashes = 0;
					while (at + slashes + 1 < caret && text[at + slashes + 1] == '\\') {
						slashes++;
					}
					at += slashes + 1;
					continue;
				}

				if (character != '"' && character != '\'') {
					continue;
				}

				if (!inside) {
					inside = true;
					quote = character;
					openedAt = at;
				} else if (character == quote) {
					inside = false;
				}
			}

			return inside;
		}

		// Walks left over a dotted chain of identifiers, answering where it
		// began. `workspace.Model.Part` from its end gives its start.
		size_t ChainStart(std::string_view text, size_t at) {
			while (at > 0) {
				const char character = text[at - 1];
				if (IsCompletionWordCharacter(character) || character == '.' || character == ':') {
					at--;
					continue;
				}
				break;
			}
			return at;
		}

		// Adds one entry when it matches, scored the way every other ranked
		// list in this editor is scored.
		void Offer(
			std::vector<Completion> &into,
			const std::string_view prefix,
			const std::string_view text,
			const std::string_view detail,
			const CompletionKind kind
		) {
			int score = 0;
			if (!FuzzyMatch(prefix, text, score)) {
				return;
			}

			Completion entry;
			entry.Text.assign(text);
			entry.Detail.assign(detail);
			entry.Kind = kind;
			entry.Score = score;
			into.push_back(std::move(entry));
		}

		// The class named by a string literal, when that name is one the class
		// table really has.
		//
		// **`Name::Exists` before `Name`**, because constructing one interns it
		// - and this runs against whatever is inside the quotes on every
		// keystroke, most of which is prose.
		Name ClassNamed(const std::string_view literal) {
			if (literal.empty() || !Name::Exists(literal)) {
				return {};
			}
			const Name candidate(literal);
			return Classes::Find(candidate).IsValid() ? candidate : Name{};
		}

		// Every scriptable property of one class, or of every class when none
		// is known.
		//
		// **Each row names whose property it is, and that is load-bearing.** A
		// narrowed row reads `bool on Part` and a union row reads
		// `bool on some class` - the difference between "this class has this"
		// and "one of these classes has this". `Complete.hpp` carries the
		// argument for why the marker exists at all.
		//
		// **`ClassInfo::Properties` is already the inherited span**, so a class
		// that is known needs no ancestry walk - which is the one place this
		// file does less work than `mono.tools/bindings`, whose declaration
		// files have to strip inheritance back out to write `extends`.
		void OfferProperties(std::vector<Completion> &into, const std::string_view prefix, const Name klass) {
			std::unordered_set<std::string_view> seen;

			const ClassId narrowed = klass.IsValid() ? Classes::Find(klass) : ClassId{};
			const std::string owner =
				narrowed.IsValid() ? std::string(klass.Text()) : std::string("some class");

			const auto offer = [&](const ClassInfo &info) {
				for (const PropertyDescriptor &property : info.Properties) {
					// **A property a script may not touch is not offered.** The
					// bindings refuse to declare one for the reason that applies
					// here twice over: a name in a list that then does not exist
					// is worse than a name nobody was told about.
					if (!property.Scriptable || !property.Name.IsValid()) {
						continue;
					}
					if (!seen.insert(property.Name.Text()).second) {
						continue;
					}
					const std::string detail =
						std::string(engine::ecs::Describe(property.Type)) + " on " + owner;
					Offer(into, prefix, property.Name.Text(), detail, CompletionKind::Property);
				}
			};

			if (narrowed.IsValid()) {
				offer(Classes::Describe(narrowed));
				return;
			}

			// Nothing the buffer can be read for, so everything a script could
			// write. A longer list, never a wrong one.
			for (size_t index = 0; index < Classes::Count(); index++) {
				offer(Classes::Describe(ClassId{static_cast<uint32_t>(index)}));
			}
		}

		void OfferInstanceMembers(
			std::vector<Completion> &into, const std::string_view prefix, const CompletionSources &sources
		) {
			if (sources.Surface == nullptr) {
				return;
			}
			for (const std::string &member : sources.Surface->InstanceMembers) {
				Offer(into, prefix, member, "", CompletionKind::Member);
			}
		}

		// The identifiers already written in this file.
		//
		// **Everything that looks like a word, minus what is already offered.**
		// A real scope analysis would need the grammar; a script's own names are
		// the ones an author most wants completed and they are all right there,
		// so the cheap version is most of the value. Duplicates are dropped and
		// the word under the caret is skipped, because offering somebody the
		// thing they are halfway through typing is noise.
		void OfferLocals(
			std::vector<Completion> &into,
			const std::string_view text,
			const CompletionQuery &query,
			ScriptResolver *resolver = nullptr,
			const size_t caret = 0
		) {
			std::unordered_set<std::string_view> seen;
			seen.insert(query.Prefix);

			size_t at = 0;
			while (at < text.size()) {
				if (!IsCompletionWordCharacter(text[at]) ||
					std::isdigit(static_cast<unsigned char>(text[at])) != 0) {
					at++;
					continue;
				}

				const size_t start = at;
				while (at < text.size() && IsCompletionWordCharacter(text[at])) {
					at++;
				}

				const std::string_view word = text.substr(start, at - start);
				if (word.size() < 2 || !seen.insert(word).second) {
					continue;
				}
				const size_t before = into.size();
				Offer(into, query.Prefix, word, "in this file", CompletionKind::Local);

				// A local the code says something about: what it holds, or
				// that it was destroyed above and is not live any more.
				if (resolver != nullptr && into.size() > before) {
					const ResolvedValue value = resolver->Evaluate(word, caret);
					if (value.Destroyed) {
						into.back().Detail = "destroyed above";
						into.back().Score -= 1000;
					} else if (const std::string key = resolver->KeyOf(value);
							   !key.empty() && !key.starts_with("@")) {
						into.back().Detail = key + " in this file";
					}
				}
			}
		}

		std::string_view KindWord(const ApiMemberKind kind) {
			switch (kind) {
			case ApiMemberKind::Event:
				return "event";
			case ApiMemberKind::Callback:
				return "callback";
			case ApiMemberKind::Constant:
				return "constant";
			default:
				return "";
			}
		}

		// The dump's members of one type: methods after a colon, everything
		// else after a dot. A property row names the type it is on, the same
		// way the class table's rows do.
		void OfferApiMembers(
			std::vector<Completion> &into,
			const std::string_view prefix,
			const ApiDump &api,
			const std::string_view key,
			const bool methods,
			const bool properties
		) {
			const ApiType *type = api.Type(key);
			const std::string owner =
				type != nullptr && type->Name.starts_with("@") ? type->Name.substr(1) : std::string(key);
			for (const ApiMember *member : api.Members(key)) {
				const bool callable =
					member->Kind == ApiMemberKind::Method || member->Kind == ApiMemberKind::Function;
				// A library's functions are called with a dot in both languages.
				const bool wanted = member->Kind == ApiMemberKind::Function ? properties
									: callable								? methods
																			: properties;
				if (!wanted) {
					continue;
				}
				std::string detail;
				if (callable) {
					detail = ApiSignatureLabel("", *member);
				} else {
					const std::string_view word = KindWord(member->Kind);
					detail = (word.empty() ? member->Type : std::string(word) + " " + member->Type) + " on " +
							 owner;
				}
				Offer(
					into,
					prefix,
					member->Name,
					detail,
					callable ? CompletionKind::Member : CompletionKind::Property
				);
			}
		}

	}

	CompletionQuery ScanBackwards(const std::string_view text, size_t caret) {
		caret = std::min(caret, text.size());

		CompletionQuery query;

		size_t openedAt = 0;
		if (InsideString(text, caret, openedAt)) {
			query.InString = true;
			query.Prefix = text.substr(openedAt + 1, caret - openedAt - 1);

			// Back past the quote and one `(` to the name being called.
			size_t before = openedAt;
			while (before > 0 && (text[before - 1] == ' ' || text[before - 1] == '\t')) {
				before--;
			}
			if (before > 0 && text[before - 1] == '(') {
				before--;
				const size_t start = ChainStart(text, before);
				query.Call = text.substr(start, before - start);
			}
			return query;
		}

		const size_t wordStart = [&] {
			size_t at = caret;
			while (at > 0 && IsCompletionWordCharacter(text[at - 1])) {
				at--;
			}
			return at;
		}();

		query.Prefix = text.substr(wordStart, caret - wordStart);

		if (wordStart == 0) {
			return query;
		}

		const char separator = text[wordStart - 1];
		if (separator != '.' && separator != ':') {
			return query;
		}

		query.Separator = separator;

		const size_t subjectStart = ExpressionStart(text, wordStart - 1);
		query.Subject = text.substr(subjectStart, wordStart - 1 - subjectStart);

		// A chain that ends in a separator has no subject worth resolving -
		// `a..b` and `.foo` both land here - and answering an empty one lets
		// the caller fall back to the union rather than look up "".
		if (!query.Subject.empty() && (query.Subject.back() == '.' || query.Subject.back() == ':')) {
			query.Subject = {};
		}

		return query;
	}

	std::vector<engine::ecs::ClassId> InsertableClasses() {
		std::vector<ClassId> ids;

		const ClassId instanceClass = Classes::Find(Name("Instance"));
		for (size_t index = 0; index < Classes::Count(); index++) {
			const ClassId id{static_cast<uint32_t>(index)};
			const ClassInfo &info = Classes::Describe(id);

			if (!info.Name.IsValid()) {
				continue;
			}

			// Everything under `Instance`, which is every class an author can
			// put in a tree. A class registered by some other module for its own
			// storage is not one of those.
			if (instanceClass.IsValid() && !Classes::IsA(id, instanceClass)) {
				continue;
			}

			// The class table owns this answer so scripts, generated overloads and
			// this palette cannot disagree about a virtual base, service, or
			// internal class. Creatability permits construction; Studio visibility
			// permits offering that construction to an author.
			if (!info.Creatable || !info.StudioVisible) {
				continue;
			}

			ids.push_back(id);
		}

		return ids;
	}

	namespace {

		struct ShaderWord {
			std::string_view Word;
			std::string_view Detail;
			CompletionKind Kind;
		};

		constexpr ShaderWord SHADER_KEYWORDS[] = {
			{"version", "selects the GLSL version after #", CompletionKind::Keyword},
			{"extension", "enables or requires a GLSL extension after #", CompletionKind::Keyword},
			{"define", "defines a preprocessor macro after #", CompletionKind::Keyword},
			{"ifdef", "tests whether a preprocessor macro exists after #", CompletionKind::Keyword},
			{"ifndef", "tests whether a preprocessor macro is absent after #", CompletionKind::Keyword},
			{"elif", "adds a preprocessor condition after #", CompletionKind::Keyword},
			{"endif", "closes a preprocessor condition after #", CompletionKind::Keyword},
			{"pragma", "passes an implementation directive after #", CompletionKind::Keyword},
			{"line", "changes the source line reported by diagnostics after #", CompletionKind::Keyword},
			{"error", "emits a preprocessor error after #", CompletionKind::Keyword},
			{"break", "leaves the innermost loop or switch", CompletionKind::Keyword},
			{"case", "one branch of a switch", CompletionKind::Keyword},
			{"const", "declares a value that cannot be reassigned", CompletionKind::Keyword},
			{"continue", "skips to the next pass of the innermost loop", CompletionKind::Keyword},
			{"default", "the switch branch used when no case matches", CompletionKind::Keyword},
			{"discard", "stops this fragment without writing its outputs", CompletionKind::Keyword},
			{"do", "opens a loop that runs at least once", CompletionKind::Keyword},
			{"else", "runs when the preceding condition is false", CompletionKind::Keyword},
			{"false", "the boolean false", CompletionKind::Keyword},
			{"for", "opens a counted loop", CompletionKind::Keyword},
			{"if", "runs a block when its condition is true", CompletionKind::Keyword},
			{"in", "declares a shader-stage input or read-only parameter", CompletionKind::Keyword},
			{"inout", "declares a parameter that is read and written", CompletionKind::Keyword},
			{"layout", "attaches locations, bindings, sets or storage layout", CompletionKind::Keyword},
			{"out", "declares a shader-stage output or write-only parameter", CompletionKind::Keyword},
			{"return", "hands a value back and ends the current function", CompletionKind::Keyword},
			{"struct", "declares a record type", CompletionKind::Keyword},
			{"switch", "branches on one integer value", CompletionKind::Keyword},
			{"true", "the boolean true", CompletionKind::Keyword},
			{"uniform", "declares read-only data supplied by the renderer", CompletionKind::Keyword},
			{"while", "loops while a condition remains true", CompletionKind::Keyword},
			{"buffer", "declares a shader storage block", CompletionKind::Keyword},
			{"shared", "declares compute workgroup-shared storage", CompletionKind::Keyword},
			{"centroid", "samples an interpolant within the covered fragment", CompletionKind::Keyword},
			{"flat", "disables interpolation for a stage value", CompletionKind::Keyword},
			{"smooth", "uses perspective-correct interpolation", CompletionKind::Keyword},
			{"noperspective", "uses linear screen-space interpolation", CompletionKind::Keyword},
			{"sample", "interpolates and evaluates per sample", CompletionKind::Keyword},
			{"invariant", "requires repeatable output calculations", CompletionKind::Keyword},
			{"precise", "prevents transformations that change operation order", CompletionKind::Keyword},
		};

		constexpr ShaderWord SHADER_TYPES[] = {
			{"void", "GLSL type", CompletionKind::Type},
			{"bool", "GLSL scalar type", CompletionKind::Type},
			{"int", "GLSL signed scalar type", CompletionKind::Type},
			{"uint", "GLSL unsigned scalar type", CompletionKind::Type},
			{"float", "GLSL scalar type", CompletionKind::Type},
			{"double", "GLSL double-precision scalar type", CompletionKind::Type},
			{"bvec2", "GLSL two-component boolean vector", CompletionKind::Type},
			{"bvec3", "GLSL three-component boolean vector", CompletionKind::Type},
			{"bvec4", "GLSL four-component boolean vector", CompletionKind::Type},
			{"ivec2", "GLSL two-component signed vector", CompletionKind::Type},
			{"ivec3", "GLSL three-component signed vector", CompletionKind::Type},
			{"ivec4", "GLSL four-component signed vector", CompletionKind::Type},
			{"uvec2", "GLSL two-component unsigned vector", CompletionKind::Type},
			{"uvec3", "GLSL three-component unsigned vector", CompletionKind::Type},
			{"uvec4", "GLSL four-component unsigned vector", CompletionKind::Type},
			{"vec2", "GLSL two-component float vector", CompletionKind::Type},
			{"vec3", "GLSL three-component float vector", CompletionKind::Type},
			{"vec4", "GLSL four-component float vector", CompletionKind::Type},
			{"dvec2", "GLSL two-component double vector", CompletionKind::Type},
			{"dvec3", "GLSL three-component double vector", CompletionKind::Type},
			{"dvec4", "GLSL four-component double vector", CompletionKind::Type},
			{"mat2", "GLSL 2 by 2 float matrix", CompletionKind::Type},
			{"mat3", "GLSL 3 by 3 float matrix", CompletionKind::Type},
			{"mat4", "GLSL 4 by 4 float matrix", CompletionKind::Type},
			{"mat2x3", "GLSL 2-column, 3-row float matrix", CompletionKind::Type},
			{"mat2x4", "GLSL 2-column, 4-row float matrix", CompletionKind::Type},
			{"mat3x2", "GLSL 3-column, 2-row float matrix", CompletionKind::Type},
			{"mat3x4", "GLSL 3-column, 4-row float matrix", CompletionKind::Type},
			{"mat4x2", "GLSL 4-column, 2-row float matrix", CompletionKind::Type},
			{"mat4x3", "GLSL 4-column, 3-row float matrix", CompletionKind::Type},
			{"sampler2D", "GLSL sampled two-dimensional image", CompletionKind::Type},
			{"sampler2DArray", "GLSL sampled two-dimensional image array", CompletionKind::Type},
			{"samplerCube", "GLSL sampled cube image", CompletionKind::Type},
			{"sampler2DShadow", "GLSL sampled depth-comparison image", CompletionKind::Type},
			{"isampler2D", "GLSL sampled signed-integer image", CompletionKind::Type},
			{"usampler2D", "GLSL sampled unsigned-integer image", CompletionKind::Type},
			{"image2D", "GLSL storage image", CompletionKind::Type},
			{"iimage2D", "GLSL signed-integer storage image", CompletionKind::Type},
			{"uimage2D", "GLSL unsigned-integer storage image", CompletionKind::Type},
		};

		constexpr ShaderWord SHADER_FUNCTIONS[] = {
			{"main", "fragment shader entry point", CompletionKind::Function},
			{"abs", "GLSL built-in function", CompletionKind::Function},
			{"acos", "GLSL built-in function", CompletionKind::Function},
			{"asin", "GLSL built-in function", CompletionKind::Function},
			{"atan", "GLSL built-in function", CompletionKind::Function},
			{"ceil", "GLSL built-in function", CompletionKind::Function},
			{"clamp", "GLSL built-in function", CompletionKind::Function},
			{"cos", "GLSL built-in function", CompletionKind::Function},
			{"cross", "GLSL built-in function", CompletionKind::Function},
			{"dFdx", "fragment derivative in screen-space x", CompletionKind::Function},
			{"dFdy", "fragment derivative in screen-space y", CompletionKind::Function},
			{"distance", "GLSL built-in function", CompletionKind::Function},
			{"dot", "GLSL built-in function", CompletionKind::Function},
			{"exp", "GLSL built-in function", CompletionKind::Function},
			{"exp2", "GLSL built-in function", CompletionKind::Function},
			{"floor", "GLSL built-in function", CompletionKind::Function},
			{"fract", "GLSL built-in function", CompletionKind::Function},
			{"fwidth", "sum of absolute screen-space derivatives", CompletionKind::Function},
			{"inversesqrt", "GLSL built-in function", CompletionKind::Function},
			{"length", "GLSL built-in function", CompletionKind::Function},
			{"log", "GLSL built-in function", CompletionKind::Function},
			{"log2", "GLSL built-in function", CompletionKind::Function},
			{"max", "GLSL built-in function", CompletionKind::Function},
			{"min", "GLSL built-in function", CompletionKind::Function},
			{"mix", "linearly interpolates two values", CompletionKind::Function},
			{"mod", "GLSL built-in function", CompletionKind::Function},
			{"normalize", "returns a vector with unit length", CompletionKind::Function},
			{"pow", "GLSL built-in function", CompletionKind::Function},
			{"reflect", "reflects an incident vector around a normal", CompletionKind::Function},
			{"refract", "refracts an incident vector through a surface", CompletionKind::Function},
			{"round", "GLSL built-in function", CompletionKind::Function},
			{"sign", "GLSL built-in function", CompletionKind::Function},
			{"sin", "GLSL built-in function", CompletionKind::Function},
			{"smoothstep", "smooth Hermite interpolation between two edges", CompletionKind::Function},
			{"sqrt", "GLSL built-in function", CompletionKind::Function},
			{"step", "selects zero or one around an edge", CompletionKind::Function},
			{"tan", "GLSL built-in function", CompletionKind::Function},
			{"texelFetch", "fetches one texel without filtering", CompletionKind::Function},
			{"texture", "samples a texture with implicit derivatives", CompletionKind::Function},
			{"textureGrad", "samples a texture with explicit gradients", CompletionKind::Function},
			{"textureLod", "samples a texture at an explicit level", CompletionKind::Function},
			{"transpose", "GLSL built-in function", CompletionKind::Function},
			{"trunc", "GLSL built-in function", CompletionKind::Function},
		};

		constexpr ShaderWord SHADER_BUILTINS[] = {
			{"gl_FragCoord",
			 "fragment window coordinate; z is 1 at the near plane and 0 at the far one",
			 CompletionKind::Builtin},
			{"gl_FrontFacing",
			 "whether this fragment belongs to a front-facing primitive",
			 CompletionKind::Builtin},
			{"gl_PointCoord", "coordinate within a point primitive", CompletionKind::Builtin},
			{"gl_FragDepth",
			 "fragment depth output, 1 at the near plane and 0 at the far one",
			 CompletionKind::Builtin},
			{"gl_PrimitiveID", "the rasterized primitive's identifier", CompletionKind::Builtin},
			{"gl_SampleID", "the current sample identifier", CompletionKind::Builtin},
			{"gl_SamplePosition", "the current sample position", CompletionKind::Builtin},
			{"gl_HelperInvocation",
			 "whether this fragment exists only for derivatives",
			 CompletionKind::Builtin},
			{"gl_Layer", "the framebuffer layer being rendered", CompletionKind::Builtin},
			{"gl_ViewportIndex", "the viewport being rendered", CompletionKind::Builtin},
		};

		constexpr std::string_view SHADER_SWIZZLES[] = {
			"x",
			"y",
			"z",
			"w",
			"r",
			"g",
			"b",
			"a",
			"xy",
			"xyz",
			"xyzw",
			"rg",
			"rgb",
			"rgba",
		};

		template <size_t Size>
		void OfferShaderWords(
			std::vector<Completion> &into, const std::string_view prefix, const ShaderWord (&words)[Size]
		) {
			for (const ShaderWord &word : words) {
				Offer(into, prefix, word.Word, word.Detail, word.Kind);
			}
		}

		const ShaderWord *ShaderWordNamed(const std::string_view name) {
			for (const auto words :
				 {std::span<const ShaderWord>(SHADER_KEYWORDS),
				  std::span<const ShaderWord>(SHADER_TYPES),
				  std::span<const ShaderWord>(SHADER_FUNCTIONS),
				  std::span<const ShaderWord>(SHADER_BUILTINS)}) {
				for (const ShaderWord &word : words) {
					if (word.Word == name) {
						return &word;
					}
				}
			}
			return nullptr;
		}

	}

	std::vector<Completion> CompleteAt(
		const std::string_view text, const size_t caret, const CompletionSources &sources, const size_t limit
	) {
		const CompletionQuery query = ScanBackwards(text, caret);
		std::vector<Completion> offered;

		if (sources.Domain == CompletionDomain::Shader) {
			if (query.InString) {
				return {};
			}

			if (query.Separator == '.') {
				for (const std::string_view swizzle : SHADER_SWIZZLES) {
					Offer(offered, query.Prefix, swizzle, "vector swizzle", CompletionKind::Swizzle);
				}
			} else if (query.Separator == '\0') {
				OfferShaderWords(offered, query.Prefix, SHADER_KEYWORDS);
				OfferShaderWords(offered, query.Prefix, SHADER_TYPES);
				OfferShaderWords(offered, query.Prefix, SHADER_FUNCTIONS);
				OfferShaderWords(offered, query.Prefix, SHADER_BUILTINS);
				OfferLocals(offered, text, query);
			}
		} else if (query.InString) {
			// Only where a class name is what the string is for. Everywhere
			// else a quote is prose, a path or an asset id, and a list of
			// classes over it would be noise in the one place somebody is
			// certainly not writing one.
			if (!WantsClassName(query.Call)) {
				return {};
			}

			// `IsA` and the `WhichIsA` pair take a base, so the abstract ones
			// are exactly what they are for - `part:IsA("BasePart")` is the
			// question the class tree exists to answer.
			const bool bases = query.Call.ends_with("IsA");

			if (bases) {
				for (size_t index = 0; index < Classes::Count(); index++) {
					const ClassInfo &info = Classes::Describe(ClassId{static_cast<uint32_t>(index)});
					if (info.Name.IsValid()) {
						Offer(offered, query.Prefix, info.Name.Text(), "class", CompletionKind::Class);
					}
				}
			} else {
				for (const ClassId id : InsertableClasses()) {
					const ClassInfo &info = Classes::Describe(id);
					const std::string_view parent =
						info.Parent.IsValid() ? Classes::Describe(info.Parent).Name.Text() : "";
					Offer(offered, query.Prefix, info.Name.Text(), parent, CompletionKind::Class);
				}
			}
		} else if (query.Separator != '\0') {
			const std::string_view subject = query.Subject;

			// `Enum` and `Enum.<Set>`, both read from the table the VM resolves
			// them against rather than from a copy.
			if (subject == "Enum") {
				for (const Name set : EnumTable::Names()) {
					Offer(offered, query.Prefix, set.Text(), "enum", CompletionKind::Enum);
				}
			} else if (subject.starts_with("Enum.") && subject.find('.', 5) == std::string_view::npos) {
				const Name set(subject.substr(5));
				for (const Name member : EnumTable::MembersOf(set)) {
					Offer(offered, query.Prefix, member.Text(), set.Text(), CompletionKind::Enum);
				}
			} else {
				// **Methods after a colon, properties after a dot, and both
				// after a dot in JavaScript.** Luau's colon passes the instance
				// and its dot does not, so offering a method after a dot would
				// be offering a call missing its first argument. JavaScript has
				// one accessor and the distinction does not exist.
				const bool methods = query.Separator == ':' || sources.Language == Language::JavaScript;
				const bool properties = query.Separator == '.';

				ScriptResolver resolver(text, caret, sources);
				const ResolvedValue value = resolver.Evaluate(subject, caret - query.Prefix.size());
				const std::string key = resolver.KeyOf(value);
				const ApiDump &api = resolver.Api();
				const ApiType *type = key.empty() ? nullptr : api.Type(key);

				// `Instance` with no node is a child of unknown class, which is
				// the union rather than a narrowing to the base.
				const bool typed = type != nullptr && !(key == "Instance" && value.Node < 0);

				if (typed) {
					const bool isClass = type->Kind == ApiTypeKind::Class;
					if (properties && isClass && Name::Exists(key) && Classes::Find(Name(key)).IsValid()) {
						OfferProperties(offered, query.Prefix, Name(key));
					}
					OfferApiMembers(offered, query.Prefix, api, key, methods, properties);
				} else {
					// A global the VM installed, whose members the walk found.
					const VocabularyEntry *global = nullptr;
					if (sources.Surface != nullptr && IsCompletionIdentifier(subject)) {
						for (const VocabularyEntry &entry : sources.Surface->Globals) {
							if (entry.Name == subject) {
								global = &entry;
								break;
							}
						}
					}

					if (global != nullptr && !global->Members.empty()) {
						for (const std::string &member : global->Members) {
							Offer(offered, query.Prefix, member, global->Name, CompletionKind::Global);
						}
					} else {
						if (methods) {
							OfferInstanceMembers(offered, query.Prefix, sources);
							OfferApiMembers(offered, query.Prefix, api, "Instance", true, false);
						}
						if (properties) {
							OfferProperties(offered, query.Prefix, Name{});
						}
					}
				}

				// The tree beside this script, which is the one thing an
				// external language server cannot know: the resolved node's
				// children when the subject walks the edited world, the flat
				// sibling list otherwise.
				if (properties && value.Node >= 0) {
					for (const int child : resolver.ChildrenOf(value.Node)) {
						const ResolvedNode &node = resolver.Tree()[static_cast<size_t>(child)];
						Offer(
							offered,
							query.Prefix,
							node.Name,
							node.ClassName + " in the tree",
							CompletionKind::Child
						);
					}
				} else if (properties && !typed) {
					for (const std::string &child : sources.Children) {
						Offer(offered, query.Prefix, child, "in the tree", CompletionKind::Child);
					}
				}
			}
		} else {
			if (sources.Surface != nullptr) {
				const std::span<const std::string_view> withheld = engine::script::Withheld(sources.Language);

				for (const VocabularyEntry &entry : sources.Surface->Globals) {
					if (std::find(withheld.begin(), withheld.end(), entry.Name) != withheld.end()) {
						continue;
					}
					Offer(
						offered,
						query.Prefix,
						entry.Name,
						entry.Kind == NameKind::Function ? "function" : "",
						CompletionKind::Global
					);
				}
			}

			// The dump's globals, typed, for the names a walked VM did not
			// report (a plugin's `plugin`, or every name when no VM exists).
			const ApiDump &api = sources.Api != nullptr ? *sources.Api : ApiDump::Engine();
			const std::span<const std::string_view> withheld = engine::script::Withheld(sources.Language);
			for (const ApiGlobal &global : api.Globals()) {
				if (std::find(withheld.begin(), withheld.end(), global.Name) != withheld.end()) {
					continue;
				}
				std::string detail = global.Overloads.empty()
										 ? (global.Type.starts_with("@") ? "library" : global.Type)
										 : ApiSignatureLabel("", global.Overloads.front());
				if (std::find(global.Tags.begin(), global.Tags.end(), "plugin-host") != global.Tags.end()) {
					detail += ", plugins only";
				}
				Offer(offered, query.Prefix, global.Name, detail, CompletionKind::Global);
			}

			for (const std::string_view keyword : engine::script::Keywords(sources.Language)) {
				Offer(offered, query.Prefix, keyword, "keyword", CompletionKind::Keyword);
			}

			ScriptResolver resolver(text, caret, sources);
			OfferLocals(offered, text, query, &resolver, caret);
		}

		// One row per name, the first source to offer it winning: the class
		// table's property row before the dump's, a walked global before the
		// dump's copy of it.
		{
			std::unordered_set<std::string> seen;
			offered.erase(
				std::remove_if(
					offered.begin(),
					offered.end(),
					[&seen](const Completion &entry) { return !seen.insert(entry.Text).second; }
				),
				offered.end()
			);
		}

		// Best first, and ties broken by name rather than by the order the
		// tables happened to be walked in - so two runs of the same editor
		// against the same file offer the same list.
		std::sort(offered.begin(), offered.end(), [](const Completion &left, const Completion &right) {
			if (left.Score != right.Score) {
				return left.Score > right.Score;
			}
			return left.Text < right.Text;
		});

		if (offered.size() > limit) {
			offered.resize(limit);
		}
		return offered;
	}

	namespace {

		// One keyword and its sentence. The tables are checked against
		// `script::Keywords` by the suite, so a word missing from either side
		// is a test failure rather than a silent gap.
		struct KeywordNote {
			std::string_view Word;
			std::string_view Doc;
		};

		constexpr KeywordNote LUAU_KEYWORD_DOCS[] = {
			{"and", "answers the left value when it is false or nil, otherwise the right"},
			{"break", "leaves the innermost loop"},
			{"continue", "skips to the next pass of the innermost loop"},
			{"do", "opens a block with its own locals, closed by end"},
			{"else", "what runs when no condition above held"},
			{"elseif", "another condition, tried when the ones above were false"},
			{"end", "closes a function, if, for, while or do block"},
			{"export", "makes a type visible to files that require this one"},
			{"false", "the boolean false"},
			{"for", "a counted or iterator loop: for i = 1, 10 do, or for k, v in pairs(t) do"},
			{"function", "declares a function, closed by end"},
			{"if", "runs a block when a condition holds: if x then ... end"},
			{"in", "separates a for loop's names from what it iterates"},
			{"local", "declares a variable scoped to this block"},
			{"nil", "the absence of a value: a missing member reads as nil"},
			{"not", "answers true for false and nil, false for everything else"},
			{"or", "answers the left value unless it is false or nil, then the right"},
			{"repeat", "a loop that runs at least once, closed by until"},
			{"return", "hands values back to the caller and ends the function"},
			{"then", "separates an if or elseif condition from its block"},
			{"true", "the boolean true"},
			{"type", "declares a type alias: type Point = { x: number, y: number }"},
			{"until", "closes a repeat loop: it runs again while the condition is false"},
			{"while", "loops while a condition holds: while x do ... end"},
		};

		constexpr KeywordNote JAVASCRIPT_KEYWORD_DOCS[] = {
			{"async", "marks a function that returns a promise and may await"},
			{"await", "waits for a promise, inside an async function"},
			{"break", "leaves the innermost loop or switch"},
			{"case", "one branch of a switch"},
			{"catch", "handles whatever a try block threw"},
			{"class", "declares a class"},
			{"const", "declares a binding that cannot be reassigned"},
			{"continue", "skips to the next pass of the innermost loop"},
			{"debugger", "a breakpoint statement: does nothing without a debugger attached"},
			{"default", "the switch branch taken when no case matched"},
			{"delete", "removes a property from an object"},
			{"do", "a loop that runs at least once, closed by while"},
			{"else", "what runs when the if condition did not hold"},
			{"export", "makes a binding visible to importing modules"},
			{"extends", "names a class's parent"},
			{"false", "the boolean false"},
			{"finally", "runs after a try block whether it threw or not"},
			{"for", "a loop: for (;;), for..of over values, for..in over keys"},
			{"function", "declares a function"},
			{"if", "runs a block when a condition holds"},
			{"import", "brings another module's exports into scope"},
			{"in", "whether an object has a property, or a for..in loop over keys"},
			{"instanceof", "whether a value was built by a constructor"},
			{"let", "declares a block scoped variable"},
			{"new", "constructs an instance: new Thing()"},
			{"null", "the deliberate absence of a value"},
			{"of", "a for..of loop over values"},
			{"return", "hands a value back to the caller and ends the function"},
			{"static", "a class member on the class rather than on instances"},
			{"super", "the parent class's constructor or members"},
			{"switch", "branches on one value across cases"},
			{"this", "the receiver the function was called on"},
			{"throw", "raises a value as an error"},
			{"true", "the boolean true"},
			{"try", "runs a block and hands what it throws to catch"},
			{"typeof", "a value's type name, as a string"},
			{"var", "declares a function scoped variable: prefer let or const"},
			{"void", "evaluates an expression and answers undefined"},
			{"while", "loops while a condition holds"},
			{"yield", "pauses a generator and hands a value out"},
		};

		// Whether a byte sits at or past a line comment on its own line.
		// `WithoutComment` already knows both languages' markers and what a
		// string does to them; this only asks where the line it kept ends.
		bool InsideComment(const std::string_view text, const size_t offset) {
			size_t lineStart = text.rfind('\n', offset == 0 ? 0 : offset - 1);
			lineStart = (lineStart == std::string_view::npos || offset == 0) ? 0 : lineStart + 1;

			const size_t newline = text.find('\n', lineStart);
			const std::string_view line = text.substr(
				lineStart, (newline == std::string_view::npos ? text.size() : newline) - lineStart
			);

			return offset - lineStart >= WithoutComment(line).size();
		}

	}

	std::string_view Describe(const CompletionKind kind) {
		switch (kind) {
		case CompletionKind::Class:
			return "class";
		case CompletionKind::Property:
			return "property";
		case CompletionKind::Member:
			return "method or signal on every instance";
		case CompletionKind::Swizzle:
			return "vector swizzle";
		case CompletionKind::Enum:
			return "enum";
		case CompletionKind::Global:
			return "global";
		case CompletionKind::Keyword:
			return "keyword";
		case CompletionKind::Type:
			return "type";
		case CompletionKind::Function:
			return "built-in function";
		case CompletionKind::Builtin:
			return "built-in value";
		case CompletionKind::Local:
			return "in this file";
		case CompletionKind::Child:
			return "in the tree beside this script";
		}
		return "completion";
	}

	std::string_view KeywordDoc(const Language language, const std::string_view word) {
		const std::span<const KeywordNote> notes =
			language == Language::Luau ? std::span<const KeywordNote>(LUAU_KEYWORD_DOCS)
									   : std::span<const KeywordNote>(JAVASCRIPT_KEYWORD_DOCS);

		for (const KeywordNote &note : notes) {
			if (note.Word == word) {
				return note.Doc;
			}
		}
		return {};
	}

	std::string_view ShaderKeywordDoc(const std::string_view word) {
		const ShaderWord *entry = ShaderWordNamed(word);
		return entry != nullptr && entry->Kind == CompletionKind::Keyword ? entry->Detail
																		  : std::string_view{};
	}

	std::string_view WordAt(const std::string_view text, const size_t offset) {
		if (offset >= text.size() || !IsCompletionWordCharacter(text[offset])) {
			return {};
		}

		size_t start = offset;
		while (start > 0 && IsCompletionWordCharacter(text[start - 1])) {
			start--;
		}
		size_t end = offset;
		while (end < text.size() && IsCompletionWordCharacter(text[end])) {
			end++;
		}
		return text.substr(start, end - start);
	}

	std::string
	HoverText(const std::string_view text, const size_t offset, const CompletionSources &sources) {
		const std::string_view word = WordAt(text, offset);

		// A bare number is a number: there is nothing to say about `10`.
		if (word.empty() || std::isdigit(static_cast<unsigned char>(word.front())) != 0) {
			return {};
		}

		// A keyword quoted in a string or written in a comment is prose.
		size_t openedAt = 0;
		if (InsideString(text, offset, openedAt) || InsideComment(text, offset)) {
			return {};
		}

		if (sources.Domain == CompletionDomain::Shader) {
			if (const ShaderWord *entry = ShaderWordNamed(word); entry != nullptr) {
				return std::string(Describe(entry->Kind)) + "\n" + std::string(entry->Detail);
			}
			return {};
		}

		for (const std::string_view keyword : engine::script::Keywords(sources.Language)) {
			if (keyword == word) {
				const std::string_view doc = KeywordDoc(sources.Language, word);
				return doc.empty() ? std::string("keyword") : std::string("keyword\n").append(doc);
			}
		}

		if (sources.Surface != nullptr) {
			for (const VocabularyEntry &entry : sources.Surface->Globals) {
				if (entry.Name != word) {
					continue;
				}
				if (entry.Kind == NameKind::Function) {
					return "global function";
				}
				if (entry.Kind == NameKind::Container && !entry.Members.empty()) {
					// A few members by name, so the tooltip says what a dot
					// after this would reach rather than only that one would.
					std::string described =
						"global with " + std::to_string(entry.Members.size()) + " member(s): ";
					constexpr size_t NAMED = 4;
					for (size_t index = 0; index < std::min(entry.Members.size(), NAMED); index++) {
						described += index == 0 ? "" : ", ";
						described += entry.Members[index];
					}
					if (entry.Members.size() > NAMED) {
						described += ", ...";
					}
					return described;
				}
				return "global";
			}

			for (const std::string &member : sources.Surface->InstanceMembers) {
				if (member == word) {
					return std::string(Describe(CompletionKind::Member));
				}
			}
		}

		for (const Name set : EnumTable::Names()) {
			if (set.Text() == word) {
				return "enum set with " + std::to_string(EnumTable::MembersOf(set).size()) +
					   " member(s): Enum." + std::string(word);
			}
		}

		if (const Name klass = ClassNamed(word); klass.IsValid()) {
			const ClassInfo &info = Classes::Describe(Classes::Find(klass));
			if (info.Parent.IsValid()) {
				return "class, extends " + std::string(Classes::Describe(info.Parent).Name.Text());
			}
			return "class";
		}

		for (const std::string &child : sources.Children) {
			if (child == word) {
				return "an instance beside this script";
			}
		}

		const size_t wordStart = static_cast<size_t>(word.data() - text.data());
		ScriptResolver resolver(text, wordStart, sources);

		// A member after a dot or colon, read off the subject's type.
		if (wordStart > 0 && (text[wordStart - 1] == '.' || text[wordStart - 1] == ':')) {
			const size_t subjectStart = ExpressionStart(text, wordStart - 1);
			const ResolvedValue subject =
				resolver.Evaluate(text.substr(subjectStart, wordStart - 1 - subjectStart), subjectStart);
			const std::string key = resolver.KeyOf(subject);
			if (const ApiMember *member = key.empty() ? nullptr : resolver.Api().Member(key, word);
				member != nullptr && key != "Instance") {
				const std::string owner = key.starts_with("@") ? key.substr(1) : key;
				if (member->Kind == ApiMemberKind::Method || member->Kind == ApiMemberKind::Function ||
					member->Kind == ApiMemberKind::Callback) {
					return ApiSignatureLabel(
						owner + (member->Kind == ApiMemberKind::Method ? ":" : ".") + std::string(word),
						*member
					);
				}
				const std::string_view kindWord = KindWord(member->Kind);
				return (kindWord.empty() ? std::string("property") : std::string(kindWord)) + " " + owner +
					   "." + std::string(word) + ": " + member->Type;
			}
		}

		// The same narrowing `CompleteAt` does after a dot, and only that: what
		// the buffer states outright, never an inference.
		if (IsCompletionIdentifier(word) &&
			(wordStart == 0 || (text[wordStart - 1] != '.' && text[wordStart - 1] != ':'))) {
			const ResolvedValue held = resolver.Evaluate(word, wordStart);
			const std::string key = resolver.KeyOf(held);
			if (held.Destroyed) {
				return "a " + (key.empty() ? std::string("value") : key) +
					   ", by its last assignment\ndestroyed above this line";
			}
			if (!key.empty() && !key.starts_with("@") && key != "Instance" &&
				resolver.Api().Global(word) == nullptr) {
				return "a " + key + ", by its last assignment";
			}
		}

		// A property, attributed to the classes that declare it - the ones
		// whose parent does not already carry it, because `ClassInfo::
		// Properties` is the inherited span and every descendant repeats it.
		Name declaringClass;
		size_t declarers = 0;
		std::string_view propertyType;
		bool oneType = true;

		for (size_t index = 0; index < Classes::Count(); index++) {
			const ClassId id{static_cast<uint32_t>(index)};
			const ClassInfo &info = Classes::Describe(id);

			for (const PropertyDescriptor &property : info.Properties) {
				if (!property.Scriptable || !property.Name.IsValid() || property.Name.Text() != word) {
					continue;
				}

				bool inherited = false;
				if (info.Parent.IsValid()) {
					for (const PropertyDescriptor &above : Classes::Describe(info.Parent).Properties) {
						if (above.Name == property.Name) {
							inherited = true;
							break;
						}
					}
				}
				if (inherited) {
					continue;
				}

				declarers++;
				declaringClass = info.Name;
				const std::string_view described = engine::ecs::Describe(property.Type);
				oneType = oneType && (propertyType.empty() || propertyType == described);
				propertyType = described;
			}
		}

		if (declarers == 1) {
			return std::string(propertyType) + " on " + std::string(declaringClass.Text());
		}
		if (declarers > 1) {
			return oneType ? std::string(propertyType) + " on " + std::to_string(declarers) + " classes"
						   : "a property on " + std::to_string(declarers) + " classes";
		}

		return {};
	}

	std::optional<SignatureHelp>
	SignatureAt(const std::string_view text, size_t caret, const CompletionSources &sources) {
		if (sources.Domain == CompletionDomain::Shader) {
			return std::nullopt;
		}
		caret = std::min(caret, text.size());

		// Forward from a line start a bounded distance back, tracking open
		// brackets and the commas inside each, skipping strings and comments.
		constexpr size_t WINDOW = 4096;
		size_t from = 0;
		if (caret > WINDOW) {
			const size_t newline = text.find('\n', caret - WINDOW);
			from = newline == std::string_view::npos || newline >= caret ? caret : newline + 1;
		}

		struct Frame {
			size_t Open = 0;
			char Bracket = '(';
			size_t Commas = 0;
		};
		std::vector<Frame> frames;
		char quote = '\0';

		for (size_t at = from; at < caret; at++) {
			const char character = text[at];
			if (quote != '\0') {
				if (character == '\\') {
					at++;
				} else if (character == quote || (character == '\n' && quote != '`')) {
					quote = '\0';
				}
				continue;
			}
			const char next = at + 1 < text.size() ? text[at + 1] : '\0';
			if ((character == '-' && next == '-') || (character == '/' && next == '/')) {
				const size_t newline = text.find('\n', at);
				if (newline == std::string_view::npos || newline >= caret) {
					return std::nullopt;
				}
				at = newline;
				continue;
			}
			if (character == '"' || character == '\'' || character == '`') {
				quote = character;
			} else if (character == '(' || character == '[' || character == '{') {
				frames.push_back({at, character, 0});
			} else if ((character == ')' || character == ']' || character == '}') && !frames.empty()) {
				frames.pop_back();
			} else if (character == ',' && !frames.empty()) {
				frames.back().Commas++;
			}
		}

		if (frames.empty() || frames.back().Bracket != '(') {
			return std::nullopt;
		}
		const Frame frame = frames.back();

		const size_t start = ExpressionStart(text, frame.Open);
		const std::string_view callee = text.substr(start, frame.Open - start);
		if (callee.empty() || !IsCompletionWordCharacter(callee.back())) {
			return std::nullopt;
		}

		const ApiDump &api = sources.Api != nullptr ? *sources.Api : ApiDump::Engine();
		std::vector<const ApiMember *> overloads;
		std::string prefix;

		const size_t separator = callee.find_last_of(".:");
		const std::string_view name =
			separator == std::string_view::npos ? callee : callee.substr(separator + 1);

		if (separator == std::string_view::npos) {
			if (const ApiGlobal *global = api.Global(name); global != nullptr) {
				for (const ApiMember &overload : global->Overloads) {
					overloads.push_back(&overload);
				}
			}
			prefix = std::string(name);
		} else {
			ScriptResolver resolver(text, start, sources);
			const ResolvedValue receiver = resolver.Evaluate(callee.substr(0, separator), start);
			const std::string key = resolver.KeyOf(receiver);

			// Every overload on the nearest type that declares the name.
			for (const ApiType *type = key.empty() ? nullptr : api.Type(key); type != nullptr;
				 type = type->Superclass.empty() ? nullptr : api.Type(type->Superclass)) {
				for (const ApiMember &member : type->Members) {
					if (member.Name == name &&
						(member.Kind == ApiMemberKind::Method || member.Kind == ApiMemberKind::Function ||
						 member.Kind == ApiMemberKind::Callback)) {
						overloads.push_back(&member);
					}
				}
				if (!overloads.empty()) {
					break;
				}
			}
			const std::string owner = key.starts_with("@") ? key.substr(1) : key;
			prefix = owner + callee[separator] + std::string(name);
		}

		if (overloads.empty()) {
			return std::nullopt;
		}

		SignatureHelp help;
		help.Overloads = overloads.size();
		help.Label = ApiSignatureLabel(prefix, *overloads.front(), &help.Parameters);
		if (!help.Parameters.empty()) {
			help.Active = std::min(frame.Commas, help.Parameters.size() - 1);
		}
		return help;
	}
}
