#include <engine/core/Chars.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/content/Shaders.hpp>
#include <engine/scene/materials/MaterialGraphs.hpp>
#include <engine/scene/materials/MaterialLayers.hpp>
#include <engine/scene/materials/MaterialLayout.hpp>
#include <engine/scene/materials/MaterialRef.hpp>
#include <engine/scene/materials/Materials.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <optional>
#include <unordered_set>

namespace engine::scene {
	namespace {
		constexpr GraphOperation OPERATIONS[] = {
			{"abs", "abs", {"x"}},
			{"add", "+", {"a", "b"}},
			{"call", "", {"function"}, GraphRule::Call},
			{"clamp", "clamp", {"x", "low", "high"}},
			{"cos", "cos", {"x"}},
			{"cross", "cross", {"a", "b"}, GraphRule::Cross},
			{"distance", "distance", {"a", "b"}, GraphRule::Scalar},
			{"div", "/", {"a", "b"}},
			{"dot", "dot", {"a", "b"}, GraphRule::Scalar},
			{"exp", "exp", {"x"}},
			{"floor", "floor", {"x"}},
			{"fract", "fract", {"x"}},
			{"length", "length", {"x"}, GraphRule::Scalar},
			{"max", "max", {"a", "b"}},
			{"min", "min", {"a", "b"}},
			{"mix", "mix", {"a", "b", "t"}},
			{"mod", "mod", {"x", "by"}},
			{"mul", "*", {"a", "b"}},
			{"noise", "", {"at", "scale"}, GraphRule::Noise},
			{"normalize", "normalize", {"x"}},
			{"normalmap", "", {"map"}, GraphRule::NormalMap},
			{"oneminus", "", {"x"}},
			{"pow", "pow", {"x", "power"}},
			{"reflect", "reflect", {"view", "normal"}, GraphRule::Cross},
			{"sample", "", {"texture", "uv"}, GraphRule::Sample},
			{"saturate", "", {"x"}},
			{"sin", "sin", {"x"}},
			{"smoothstep", "smoothstep", {"low", "high", "x"}},
			{"sqrt", "sqrt", {"x"}},
			{"step", "step", {"edge", "x"}},
			{"sub", "-", {"a", "b"}},
			{"vec2", "vec2", {"x", "y"}, GraphRule::Construct},
			{"vec3", "vec3", {"x", "y", "z"}, GraphRule::Construct},
			{"vec4", "vec4", {"x", "y", "z", "w"}, GraphRule::Construct},
		};
		static_assert(std::ranges::is_sorted(OPERATIONS, {}, &GraphOperation::Name));

		constexpr GraphValue INPUTS[] = {
			{"uv", "i.UV", 2},
			{"meshuv", "i.MeshUV", 2},
			{"normal", "i.Normal", 3},
			{"position", "i.WorldPosition", 3},
			{"view", "i.View", 3},
			{"time", "i.Time", 1},
			{"tint", "i.Tint", 4},
			{"attribute0", "i.Attributes[0]", 4},
			{"attribute1", "i.Attributes[1]", 4},
			{"attribute2", "i.Attributes[2]", 4},
			{"attribute3", "i.Attributes[3]", 4},
		};

		constexpr GraphValue FIELDS[] = {
			{"Albedo", "Albedo", 3},
			{"Normal", "Normal", 3},
			{"Roughness", "Roughness", 1},
			{"Metalness", "Metalness", 1},
			{"Occlusion", "Occlusion", 1},
			{"Specular", "Specular", 1},
			{"Emissive", "Emissive", 3},
			{"Alpha", "Alpha", 1},
			{"Height", "Height", 1},
			{"User", "User", 1},
			{"Custom0", "Custom[0]", 4},
			{"Custom1", "Custom[1]", 4},
			{"Custom2", "Custom[2]", 4},
			{"Custom3", "Custom[3]", 4},
		};

		const GraphValue *FindValue(std::span<const GraphValue> values, std::string_view name) {
			const auto found = std::ranges::find(values, name, &GraphValue::Name);
			return found == values.end() ? nullptr : &*found;
		}

		// float is 1, vec2 to vec4 are 2 to 4.
		using Width = uint32_t;

		std::string TypeName(Width width) {
			return width == 1 ? "float" : "vec" + std::to_string(width);
		}

		std::optional<Width> TypeOf(std::string_view word) {
			if (word == "float") return 1;
			if (word == "vec2") return 2;
			if (word == "vec3") return 3;
			if (word == "vec4") return 4;
			return std::nullopt;
		}

		bool Identifier(std::string_view word) {
			if (word.empty() || !(std::isalpha(static_cast<unsigned char>(word[0])) || word[0] == '_'))
				return false;
			return std::all_of(word.begin(), word.end(), [](char c) {
				return std::isalnum(static_cast<unsigned char>(c)) || c == '_';
			});
		}

