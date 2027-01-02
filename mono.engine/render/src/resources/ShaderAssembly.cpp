#include "resources/EngineShaderSources.hpp"

#include <engine/render/SceneLight.hpp>
#include <engine/render/resources/ShaderAssembly.hpp>
#include <engine/scene/materials/MaterialLayout.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <initializer_list>
#include <unordered_set>
#include <vector>

namespace engine::render {
	namespace {
		// Text with comments blanked, newlines kept, so declarations are found in code only.
		std::string WithoutComments(std::string_view source) {
			std::string out(source);
			for (size_t at = 0; at + 1 < out.size();) {
				if (out[at] == '/' && out[at + 1] == '/') {
					while (at < out.size() && out[at] != '\n')
						out[at++] = ' ';
				} else if (out[at] == '/' && out[at + 1] == '*') {
					const size_t close = out.find("*/", at + 2);
					const size_t end = close == std::string::npos ? out.size() : close + 2;
					for (; at < end; ++at)
						if (out[at] != '\n') out[at] = ' ';
				} else {
					++at;
				}
			}
			return out;
		}

		bool IsWord(char letter) {
			return std::isalnum(static_cast<unsigned char>(letter)) || letter == '_';
		}

		// Whether `type name (` is declared in comment-free code.
		bool Declares(std::string_view code, std::string_view type, std::string_view name) {
			for (size_t at = code.find(type); at != std::string_view::npos; at = code.find(type, at + 1)) {
				if (at > 0 && IsWord(code[at - 1])) continue;
				size_t next = at + type.size();
				if (next >= code.size() || !std::isspace(static_cast<unsigned char>(code[next]))) continue;
				while (next < code.size() && std::isspace(static_cast<unsigned char>(code[next])))
					++next;
				if (code.substr(next, name.size()) != name) continue;
				next += name.size();
				while (next < code.size() && std::isspace(static_cast<unsigned char>(code[next])))
					++next;
				if (next < code.size() && code[next] == '(') return true;
			}
			return false;
		}

		std::string_view Trim(std::string_view text) {
			while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front())))
				text.remove_prefix(1);
			while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back())))
				text.remove_suffix(1);
			return text;
		}

		// Puts what `with(word, before, after)` gives, unless it is empty, for each whole word of `text`
		// that is no comment. `before` and `after` are the code around it, comments blanked.
		template <class With> void ReplaceWords(std::string &text, const With &with) {
			const std::string held = WithoutComments(text);
			const std::string_view code = held;
			std::string out;
			size_t copied = 0;
			for (size_t at = 0, end = 0; at < code.size(); at = std::max(end, at + 1)) {
				for (end = at; end < code.size() && IsWord(code[end]);)
					++end;
				if (end == at) continue;
				const std::string_view instead =
					with(code.substr(at, end - at), code.substr(0, at), code.substr(end));
				if (instead.empty()) continue;
				out.append(text, copied, at - copied).append(instead);
				copied = end;
			}
			text = out.append(text, copied);
		}

		// A script reads and writes the depth of its pixel as 0 at the near plane and 1 at the far one,
		// for good. The engine's own runs the other way, see `SceneDepth`. No line is added, so an error
		// still names the author's. The engine modules a script includes are part of `text`, so none of them
		// may name the depth of its pixel.
		//
		// @return Whether the text writes its depth, which `TurnWrittenDepth` then has to finish.
		bool KeepAuthorDepth(std::string &text) {
			bool writes = false;
			ReplaceWords(
				text,
				[&](std::string_view word, std::string_view before, std::string_view) -> std::string_view {
					// `in vec4 gl_FragCoord;` declares it again and reads nothing.
					if (word == "gl_FragCoord" && !Trim(before).ends_with("vec4"))
						return "vec4(gl_FragCoord.xy, 1.0 - gl_FragCoord.z, gl_FragCoord.w)";
					writes = writes || word == "gl_FragDepth";
					// What the author promises about the written depth turns with it.
					if (word == "depth_less") return "depth_greater";
					if (word == "depth_greater") return "depth_less";
					return {};
				}
			);
			return writes;
		}

		// Calls the program's own `main` from a new one that turns the depth it wrote, however it
		// returned. A depth it left alone stays the pixel's to the bit.
		std::string TurnWrittenDepth(std::string program) {
			ReplaceWords(
				program,
				[](std::string_view word, std::string_view, std::string_view after) -> std::string_view {
					return word == "main" && Trim(after).starts_with('(') ? "engineAuthorMain" : "";
				}
			);
			return program + "\nvoid main() {\n	gl_FragDepth = 1.0 - gl_FragCoord.z;\n	engineAuthorMain();\n"
							 "	gl_FragDepth = gl_FragDepth == 1.0 - gl_FragCoord.z ? gl_FragCoord.z : "
							 "1.0 - gl_FragDepth;\n}\n";
		}

		// The whole `type name(...) { ... }` definition in `text`, with a `#line`
		// naming where it came from, or empty when it is not defined there.
		std::string FunctionText(std::string_view text, std::string_view type, std::string_view name) {
			const std::string code = WithoutComments(text);
			for (size_t at = code.find(type); at != std::string::npos; at = code.find(type, at + 1)) {
				if (at > 0 && IsWord(code[at - 1])) continue;
				if (!Declares(std::string_view(code).substr(at), type, name)) break;
				size_t next = at + type.size();
				while (next < code.size() && std::isspace(static_cast<unsigned char>(code[next])))
					++next;
				if (code.compare(next, name.size(), name) != 0 ||
					(next + name.size() < code.size() && IsWord(code[next + name.size()])))
					continue;
				const size_t open = code.find_first_of("{;", next);
				if (open == std::string::npos || code[open] == ';') continue;
				size_t depth = 0, close = open;
				for (; close < code.size(); ++close) {
					if (code[close] == '{') ++depth;
					if (code[close] == '}' && --depth == 0) break;
				}
				if (close >= code.size()) return {};
				// The nearest `#line` before it says which file and line it is.
				std::string where = "#line 1 \"shader\"\n";
				size_t line = 0;
				for (size_t mark = code.rfind("#line", at); mark != std::string::npos;) {
					const size_t end = code.find('\n', mark);
					std::string_view directive = std::string_view(code).substr(mark + 5, end - mark - 5);
					directive = Trim(directive);
					const size_t space = directive.find(' ');
					uint32_t number = 1;
					std::from_chars(
						directive.data(), directive.data() + std::min(space, directive.size()), number
					);
					const std::string file(
						space == std::string_view::npos ? "" : Trim(directive.substr(space))
					);
					line = number;
					for (size_t walk = end + 1; walk < at; ++walk)
						if (code[walk] == '\n') ++line;
					where =
						"#line " + std::to_string(line) + " " + (file.empty() ? "\"shader\"" : file) + "\n";
					break;
				}
				if (line == 0) {
					line = 1;
					for (size_t walk = 0; walk < at; ++walk)
						if (code[walk] == '\n') ++line;
					where = "#line " + std::to_string(line) + " \"shader\"\n";
				}
				return where + std::string(text.substr(at, close + 1 - at)) + "\n";
			}
			return {};
		}

		// An engine vertex stage without its `#version` and `#extension` lines,
		// which the wrapper states first.
		std::string VertexBody(std::string_view stage) {
			std::string out;
			for (size_t at = 0; at < stage.size();) {
				size_t end = stage.find('\n', at);
				if (end == std::string_view::npos) end = stage.size();
				const std::string_view line = Trim(stage.substr(at, end - at));
				if (!line.starts_with("#version") && !line.starts_with("#extension")) {
					out += stage.substr(at, end - at);
					out += '\n';
				}
				at = end + 1;
			}
			return out;
		}

		// Whether an authored `Vertex` names one of these. It reaches no function but the
		// engine's, so its own text says what it may do.
		bool Names(std::string_view hook, std::initializer_list<std::string_view> names) {
			for (const std::string_view name : names)
				for (size_t at = hook.find(name); at != std::string_view::npos;
					 at = hook.find(name, at + 1)) {
					const size_t end = at + name.size();
					if ((at == 0 || !IsWord(hook[at - 1])) && (end == hook.size() || !IsWord(hook[end])))
						return true;
				}
			return false;
		}

		// Whether it may put a vertex elsewhere.
		bool PlacesVertices(std::string_view hook) {
			return Names(hook, {"Position", "MoveLocal", "Inflate", "Blow", "GrowShell"});
		}

		// Whether it gives this field of the vertex another value, a part of it as well.
		bool Writes(std::string_view hook, std::string_view field) {
			constexpr std::string_view BLANK = " \t\r\n";
			for (size_t at = hook.find(field); at != std::string_view::npos; at = hook.find(field, at + 1)) {
				size_t end = at + field.size();
				if ((at != 0 && IsWord(hook[at - 1])) || (end < hook.size() && IsWord(hook[end]))) continue;
				end = std::min(hook.find_first_not_of(BLANK, end), hook.size());
				if (end < hook.size() && hook[end] == '[') return true;
				if (end < hook.size() && hook[end] == '.')
					while (++end < hook.size() &&
						   (IsWord(hook[end]) || BLANK.find(hook[end]) != std::string_view::npos)) {}
				const std::string_view next = hook.substr(end, 2);
				if ((next.starts_with('=') && next != "==") || next == "+=" || next == "-=" || next == "*=" ||
					next == "/=" || next == "++" || next == "--")
					return true;
			}
			return false;
		}
		// Whether what it casts is not the outline of its mesh. A coat casts none, so what only
		// grows one casts its skin; see docs/engine/SHELLS.md.
		bool MovesOutline(std::string_view hook) {
			return Names(hook, {"MoveLocal", "Inflate", "Blow"}) || Writes(hook, "Position") ||
				   Writes(hook, "Shell");
		}

		struct Expansion {
			const ShaderModuleResolver &Modules;
			bool Surface = false;
			std::string Out{};
			std::string Error{};
			// Each module is expanded once, as its own include guard.
			std::unordered_set<std::string> Seen{};
			std::vector<std::string> Stack{};

			bool Fail(std::string message) {
				if (Error.empty()) Error = std::move(message);
				return false;
			}

			// Appends what engine module `module` needs, and what that needs in
			// turn, deepest first, each once.
			bool AppendNeeds(std::string_view module) {
				const auto needs = EngineModuleNeeds(module);
				if (!needs) return true;
				const std::string needed(*needs);
				if (!Seen.insert(needed).second) return true;
				return AppendNeeds(needed) && Append(needed, *EngineShaderModule(needed));
			}

			// Copies `source` with its includes expanded. `#version` is dropped in a
			// surface, whose wrapper states it.
			bool Append(std::string_view file, std::string_view source) {
				if (Stack.size() >= MAX_SHADER_INCLUDE_DEPTH)
					return Fail(std::string(file) + ": includes are nested too deeply");
				Stack.emplace_back(file);
				const std::string code = WithoutComments(source);
				if (!Surface && Stack.size() == 1) {
					// `#version` must stay the first line of a whole program.
				} else {
					Out += "#line 1 \"" + std::string(file) + "\"\n";
				}
				size_t line = 1;
				for (size_t at = 0; at < source.size(); ++line) {
					size_t end = source.find('\n', at);
					if (end == std::string_view::npos) end = source.size();
					const std::string_view bare = Trim(std::string_view(code).substr(at, end - at));
					std::string_view directive = bare;
					bool include = false, version = false;
					if (!directive.empty() && directive.front() == '#') {
						directive = Trim(directive.substr(1));
						include = directive.starts_with("include");
						version = directive.starts_with("version");
					}
					if (include) {
						const std::string_view target = Trim(directive.substr(7));
						const std::string where = std::string(file) + ":" + std::to_string(line) + ": ";
						if (target.size() < 3 || target.front() != '"' || target.back() != '"')
							return Fail(where + "#include takes a quoted module name");
						const std::string module(target.substr(1, target.size() - 2));
						if (std::find(Stack.begin(), Stack.end(), module) != Stack.end())
							return Fail(where + "'" + module + "' includes itself");
						if (Seen.insert(module).second) {
							if (Seen.size() > MAX_SHADER_INCLUDES) return Fail(where + "too many includes");
							if (const auto engine = EngineShaderModule(module)) {
								// engine/wrinkle stands alone, so a whole program may
								// name it; every other engine module needs a surface.
								if (!Surface && module != "engine/wrinkle") {
									return Fail(
										where + "'" + module +
										"' needs a Surface function, not a whole program"
									);
								}
								// The wrapper holds surface, brdf and pass already;
								// the rain modules come in when asked, after what they need.
								if (!AppendNeeds(module)) return false;
								if (!AlwaysPresentEngineModule(module) && !Append(module, *engine))
									return false;
							} else if (const auto text = Modules ? Modules(module) : std::nullopt) {
								if (!Append(module, *text)) return false;
							} else {
								return Fail(where + "no ShaderModule named '" + module + "'");
							}
						}
						Out += "#line " + std::to_string(line + 1) + " \"" + std::string(file) + "\"\n";
					} else if (version && (Surface || Stack.size() > 1)) {
						Out += '\n';
					} else {
						Out += source.substr(at, end - at);
						Out += '\n';
					}
					if (Out.size() > MAX_SHADER_AUTHOR_BYTES)
						return Fail(std::string(file) + ": the shader is too large");
					at = end + 1;
				}
				Stack.pop_back();
				return true;
			}
		};
	}

	namespace {
		// One engine module: its text, whether every surface already holds
		// it, and the module it needs included first.
		struct EngineModule {
			std::string_view Name;
			const std::string_view *Text;
			bool AlwaysPresent;
			std::string_view Needs;
		};

		// Sorted by name for the lookup.
		constexpr std::array<EngineModule, 11> ENGINE_MODULES{{
			{"engine/brdf", &ENGINE_BRDF_GLSL, true, {}},
			{"engine/ground", &ENGINE_GROUND_GLSL, false, {}},
			{"engine/look", &ENGINE_LOOK_GLSL, false, {}},
			{"engine/pass", &ENGINE_PASS_GLSL, true, {}},
			{"engine/rain", &ENGINE_RAIN_GLSL, false, {}},
			{"engine/raindrops", &ENGINE_RAINDROPS_GLSL, false, "engine/wet"},
			{"engine/scatter", &ENGINE_SCATTER_GLSL, false, "engine/shell"},
			{"engine/shell", &ENGINE_SHELL_GLSL, false, {}},
			{"engine/surface", &ENGINE_SURFACE_GLSL, true, {}},
			{"engine/wet", &ENGINE_WET_GLSL, false, "engine/rain"},
			{"engine/wrinkle", &ENGINE_WRINKLE_GLSL, false, {}},
		}};

		const EngineModule *FindEngineModule(std::string_view name) {
			const auto found = std::ranges::lower_bound(ENGINE_MODULES, name, {}, &EngineModule::Name);
			return found != ENGINE_MODULES.end() && found->Name == name ? &*found : nullptr;
		}
	}

	std::optional<std::string_view> EngineShaderModule(std::string_view name) {
		const EngineModule *module = FindEngineModule(name);
		if (module == nullptr) return std::nullopt;
		return *module->Text;
	}

	bool AlwaysPresentEngineModule(std::string_view name) {
		const EngineModule *module = FindEngineModule(name);
		return module != nullptr && module->AlwaysPresent;
	}

	std::optional<std::string_view> EngineModuleNeeds(std::string_view name) {
		const EngineModule *module = FindEngineModule(name);
		if (module == nullptr || module->Needs.empty()) return std::nullopt;
		return module->Needs;
	}

	ShaderAssembly
	AssembleShader(std::string_view name, std::string_view source, const ShaderModuleResolver &modules) {
		ShaderAssembly result;
		const std::string code = WithoutComments(source);
		const bool main = Declares(code, "void", "main");
		result.Surface = !main && Declares(code, "void", "Surface");
		result.Compute = !main && !result.Surface && Declares(code, "void", "Compute");
		result.Pass = !main && !result.Surface && (result.Compute || Declares(code, "vec4", "Pass"));
		result.Lit = result.Surface && Declares(code, "vec3", "Light");
		Expansion expansion{.Modules = modules, .Surface = result.Surface || result.Pass};
		const std::string label = name.empty() ? std::string("shader") : std::string(name);
		if (!expansion.Append(label, source)) {
			result.Error = std::move(expansion.Error);
			return result;
		}
		// `Time` of any input, the engine's own values, and the wind, which reads its clock itself.
		if (result.Surface || result.Pass) {
			const std::string words = WithoutComments(expansion.Out);
			result.Timed = std::ranges::any_of(
				std::array<std::string_view, 3>{"Time", "lighting", "WindSway"},
				[&](std::string_view word) { return words.find(word) != std::string::npos; }
			);
		}
		// A pass covers the picture and has no place in the scene.
		const bool writesDepth = !result.Pass && KeepAuthorDepth(expansion.Out);
		// A Light can live in a module the script includes.
		if (result.Surface && !result.Lit)
			result.Lit = Declares(WithoutComments(expansion.Out), "vec3", "Light");
		result.Content = !main && !result.Surface && !result.Pass && Declares(code, "vec4", "Content");
		if (result.Content) {
			// The hook is the script's only text; the engine program around it
			// owns its bindings, so a content shader declares no values of its own.
			const scene::MaterialLayout layout = scene::ParseMaterialLayout(source);
			if (!layout.Error.empty() || !layout.Parameters.empty() || !layout.Textures.empty() ||
				!layout.Images.empty()) {
				result.Error = label + ": a content shader declares no parameters, textures or images";
				return result;
			}
			const std::array<std::string_view, CONTENT_PROGRAM_COUNT> programs{
				PARTICLE_FRAG,
				GPU_PARTICLE_FIELD_FRAG,
				ENVIRONMENT_CLOUDS_COMP,
				WEATHER_RECONSTRUCT_COMP,
				PARTICLE_LAYER_FRAG,
				WEATHER_FALLBACK_FRAG
			};
			for (size_t index = 0; index < programs.size(); ++index) {
				// The engine program after its `#version` line, then the hook.
				const std::string_view program = programs[index];
				const size_t after = program.find('\n') + 1;
				std::string text = "#version 450\n#extension GL_GOOGLE_cpp_style_line_directive : require\n"
								   "#define CONTENT_HOOK\n";
				text += program.substr(after);
				text += "\n#line 1 \"" + label + "\"\n";
				text += expansion.Out;
				result.ContentPrograms[index] = std::move(text);
			}
			result.Forward = result.ContentPrograms[0];
			return result;
		}
		if (!result.Surface && !result.Pass) {
			if (expansion.Seen.empty()) {
				result.Forward = std::move(expansion.Out);
			} else {
				// Named #line directives need the extension, after `#version`.
				const std::string &text = expansion.Out;
				const size_t version = text.find("#version");
				const size_t after = version == std::string::npos ? 0 : text.find('\n', version) + 1;
				result.Forward = text.substr(0, after) +
								 "#extension GL_GOOGLE_cpp_style_line_directive : require\n#line 2 \"" +
								 label + "\"\n" + text.substr(after);
			}
			if (writesDepth) result.Forward = TurnWrittenDepth(std::move(result.Forward));
			return result;
		}
		// Declared names become globals read from the part's values. Only the
		// script's own declarations count, which is what `SetMaterialParameter` reads.
		const scene::MaterialLayout layout = scene::ParseMaterialLayout(source);
		if (!layout.Error.empty()) {
			result.Error = label + ":" + layout.Error;
			return result;
		}
		if (result.Pass && !layout.Textures.empty()) {
			result.Error = label + ": a pass has no textures of its own";
			return result;
		}
		if (!result.Pass && !layout.Images.empty()) {
			result.Error = label + ": only a pass reads named images";
			return result;
		}
		result.Images = layout.Images;
		result.Shells = layout.Shells;
		const bool shelled = layout.Shells.Count != 0;
		if (shelled && (!result.Surface || !Declares(WithoutComments(expansion.Out), "void", "Vertex"))) {
			result.Error = label + ": shells need a Surface and a Vertex that moves v.Position by v.Shell";
			return result;
		}
		std::string declared;
		// Whether the program is the one for pieces found ahead; see `ShaderBuild::Program`.
		if (layout.Shells.Points) declared += "layout(constant_id = 0) const bool surfacePoint = false;\n";
		for (size_t slot = 0; slot < layout.Textures.size(); ++slot) {
			const std::string &texture = layout.Textures[slot];
			const uint32_t layers = slot < layout.TextureLayers.size() ? layout.TextureLayers[slot] : 0;
			declared += "layout(set = 2, binding = " + std::to_string(11 + slot) + ") uniform " +
						(layers > 0 ? "sampler2DArray " : "sampler2D ") + texture + ";\n";
			// An array is read as `texture(name, vec3(uv, layer))`.
			if (layers > 0)
				declared += "int " + texture + "Layers() { return " + std::to_string(layers) + "; }\n";
			declared += "bool " + texture + "Bound() { return lighting.ParameterState." +
						(slot == 0 ? "y" : "z") + " > 0.5; }\n";
		}
		for (size_t slot = 0; slot < layout.Images.size(); ++slot) {
			const std::string scale =
				std::string("lighting.ImageScale") + (slot < 2 ? "0." : "1.") + (slot % 2 == 0 ? "xy" : "zw");
			// An image no pass drew this frame reads as zero.
			declared += "vec4 " + layout.Images[slot] + "(vec2 uv) { return " + scale +
						".x > 0.0 ? texture(passImage" + std::to_string(slot) + ", uv * " + scale +
						") : vec4(0.0); }\n";
		}
		for (const scene::MaterialParameter &parameter : layout.Parameters) {
			static constexpr std::array<std::string_view, 4> TYPES{"float", "vec2", "vec3", "vec4"};
			const std::string type(TYPES[parameter.Components - 1]);
			std::string fallback = type + "(";
			for (uint32_t index = 0; index < parameter.Components; ++index) {
				char text[48];
				const auto written = std::to_chars(
					text, text + sizeof(text), parameter.Default[index], std::chars_format::scientific
				);
				fallback += (index == 0 ? "" : ", ") + std::string(text, written.ptr);
			}
			const std::string from = "lighting.Parameter" + std::to_string(parameter.Offset / 4) + "." +
									 std::string("xyzw").substr(parameter.Offset % 4, parameter.Components);
			declared += type + " " + parameter.Name + " = (int(lighting.ParameterState.x + 0.5) >> " +
						std::to_string(parameter.Offset) + " & 1) != 0 ? " + from + " : " + fallback + ");\n";
		}
		if (result.Surface && Declares(WithoutComments(expansion.Out), "void", "Vertex")) {
			const std::string vertex = FunctionText(expansion.Out, "void", "Vertex");
			if (vertex.empty()) {
				result.Error = label + ": Vertex is declared but not defined";
				return result;
			}
			// The fragment stages never see it; blanked so their lines still match.
			const std::string body =
				vertex.substr(vertex.find('\n') + 1, vertex.size() - vertex.find('\n') - 2);
			const size_t at = expansion.Out.find(body);
			if (at != std::string::npos)
				for (size_t index = at; index < at + body.size(); ++index)
					if (expansion.Out[index] != '\n') expansion.Out[index] = ' ';
			// Parameters only: a vertex stage samples no material texture. A motion stage
			// takes them twice, so there they are declared apart from being read.
			std::string values, names, reads;
			for (const scene::MaterialParameter &parameter : layout.Parameters) {
				const size_t declaredAt =
					declared.find(" " + parameter.Name + " = (int(lighting.ParameterState");
				const size_t start = declared.rfind('\n', declaredAt);
				const size_t end = declared.find('\n', declaredAt);
				values += declared.substr(
					start == std::string::npos ? 0 : start + 1,
					end - (start == std::string::npos ? 0 : start + 1) + 1
				);
				const std::string_view line = std::string_view(declared).substr(declaredAt, end - declaredAt);
				names += declared.substr(start == std::string::npos ? 0 : start + 1, declaredAt - start - 1) +
						 " " + parameter.Name + ";\n";
				reads += "	" + std::string(Trim(line)) + "\n";
			}
			const std::string hook = WithoutComments(vertex);
			const bool places = PlacesVertices(hook);
			// The outline a part casts is that of its vertices and of the holes its picture cuts.
			const bool outlines = MovesOutline(hook) || Names(hook, {"UV"});
			const std::array<std::pair<std::string_view, int>, VERTEX_STAGE_COUNT> stages{{
				{OPAQUE_VERTEX_GLSL, 1},
				{PACKED_OPAQUE_VERTEX_GLSL, 2},
				{SHADOW_VERTEX_GLSL, 1},
				{PACKED_SHADOW_VERTEX_GLSL, 2},
				{OPAQUE_VERTEX_GLSL, 1},
				{PACKED_OPAQUE_VERTEX_GLSL, 2},
				{VELOCITY_VERTEX_GLSL, 1},
				{PACKED_VELOCITY_VERTEX_GLSL, 2},
			}};
			for (size_t index = 0; index < stages.size(); ++index) {
				const bool motion = index >= size_t(VertexStage::Velocity);
				const bool fin = index == size_t(VertexStage::Fin) || index == size_t(VertexStage::PackedFin);
				if (motion && !places) break;
				if (fin && !shelled) continue;
				if (!outlines &&
					(index == size_t(VertexStage::Shadow) || index == size_t(VertexStage::PackedShadow)))
					continue;
				std::string text = "#version 450\n#extension GL_GOOGLE_cpp_style_line_directive : require\n";
				if (motion) text += "#define VERTEX_MOTION\n";
				if (fin) text += "#define FIN_VERTEX\n";
				if (shelled) text += "#define SURFACE_SHELLS\n";
				text += "#define AUTHORED_VERTEX\n#define VERTEX_VALUES_BINDING " +
						std::to_string(stages[index].second) + "\n#line 1 \"engine/vertex\"\n";
				text += ENGINE_VERTEX_GLSL;
				text += '\n';
				text += motion ? names : values;
				text += vertex;
				if (motion) text += "void ReadVertexParameters() {\n" + reads + "}\n";
				text += "#line 1 \"engine/vertex-main\"\n";
				text += VertexBody(stages[index].first);
				result.Vertex[index] = std::move(text);
			}
		}
		if (result.Pass) {
			result.Forward = "#version 450\n#extension GL_GOOGLE_cpp_style_line_directive : require\n";
			if (result.Compute) result.Forward += "#define PASS_COMPUTE\n";
			result.Forward += ENGINE_PASS_GLSL;
			result.Forward += declared;
			result.Forward += expansion.Out;
			if (result.Compute) {
				result.Forward += "\n#line 1 \"engine/pass\"\nvoid main() {\n"
								  "	ivec2 pixel = ivec2(gl_GlobalInvocationID.xy);\n"
								  "	if (any(greaterThanEqual(pixel, OutputSize()))) return;\n"
								  "	PassInput i;\n	i.UV = (vec2(pixel) + 0.5) / lighting.Output.xy;\n"
								  "	i.Texel = lighting.Target.zw;\n	i.Depth = Depth(i.UV);\n"
								  "	i.PixelsPerUnit = lighting.View.y / max(i.Depth, 1e-4);\n"
								  "	i.Time = lighting.View.x;\n	Compute(i, pixel);\n}\n";
			} else {
				result.Forward += "\n#line 1 \"engine/pass\"\nvoid main() {\n"
								  "	PassInput i;\n	i.UV = inUv;\n	i.Texel = lighting.Target.zw;\n"
								  "	i.Depth = Depth(inUv);\n"
								  "	i.PixelsPerUnit = lighting.View.y / max(i.Depth, 1e-4);\n"
								  "	i.Time = lighting.View.x;\n	outColour = Pass(i);\n}\n";
			}
			return result;
		}
		const auto wrap = [&](bool gbuffer, bool bake = false) {
			std::string text = "#version 450\n#extension GL_GOOGLE_cpp_style_line_directive : require\n";
			text += "#define AUTHORED_SURFACE\n#define MAX_LIGHTS " + std::to_string(MAX_SCENE_LIGHTS) + "\n";
			if (result.Lit) text += "#define SURFACE_LIT\n";
			if (gbuffer) text += "#define SURFACE_GBUFFER\n";
			if (bake) text += "#define SURFACE_BAKE\n";
			if (shelled) text += "#define SURFACE_SHELLS\n";
			text += SURFACE_SHADING_GLSL;
			text += "\n#line 1 \"engine/brdf\"\n";
			text += ENGINE_BRDF_GLSL;
			text += "\n#line 1 \"engine/surface\"\n";
			text += ENGINE_SURFACE_GLSL;
			text += '\n';
			text += declared;
			text += expansion.Out;
			text += "\n#line 1 \"engine/surface-main\"\n";
			text += writesDepth ? TurnWrittenDepth(std::string(ENGINE_SURFACE_MAIN_GLSL))
								: std::string(ENGINE_SURFACE_MAIN_GLSL);
			return text;
		};
		result.Forward = wrap(false);
		result.GBuffer = wrap(true);
		result.Bake = wrap(false, true);
		return result;
	}
}