		std::string_view TrimGraphText(std::string_view text) {
			while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front())))
				text.remove_prefix(1);
			while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back())))
				text.remove_suffix(1);
			return text;
		}

		// Tokens of one statement: words, numbers, brackets and `=`.
		std::vector<std::string> Tokens(std::string_view text) {
			const auto space = [](char c) { return std::isspace(static_cast<unsigned char>(c)) || c == ','; };
			const auto mark = [](char c) { return c == '(' || c == ')' || c == '='; };
			std::vector<std::string> out;
			for (size_t at = 0; at < text.size();) {
				if (space(text[at])) {
					++at;
					continue;
				}
				size_t end = at + 1;
				if (!mark(text[at]))
					while (end < text.size() && !space(text[end]) && !mark(text[end]))
						++end;
				out.emplace_back(text.substr(at, end - at));
				at = end;
			}
			return out;
		}

		// An operation and its operands, up to a closing bracket or the end.
		bool ParseExpression(
			const std::vector<std::string> &tokens,
			size_t &at,
			size_t depth,
			GraphExpression &out,
			std::string &error
		) {
			if (depth > MAX_GRAPH_DEPTH) {
				error = "an expression nests more than " + std::to_string(MAX_GRAPH_DEPTH) + " deep";
				return false;
			}
			if (at >= tokens.size() || tokens[at] == ")") {
				error = "an expression is missing";
				return false;
			}
			if (FindGraphOperation(tokens[at]) != nullptr) out.Operation = tokens[at++];
			while (at < tokens.size() && tokens[at] != ")") {
				GraphOperand operand;
				if (tokens[at] == "=") {
					error = "'=' is left over";
					return false;
				}
				if (tokens[at] == "(") {
					++at;
					if (!ParseExpression(tokens, at, depth + 1, operand.Nested.emplace_back(), error))
						return false;
					if (at >= tokens.size()) {
						error = "a bracket is not closed";
						return false;
					}
				} else {
					operand.Text = tokens[at];
				}
				++at;
				out.Operands.push_back(std::move(operand));
			}
			return true;
		}

		constexpr std::string_view FUNCTION_FORM = "a function is `function type Name type argument...`";

		// Fills everything but Line and Raw.
		void ParseStatement(std::string_view text, GraphStatement &out) {
			const size_t remark = std::min(text.find('#'), text.size());
			const size_t place = std::min(text.find("#@"), text.size());
			const std::vector<std::string> tokens = Tokens(text.substr(0, remark));
			if (tokens.empty()) return;
			if (place < text.size()) out.Positions = ParseGraphPositions(text.substr(place + 2));
			if (remark < place) out.Remark = TrimGraphText(text.substr(remark + 1, place - remark - 1));
			const std::string &kind = tokens[0];
			using enum GraphStatementKind;
			const auto expression = [&](size_t at) {
				if (!ParseExpression(tokens, at, 0, out.Value, out.Error)) return;
				if (at != tokens.size()) out.Error = "'" + tokens[at] + "' is left over";
			};
			if (kind == "parameter") {
				out.Kind = Parameter;
				if (tokens.size() < 3 || !TypeOf(tokens[1]) || !Identifier(tokens[2]) ||
					(tokens.size() > 3 && (tokens[3] != "=" || tokens.size() == 4))) {
					out.Error = "a parameter is `parameter float|vec2|vec3|vec4 name = value`";
					return;
				}
				out.Type = tokens[1];
				out.Name = tokens[2];
				for (size_t at = 4; at < tokens.size(); ++at)
					out.Default += (at == 4 ? "" : ", ") + tokens[at];
			} else if (kind == "texture") {
				out.Kind = Texture;
				if (tokens.size() != 2 || !Identifier(tokens[1])) {
					out.Error = "a texture is `texture name`";
					return;
				}
				out.Name = tokens[1];
			} else if (kind == "keyword") {
				out.Kind = Keyword;
				if (tokens.size() != 2 || !Identifier(tokens[1])) {
					out.Error = "a keyword is `keyword NAME`";
					return;
				}
				out.Name = tokens[1];
			} else if (kind == "base") {
				out.Kind = Base;
				if (tokens.size() != 2 || (tokens[1] != "default" && tokens[1] != "none")) {
					out.Error = "base is `base default` or `base none`";
					return;
				}
				out.Name = tokens[1];
			} else if (kind == "function") {
				out.Kind = Function;
				if (tokens.size() < 3 || tokens.size() % 2 == 0 || !TypeOf(tokens[1]) ||
					!Identifier(tokens[2])) {
					out.Error = FUNCTION_FORM;
					return;
				}
				out.Type = tokens[1];
				out.Name = tokens[2];
				for (size_t at = 3; at < tokens.size(); at += 2) {
					if (!TypeOf(tokens[at]) || !Identifier(tokens[at + 1])) {
						out.Error = FUNCTION_FORM;
						return;
					}
					out.Arguments.emplace_back(tokens[at], tokens[at + 1]);
				}
			} else if (kind == "return") {
				out.Kind = Return;
				expression(1);
			} else if (kind == "discard") {
				out.Kind = Discard;
				expression(1);
			} else if (kind == "node") {
				out.Kind = Node;
				if (tokens.size() < 4 || !Identifier(tokens[1]) || tokens[2] != "=") {
					out.Error = "a node is `node name = op operands...`";
					return;
				}
				out.Name = tokens[1];
				expression(3);
			} else if (kind == "output" || kind.starts_with("output@")) {
				out.Kind = Output;
				if (kind.size() > 6) out.Keyword = kind.substr(7);
				if (tokens.size() < 4 || tokens[2] != "=" || (kind.size() > 6 && !Identifier(out.Keyword))) {
					out.Error = "an output is `output Field = ...` or `output@KEYWORD Field = ...`";
					return;
				}
				out.Name = tokens[1];
				expression(3);
			} else {
				out.Kind = Node;
				out.Error = "unknown statement '" + kind + "'";
			}
		}

		// A value an expression produced: its GLSL and its width.
		struct Value {
			std::string Code;
			Width Type = 1;
		};

		// The arguments and result of one of the document's functions.
		struct Signature {
			std::vector<Width> Arguments;
			Width Result = 1;
		};

		struct Compiler {
			std::string Name;
			std::string Declarations;
			std::string Includes;
			std::string Functions;
			std::string Body;
			std::vector<GraphProblem> Problems;
			size_t Line = 0;
			std::unordered_map<std::string, Value> Symbols;
			// The document's symbols, put away while a function's own are in use.
			std::unordered_map<std::string, Value> Outer;
			// Names whose statement failed, so what reads one is not blamed.
			std::unordered_set<std::string> Broken;
			std::unordered_map<std::string, Signature> Signatures;
			std::vector<std::string> Textures;
			std::vector<std::string> Keywords;
			std::string InFunction;
			bool NoiseUsed = false;
			bool BaseNone = false;
			bool Started = false;
			size_t Nodes = 0;

			// Each line reports its first mistake.
			std::nullopt_t Fail(std::string reason) {
				if (Problems.empty() || Problems.back().Line != Line)
					Problems.push_back({Line, std::move(reason)});
				return std::nullopt;
			}

			std::string LineMark() const {
				return "#line " + std::to_string(Line) + " \"" + Name + "\"\n";
			}

			// Widens a float to `width`; a vector must already be that width.
			std::optional<std::string> To(const Value &value, Width width, std::string_view what) {
				if (value.Type == width) return value.Code;
				if (value.Type == 1) return TypeName(width) + "(" + value.Code + ")";
				return Fail(
					std::string(what) + " is " + TypeName(value.Type) + " where " + TypeName(width) +
					" is needed"
				);
			}

			std::optional<Value> Swizzle(Value value, std::string_view swizzle) {
				if (swizzle.empty()) return value;
				if (swizzle.size() > 4) return Fail("a swizzle takes at most four of x, y, z and w");
				for (const char c : swizzle) {
					const size_t index = std::string_view("xyzw").find(c);
					const size_t colour = std::string_view("rgba").find(c);
					const size_t at = index != std::string_view::npos ? index : colour;
					if (at == std::string_view::npos || at >= value.Type)
						return Fail("'" + std::string(swizzle) + "' reaches past a " + TypeName(value.Type));
				}
				return Value{
					"(" + value.Code + ")." + std::string(swizzle), static_cast<Width>(swizzle.size())
				};
			}

			// A number, or a name with an optional swizzle.
			std::optional<Value> Word(const std::string &word) {
				double number = 0;
				const auto parsed = core::FromChars(word.data(), word.data() + word.size(), number);
				if (parsed.ec == std::errc{} && parsed.ptr == word.data() + word.size()) {
					if (!std::isfinite(number)) return Fail("'" + word + "' is not a number");
					std::string code = word;
					if (code.find_first_of(".eE") == std::string::npos) code += ".0";
					return Value{"(" + code + ")", 1};
				}
				const size_t dot = word.find('.');
				const std::string head = word.substr(0, dot);
				const std::string_view rest =
					dot == std::string::npos ? std::string_view{} : std::string_view(word).substr(dot + 1);
				const bool reserved = head == "base" || FindValue(INPUTS, head) != nullptr;
				if (reserved && !InFunction.empty() && !Symbols.contains(head))
					return Fail("a function sees its arguments only; pass '" + head + "' in");
				if (head == "base") {
					const size_t next = rest.find('.');
					const std::string field(rest.substr(0, next));
					const GraphValue *found = FindValue(FIELDS, field);
					if (found == nullptr) return Fail("the surface has no field '" + field + "'");
					return Swizzle(
						{"base." + std::string(found->Code), found->Width},
						next == std::string_view::npos ? std::string_view{} : rest.substr(next + 1)
					);
				}
				if (const auto symbol = Symbols.find(head); symbol != Symbols.end())
					return Swizzle(symbol->second, rest);
				if (const GraphValue *input = FindValue(INPUTS, head))
					return Swizzle({std::string(input->Code), input->Width}, rest);
				if (Broken.contains(head)) return std::nullopt;
				if (Outer.contains(head))
					return Fail("a function sees its arguments only; pass '" + head + "' in");
				return Fail("nothing called '" + head + "'");
			}

			std::optional<Value> Operand(const GraphOperand &operand) {
				return operand.Nested.empty() ? Word(operand.Text) : Expression(operand.Nested.front());
			}

			// `operands` as a GLSL call. Null `widths` leaves the types to the compiler.
			std::optional<std::string> Arguments(
				std::span<const GraphOperand> operands,
				const std::vector<Width> *widths,
				const std::string &function
			) {
				if (widths != nullptr && widths->size() != operands.size())
					return Fail(
						"'" + function + "' takes " + std::to_string(widths->size()) + " arguments, not " +
						std::to_string(operands.size())
					);
				std::string code = function + "(";
				for (size_t index = 0; index < operands.size(); ++index) {
					const auto value = Operand(operands[index]);
					if (!value) return std::nullopt;
					const auto text =
						widths == nullptr ? value->Code : To(*value, (*widths)[index], "an argument");
					if (!text) return std::nullopt;
					code += (index ? ", " : "") + *text;
				}
				return code + ")";
			}

			std::optional<Value> Call(const std::vector<GraphOperand> &operands) {
				const auto word = [&](size_t index) {
					return index < operands.size() ? operands[index].Text : std::string{};
				};
				const auto rest = [&](size_t count) { return std::span(operands).subspan(count); };
				// One of this document's, whose types are known.
				if (!TypeOf(word(0))) {
					const std::string name = word(0);
					if (name.empty()) return Fail("call takes a function, or a type and Module.Function");
					const auto found = Signatures.find(name);
					if (found == Signatures.end()) {
						if (Broken.contains(name)) return std::nullopt;
						return Fail("no function called '" + name + "' above this line");
					}
					const auto code = Arguments(rest(1), &found->second.Arguments, name);
					if (!code) return std::nullopt;
					return Value{*code, found->second.Result};
				}
				const std::string target = word(1);
				const size_t dot = target.rfind('.');
				const std::string function = dot == std::string::npos ? "" : target.substr(dot + 1);
				if (dot == 0 || !Identifier(function)) return Fail("call takes a type and Module.Function");
				// The name goes inside an `#include "..."`.
				const std::string module = target.substr(0, dot);
				if (module.find_first_of("\"\\") != std::string::npos)
					return Fail("a module's name holds no quote");
				if (!InFunction.empty()) return Fail("a function calls this document's functions only");
				const std::string include = "#include \"" + module + "\"\n";
				if (Includes.find(include) == std::string::npos) Includes += include;
				const auto code = Arguments(rest(2), nullptr, function);
				if (!code) return std::nullopt;
				return Value{*code, *TypeOf(word(0))};
			}

			std::optional<Value> Expression(const GraphExpression &expression) {
				const std::vector<GraphOperand> &operands = expression.Operands;
				const std::string &op = expression.Operation;
				if (op.empty()) {
					if (operands.empty()) return Fail("an operand is missing");
					if (operands.size() > 1) {
						// The first word is most likely an operation somebody misspelled.
						const auto first = Operand(operands[0]);
						if (!first) return std::nullopt;
						return Fail(
							"'" + (operands[1].Nested.empty() ? operands[1].Text : "(") + "' is left over"
						);
					}
					return Operand(operands[0]);
				}
				// A node may be called what a later version made an operation.
				if (operands.empty() && Symbols.contains(op)) return Word(op);
				const GraphOperation &operation = *FindGraphOperation(op);
				if (operation.Rule == GraphRule::Call) return Call(operands);
				const bool construct = operation.Rule == GraphRule::Construct;
				const size_t count = operation.Count();
				if (operands.empty() || (!construct && operands.size() < count))
					return Fail("an operand is missing");
				if (operands.size() > count)
					return Fail(
						"'" + (operands[count].Nested.empty() ? operands[count].Text : "(") + "' is left over"
					);
				if (operation.Rule == GraphRule::Sample) {
					const std::string &texture = operands[0].Text;
					if (std::find(Textures.begin(), Textures.end(), texture) == Textures.end())
						return Fail("sample takes a declared texture");
					if (!InFunction.empty()) return Fail("a function samples no texture; pass the value in");
					const auto uv = Operand(operands[1]);
					if (!uv) return std::nullopt;
					if (uv->Type != 2) return Fail("sample takes vec2 coordinates");
					return Value{
						"(" + texture + "Bound() ? texture(" + texture + ", " + uv->Code + ") : vec4(0.0))", 4
					};
				}
				std::vector<Value> values;
				Width widest = 1, total = 0;
				for (const GraphOperand &operand : operands) {
					auto value = Operand(operand);
					if (!value) return std::nullopt;
					widest = std::max(widest, value->Type);
					total += value->Type;
					values.push_back(std::move(*value));
				}
				const auto list = [&](Width width) -> std::optional<std::string> {
					std::string code;
					for (const Value &value : values) {
						const auto text = width == 0 ? value.Code : To(value, width, op + "'s operand");
						if (!text) return std::nullopt;
						code += (code.empty() ? "" : ", ") + *text;
					}
					return std::string(operation.Code) + "(" + code + ")";
				};
				switch (operation.Rule) {
				case GraphRule::Widest: {
					if (op == "saturate") return Value{"clamp(" + values[0].Code + ", 0.0, 1.0)", widest};
					if (op == "oneminus") return Value{"(1.0 - " + values[0].Code + ")", widest};
					if (operation.Code.size() != 1) {
						const auto code = list(widest);
						if (!code) return std::nullopt;
						return Value{*code, widest};
					}
					const auto left = To(values[0], widest, op + "'s operand");
					const auto right = To(values[1], widest, op + "'s operand");
					if (!left || !right) return std::nullopt;
					return Value{
						"(" + *left + " " + std::string(operation.Code) + " " + *right + ")", widest
					};
				}
				case GraphRule::Scalar:
					if (values.size() == 2 && values[0].Type != values[1].Type)
						return Fail(op + " takes two of one width");
					return Value{*list(0), 1};
				case GraphRule::Cross:
					if (values[0].Type != 3 || values[1].Type != 3) return Fail(op + " takes two vec3");
					return Value{*list(0), 3};
				case GraphRule::Construct: {
					const Width width = *TypeOf(op);
					if (!(total == width || (values.size() == 1 && total == 1)))
						return Fail(op + " takes parts adding up to " + std::to_string(width));
					return Value{*list(0), width};
				}
				case GraphRule::Noise: {
					// A vec3, such as `position`, picks the noise that fills space and has no seams.
					const auto at = To(values[0], values[0].Type == 3 ? 3 : 2, "noise's coordinates");
					if (!at) return std::nullopt;
					if (values[1].Type != 1)
						return Fail("noise takes vec2 or vec3 coordinates and a float scale");
					NoiseUsed = true;
					return Value{"EngineGraphNoise(" + *at + " * " + values[1].Code + ")", 1};
				}
				case GraphRule::NormalMap:
					if (values[0].Type != 3) return Fail("normalmap takes a vec3 in 0 to 1");
					return Value{"ApplyNormalMap(i.Normal, i.UV, " + values[0].Code + ")", 3};
				case GraphRule::Sample:
				case GraphRule::Call:
					break;
				}
				return std::nullopt;
			}

			void Start() {
				if (Started) return;
				Started = true;
				Body += "void Surface(SurfaceInput i, inout SurfaceOutput o) {\n";
				if (!BaseNone) Body += "\tDefaultSurface(i, o);\n";
				Body += "\tSurfaceOutput base = o;\n";
			}

			// Whether a name is free among the values an operand may name. Textures and
			// keywords are named apart from those, so a node may be called after one.
			bool Free(const std::string &name) {
				if (!Symbols.contains(name) && name != "base" && FindValue(INPUTS, name) == nullptr)
					return true;
				Fail("'" + name + "' is already a name");
				return false;
			}

			// Adds a `#pragma` line, or says why the material's layout refuses it.
			void Declare(const std::string &line) {
				const std::string error = ParseMaterialLayout(Declarations + line).Error;
				// It leads with a line of the declarations, not of the document.
				if (!error.empty())
					Fail(error.substr(error.find(' ') + 1));
				else
					Declarations += line;
			}

			void OpenFunction(const GraphStatement &statement) {
				if (Signatures.size() >= MAX_GRAPH_FUNCTIONS) {
					Fail("a graph holds at most " + std::to_string(MAX_GRAPH_FUNCTIONS) + " functions");
					return;
				}
				if (statement.Arguments.size() > MAX_GRAPH_ARGUMENTS) {
					Fail("a function takes at most " + std::to_string(MAX_GRAPH_ARGUMENTS) + " arguments");
					return;
				}
				if (Signatures.contains(statement.Name)) {
					Fail("'" + statement.Name + "' is already a function");
					return;
				}
				InFunction = statement.Name;
				Outer = std::move(Symbols);
				Symbols.clear();
				Signature &signature = Signatures[InFunction];
				signature.Result = *TypeOf(statement.Type);
				Functions += LineMark() + statement.Type + " " + statement.Name + "(";
				for (const auto &[type, name] : statement.Arguments) {
					if (Symbols.contains(name) || name == "base") Fail("'" + name + "' is already a name");
					const std::string code = "graph_" + name;
					Symbols[name] = {code, *TypeOf(type)};
					Functions += (signature.Arguments.empty() ? "" : ", ") + type + " " + code;
					signature.Arguments.push_back(*TypeOf(type));
				}
				Functions += ") {\n";
			}

			void CloseFunction() {
				Functions += "}\n";
				Symbols = std::move(Outer);
				Outer.clear();
				InFunction.clear();
			}

			void Statement(const GraphStatement &statement) {
				Line = statement.Line;
				using enum GraphStatementKind;
				if (statement.Kind == Blank) return;
				const bool declares = statement.Kind == Parameter || statement.Kind == Texture ||
									  statement.Kind == Keyword || statement.Kind == Base ||
									  statement.Kind == Function;
				if (!statement.Error.empty()) {
					Fail(statement.Error);
					// What names it later is not a second mistake.
					if (!statement.Name.empty()) Broken.insert(statement.Name);
					if (statement.Kind == Return && !InFunction.empty()) CloseFunction();
					return;
				}
				if (declares && !InFunction.empty()) {
					Fail("the function above has no `return`");
					CloseFunction();
				}
				if (declares && Started) {
					Fail("declarations come before the first node or output");
					return;
				}
				switch (statement.Kind) {
				case Blank:
					return;
				case Parameter:
					if (!Free(statement.Name)) return;
					// Declared all the same, so what reads it is not blamed.
					Declare(
						"#pragma parameter " + statement.Type + " " + statement.Name +
						(statement.Default.empty() ? "" : " = " + statement.Default) + "\n"
					);
					Symbols[statement.Name] = {statement.Name, *TypeOf(statement.Type)};
					return;
				case Texture:
					Declare("#pragma texture " + statement.Name + "\n");
					Textures.push_back(statement.Name);
					return;
				case Keyword:
					if (Keywords.size() >= MAX_GRAPH_KEYWORDS) {
						Fail("a graph declares at most " + std::to_string(MAX_GRAPH_KEYWORDS) + " keywords");
						return;
					}
					Declarations += "#pragma keyword " + statement.Name + "\n";
					Keywords.push_back(statement.Name);
					return;
				case Base:
					BaseNone = statement.Name == "none";
					return;
				case Function:
					OpenFunction(statement);
					return;
				case Return: {
					if (InFunction.empty()) {
						Fail("`return` ends a function");
						return;
					}
					const Width result = Signatures[InFunction].Result;
					if (const auto value = Expression(statement.Value))
						if (const auto code = To(*value, result, "the result"))
							Functions += LineMark() + "\treturn " + *code + ";\n";
					CloseFunction();
					return;
				}
				case Node: {
					if (InFunction.empty()) Start();
					if (!Free(statement.Name)) return;
					if (++Nodes > MAX_GRAPH_NODES) {
						Fail("a graph holds at most " + std::to_string(MAX_GRAPH_NODES) + " nodes");
						return;
					}
					const auto value = Expression(statement.Value);
					if (!value) {
						Broken.insert(statement.Name);
						return;
					}
					const std::string symbol = "graph_" + statement.Name;
					(InFunction.empty() ? Body : Functions) += LineMark() + "\t" + TypeName(value->Type) +
															   " " + symbol + " = " + value->Code + ";\n";
					Symbols[statement.Name] = {symbol, value->Type};
					return;
				}
				case Output: {
					if (!InFunction.empty()) {
						Fail("a function writes no output; `return` its value");
						return;
					}
					Start();
					if (!statement.Keyword.empty() &&
						std::find(Keywords.begin(), Keywords.end(), statement.Keyword) == Keywords.end()) {
						if (!Broken.contains(statement.Keyword))
							Fail("no keyword called '" + statement.Keyword + "'");
						return;
					}
					const GraphValue *field = FindValue(FIELDS, statement.Name);
					if (field == nullptr) {
						Fail("the surface has no field '" + statement.Name + "'");
						return;
					}
					const auto value = Expression(statement.Value);
					const auto code = value ? To(*value, field->Width, statement.Name) : std::nullopt;
					if (!code) return;
					if (!statement.Keyword.empty()) Body += "#if " + statement.Keyword + "\n";
					Body += LineMark() + "\to." + std::string(field->Code) + " = " + *code + ";\n";
					if (!statement.Keyword.empty()) Body += "#endif\n";
					return;
				}
				case Discard: {
					if (!InFunction.empty()) {
						Fail("a function discards nothing; `return` its value");
						return;
					}
					Start();
					const auto value = Expression(statement.Value);
					if (!value) return;
					if (value->Type != 1) {
						Fail("discard takes a float: below one half is cut away");
						return;
					}
					Body += LineMark() + "\tif (" + value->Code + " < 0.5) discard;\n";
					return;
				}
				}
			}
		};

		// Value noise in 0..1, smooth between lattice points. Two cells reach the corner they
		// share by different sums, so the hash is on whole numbers: any rounding there would
		// show as a straight edge between them. Guarded, because a graph and a graph it includes
		// may both bring it.
		constexpr std::string_view NOISE = R"(#ifndef ENGINE_GRAPH_NOISE
#define ENGINE_GRAPH_NOISE
float EngineGraphHash(ivec2 p) {
	uvec2 v = uvec2(p) * 1664525u + 1013904223u;
	v.x += v.y * 1664525u;
	v.y += v.x * 1664525u;
	v ^= v >> 16u;
	v.x += v.y * 1664525u;
	v.y += v.x * 1664525u;
	v ^= v >> 16u;
	return float(v.x >> 8u) / 16777215.0;
}
float EngineGraphNoise(vec2 p) {
	vec2 base = floor(p), f = p - base;
	ivec2 cell = ivec2(base);
	vec2 u = f * f * (3.0 - 2.0 * f);
	return mix(mix(EngineGraphHash(cell), EngineGraphHash(cell + ivec2(1, 0)), u.x),
			   mix(EngineGraphHash(cell + ivec2(0, 1)), EngineGraphHash(cell + ivec2(1, 1)), u.x), u.y);
}
float EngineGraphHash(ivec3 p) {
	uvec3 v = uvec3(p) * 1664525u + 1013904223u;
	v.x += v.y * v.z;
	v.y += v.z * v.x;
	v.z += v.x * v.y;
	v ^= v >> 16u;
	v.x += v.y * v.z;
	return float(v.x >> 8u) / 16777215.0;
}
float EngineGraphNoise(vec3 p) {
	vec3 base = floor(p), f = p - base;
	ivec3 cell = ivec3(base);
	vec3 u = f * f * (3.0 - 2.0 * f);
	vec4 low = vec4(EngineGraphHash(cell), EngineGraphHash(cell + ivec3(1, 0, 0)),
					EngineGraphHash(cell + ivec3(0, 1, 0)), EngineGraphHash(cell + ivec3(1, 1, 0)));
	vec4 high = vec4(EngineGraphHash(cell + ivec3(0, 0, 1)), EngineGraphHash(cell + ivec3(1, 0, 1)),
					 EngineGraphHash(cell + ivec3(0, 1, 1)), EngineGraphHash(cell + ivec3(1, 1, 1)));
	vec4 near = mix(low, high, u.z);
	return mix(mix(near.x, near.y, u.x), mix(near.z, near.w, u.x), u.y);
}
#endif
)";
	}

	size_t GraphOperation::Count() const {
		return static_cast<size_t>(
			std::ranges::find_if(Operands, [](std::string_view name) { return name.empty(); }) -
			Operands.begin()
		);
	}

	std::span<const GraphOperation> MaterialGraphOperations() {
		return OPERATIONS;
	}

	const GraphOperation *FindGraphOperation(std::string_view name) {
		const auto found = std::ranges::lower_bound(OPERATIONS, name, {}, &GraphOperation::Name);
		return found == std::end(OPERATIONS) || found->Name != name ? nullptr : &*found;
	}

	std::span<const GraphValue> MaterialGraphInputs() {
		return INPUTS;
	}

	std::span<const GraphValue> MaterialGraphFields() {
		return FIELDS;
	}

	std::vector<GraphStatement> ParseMaterialGraph(std::string_view document) {
		std::vector<GraphStatement> out;
		for (size_t at = 0; at < document.size();) {
			const size_t end = std::min(document.find('\n', at), document.size());
			GraphStatement &statement = out.emplace_back();
			statement.Line = out.size();
			statement.Raw = std::string(document.substr(at, end - at));
			ParseStatement(statement.Raw, statement);
			at = end + 1;
		}
		return out;
	}

	std::vector<core::Vector2> ParseGraphPositions(std::string_view text) {
		std::vector<core::Vector2> out;
		while (!TrimGraphText(text).empty() && out.size() < MAX_GRAPH_NODES) {
			const size_t end = std::min(text.find(';'), text.size());
			const std::vector<std::string> pair = Tokens(text.substr(0, end));
			float values[2] = {};
			if (pair.size() != 2) return {};
			for (size_t index = 0; index < 2; ++index) {
				const std::string &word = pair[index];
				const auto parsed = core::FromChars(word.data(), word.data() + word.size(), values[index]);
				if (parsed.ec != std::errc{} || parsed.ptr != word.data() + word.size() ||
					!std::isfinite(values[index]))
					return {};
			}
			out.push_back({values[0], values[1]});
			text = end < text.size() ? text.substr(end + 1) : std::string_view{};
		}
		return out;
	}

	std::string FormatGraphPosition(core::Vector2 position) {
		const auto coordinate = [](float value) {
			char text[32];
			const auto written = std::to_chars(text, text + sizeof(text), value);
			return std::string(text, written.ptr);
		};
		return coordinate(position.X) + " " + coordinate(position.Y);
	}

	std::string FormatGraphExpression(const GraphExpression &expression) {
		std::string out = expression.Operation;
		for (const GraphOperand &operand : expression.Operands) {
			if (!out.empty()) out += ' ';
			out += operand.Nested.empty() ? operand.Text
										  : "(" + FormatGraphExpression(operand.Nested.front()) + ")";
		}
		return out;
	}

	std::string FormatGraphStatement(const GraphStatement &statement) {
		std::string out;
		using enum GraphStatementKind;
		switch (statement.Kind) {
		case Blank:
			return statement.Raw;
		case Parameter:
			out = "parameter " + statement.Type + " " + statement.Name;
			if (!statement.Default.empty()) out += " = " + statement.Default;
			break;
		case Texture:
			out = "texture " + statement.Name;
			break;
		case Keyword:
			out = "keyword " + statement.Name;
			break;
		case Base:
			out = "base " + statement.Name;
			break;
		case Function:
			out = "function " + statement.Type + " " + statement.Name;
			for (const auto &[type, name] : statement.Arguments)
				out += " " + type + " " + name;
			break;
		case Return:
			out = "return " + FormatGraphExpression(statement.Value);
			break;
		case Node:
			out = "node " + statement.Name + " = " + FormatGraphExpression(statement.Value);
			break;
		case Output:
			out = "output" + (statement.Keyword.empty() ? "" : "@" + statement.Keyword) + " " +
				  statement.Name + " = " + FormatGraphExpression(statement.Value);
			break;
		case Discard:
			out = "discard " + FormatGraphExpression(statement.Value);
			break;
		}
		if (!statement.Remark.empty()) out += "  # " + statement.Remark;
		for (size_t index = 0; index < statement.Positions.size(); ++index)
			out += (index == 0 ? " #@ " : "; ") + FormatGraphPosition(statement.Positions[index]);
		return out;
	}

	CompiledGraph CompileMaterialGraph(std::string_view document, std::string_view name) {
		Compiler compiler;
		compiler.Name = name.empty() ? "graph" : std::string(name);
		for (const GraphStatement &statement : ParseMaterialGraph(document))
			compiler.Statement(statement);
		if (!compiler.InFunction.empty()) compiler.Fail("the last function has no `return`");
		CompiledGraph result;
		if (!compiler.Problems.empty()) {
			result.Problems = std::move(compiler.Problems);
			result.Error =
				std::to_string(result.Problems.front().Line) + ": " + result.Problems.front().Message;
			return result;
		}
		compiler.Start();
		const std::string noise(compiler.NoiseUsed ? NOISE : std::string_view{});
		if (!compiler.Functions.empty()) result.Functions = noise + compiler.Functions;
		result.Source =
			compiler.Declarations + compiler.Includes + noise + compiler.Functions + compiler.Body + "}\n";
		return result;
	}

	ecs::Entity MaterialGraphNamed(ecs::Store &store, const core::Name &name) {
		ecs::Entity found = ecs::NULL_ENTITY;
		if (!name.IsValid()) return found;
		const ecs::ClassId graphClass = MaterialGraphClass();
		store.Each<const ShaderSource>([&](ecs::Entity entity, const ShaderSource &) {
			if (store.IsA(entity, graphClass) && store.InstanceNameOf(entity) == name &&
				(found == ecs::NULL_ENTITY || entity.Id < found.Id))
				found = entity;
		});
		return found;
	}

	const CompiledGraphs::Entry *CompiledGraphOf(ecs::Store &store, ecs::Entity graph) {
		const ShaderSource *held =
			graph != ecs::NULL_ENTITY && store.Alive(graph) && store.IsA(graph, MaterialGraphClass())
				? store.Get<ShaderSource>(graph)
				: nullptr;
		if (held == nullptr) return nullptr;
		if (!store.HasResource<CompiledGraphs>()) store.SetResource(CompiledGraphs{});
		CompiledGraphs::Entry &entry = store.ResourceMutable<CompiledGraphs>()->Entries[graph.Id];
		if (entry.Revision == held->Revision && (!entry.Code.empty() || !entry.Error.empty())) return &entry;
		CompiledGraph compiled = CompileMaterialGraph(held->Code, store.InstanceNameOf(graph).Text());
		entry.Revision = held->Revision;
		entry.Error = std::move(compiled.Error);
		if (entry.Error.empty()) {
			entry.Code = std::move(compiled.Source);
			entry.Functions = std::move(compiled.Functions);
		}
		return &entry;
	}

	GraphPermutations GraphPermutationsOf(ecs::Store &store, ecs::Entity graph) {
		GraphPermutations out;
		const CompiledGraphs::Entry *compiled = CompiledGraphOf(store, graph);
		if (compiled == nullptr) return out;
		out.Declared = size_t{1} << DeclaredKeywords(compiled->Code).size();
		const core::Name name = store.InstanceNameOf(graph);
		store.Each<const MaterialRef>([&](ecs::Entity entity, const MaterialRef &) {
			if (MaterialShaderOf(store, entity) == name) out.Materials.push_back(entity);
		});
		std::ranges::sort(out.Materials, {}, &ecs::Entity::Id);
		for (const ecs::Entity material : out.Materials) {
			const core::Name keywords = store.Get<MaterialRef>(material)->Keywords;
			const std::string set =
				ShaderKeywordSet(compiled->Code, keywords.IsValid() ? keywords.Text() : std::string_view{});
			if (std::ranges::find(out.Used, set) == out.Used.end()) out.Used.push_back(set);
		}
		return out;
	}
}
