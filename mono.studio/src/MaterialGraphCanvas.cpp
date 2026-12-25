#include "MaterialGraphCanvas.hpp"

#include <engine/angview/Layout.hpp>
#include <engine/core/Chars.hpp>
#include <engine/scene/materials/MaterialGraphs.hpp>

#include <algorithm>
#include <cctype>
#include <optional>
#include <unordered_map>
#include <unordered_set>

namespace studio {
	namespace {
		namespace ang = engine::ang;
		namespace scene = engine::scene;
		using engine::core::Vector2;
		using scene::GraphExpression;
		using scene::GraphOperand;
		using scene::GraphOperation;
		using scene::GraphRule;
		using scene::GraphStatement;
		using scene::GraphStatementKind;

		constexpr std::string_view VALUE_TYPE = "value";
		constexpr std::string_view TEXTURE_TYPE = "texture";

		constexpr std::string_view INPUTS = "graph.inputs";
		constexpr std::string_view BASE = "graph.base";
		constexpr std::string_view ARGUMENTS = "graph.arguments";
		constexpr std::string_view DISCARD = "graph.discard";
		constexpr std::string_view TEXT = "graph.text";
		constexpr std::string_view OPERATION = "op.";
		// A node that only passes a value on.
		constexpr std::string_view PASS = "op.value";
		constexpr std::string_view CALL = "call.";
		// The comment line that places the engine's inputs.
		constexpr std::string_view PLACED_INPUTS = "#@ inputs ";

		constexpr const char *VALUE = "value";
		constexpr const char *NAME = MaterialGraphCanvas::NAME;
		constexpr const char *COMMENT = MaterialGraphCanvas::COMMENT;
		constexpr const char *REMARK = MaterialGraphCanvas::REMARK;
		constexpr const char *PICK = ".pick";

		// Unnamed nodes written inside one another before one gets a line of its
		// own. Under scene::MAX_GRAPH_DEPTH, and past what anybody can read.
		constexpr size_t INLINE_DEPTH = 24;

		std::string Text(const ang::NodeInstance &node, std::string_view key) {
			const auto found = node.Params.find(std::string(key));
			if (found == node.Params.end()) return {};
			const std::string *text = found->second.Get<std::string>();
			return text == nullptr ? std::string{} : *text;
		}

		void Put(ang::NodeInstance &node, std::string_view key, std::string text) {
			if (!text.empty()) node.Params[std::string(key)] = ang::Value(std::move(text));
		}

		// `text` as one operand: whatever would end the word is dropped.
		std::string Word(std::string_view text, std::string_view fallback) {
			std::string out;
			for (const char c : text)
				if (!std::isspace(static_cast<unsigned char>(c)) &&
					std::string_view(",()=#").find(c) == std::string_view::npos)
					out += c;
			return out.empty() ? std::string(fallback) : out;
		}

		bool Known(std::string_view type) {
			return type == "float" || type == "vec2" || type == "vec3" || type == "vec4";
		}

		std::string CallId(const MaterialGraphFunction &function) {
			if (function.Module.empty()) return std::string(CALL) + function.Name;
			return std::string(CALL) + function.Type + " " + function.Module + "." + function.Name + "/" +
				   std::to_string(function.Arguments.size());
		}

		// The function `call type Module.Name operands` names, its arguments
		// numbered because the document does not say what they are called.
		std::optional<MaterialGraphFunction> ExternalCall(const std::vector<GraphOperand> &operands) {
			if (operands.size() < 2 || !Known(operands[0].Text)) return std::nullopt;
			const std::string &target = operands[1].Text;
			const size_t dot = target.rfind('.');
			if (dot == std::string::npos || dot == 0 || dot + 1 == target.size()) return std::nullopt;
			MaterialGraphFunction function{
				target.substr(0, dot), target.substr(dot + 1), operands[0].Text, {}
			};
			for (size_t index = 2; index < operands.size(); ++index)
				function.Arguments.emplace_back("float", "a" + std::to_string(index - 1));
			return function;
		}

		void Offer(std::vector<MaterialGraphFunction> &functions, MaterialGraphFunction function) {
			const std::string id = CallId(function);
			if (std::ranges::none_of(functions, [&](const auto &held) { return CallId(held) == id; }))
				functions.push_back(std::move(function));
		}

		void CollectCalls(const GraphExpression &expression, std::vector<MaterialGraphFunction> &out) {
			if (expression.Operation == "call")
				if (auto function = ExternalCall(expression.Operands)) Offer(out, std::move(*function));
			for (const GraphOperand &operand : expression.Operands)
				for (const GraphExpression &nested : operand.Nested)
					CollectCalls(nested, out);
		}

		ang::PortDef
		Port(std::string_view name, ang::Direction direction, std::string_view type = VALUE_TYPE) {
			ang::PortDef port;
			port.Name = name;
			port.Type = type;
			port.Dir = direction;
			port.Optional = true;
			return port;
		}

		ang::ParamDef Param(std::string_view name, std::string_view label, std::string_view fallback = {}) {
			ang::ParamDef param;
			param.Name = name;
			param.Type = "string";
			param.Label = label;
			param.Default = ang::Value(std::string(fallback));
			return param;
		}

		ang::ParamDef
		Choice(std::string_view name, std::string_view label, std::vector<std::string> choices) {
			ang::ParamDef param = Param(name, label, choices.front());
			param.Widget = "select";
			param.Choices = std::move(choices);
			return param;
		}

		std::string_view CategoryOf(const GraphOperation &operation) {
			switch (operation.Rule) {
			case GraphRule::Sample:
			case GraphRule::Noise:
			case GraphRule::NormalMap:
				return "Texture";
			case GraphRule::Construct:
			case GraphRule::Scalar:
			case GraphRule::Cross:
				return "Vector";
			case GraphRule::Widest:
			case GraphRule::Call:
				break;
			}
			return "Math";
		}

		// What an operand holds when nobody typed or linked one. A vector's later
		// parts may be missing: `vec3 x` is x three times.
		std::string_view OperandDefault(const GraphOperation &operation, size_t index) {
			if (operation.Rule == GraphRule::Sample && index == 0) return "none";
			if (operation.Rule == GraphRule::Sample || operation.Rule == GraphRule::Noise)
				return index == 0 || operation.Rule == GraphRule::Sample ? "uv" : "8";
			return operation.Rule == GraphRule::Construct && index > 0 ? std::string_view{} : "0";
		}

		// Every operand is also a param, which is what an unlinked one reads.
		void AddOperand(
			ang::NodeDef &def,
			std::string_view name,
			std::string_view fallback,
			std::string_view type = VALUE_TYPE
		) {
			def.Inputs.push_back(Port(name, ang::Direction::Input, type));
			def.Params.push_back(Param(name, name, fallback));
		}

		ang::NodeDef Definition(std::string_view id, std::string_view category, std::string_view label) {
			ang::NodeDef def;
			def.Id = id;
			def.Category = category;
			def.Label = label;
			return def;
		}

		void DefineCall(ang::Registry &types, const MaterialGraphFunction &function) {
			ang::NodeDef def = Definition(
				CallId(function),
				function.Module.empty() ? "Functions" : function.Module,
				function.Module.empty() ? function.Name : function.Module + "." + function.Name
			);
			def.Params.push_back(Param(NAME, "Name"));
			for (const auto &[type, name] : function.Arguments)
				AddOperand(def, name, "0");
			def.Outputs.push_back(Port(VALUE, ang::Direction::Output));
			(void)types.DefineNode(std::move(def));
		}

		// What every canvas offers: the operations.
		ang::Registry CommonTypes() {
			ang::Registry types = ang::Registry::WithScalars();
			(void)types.DefineType({std::string(VALUE_TYPE), "Value", {0.62f, 0.66f, 0.72f}});
			(void)types.DefineType({std::string(TEXTURE_TYPE), "Texture", {0.86f, 0.62f, 0.30f}});
			ang::NodeDef pass = Definition(PASS, "Math", "value");
			pass.Params.push_back(Param(NAME, "Name"));
			AddOperand(pass, "x", "0");
			pass.Outputs.push_back(Port(VALUE, ang::Direction::Output));
			(void)types.DefineNode(std::move(pass));
			for (const GraphOperation &operation : scene::MaterialGraphOperations()) {
				if (operation.Rule == GraphRule::Call) continue;
				ang::NodeDef def = Definition(
					std::string(OPERATION) + std::string(operation.Name),
					CategoryOf(operation),
					operation.Name
				);
				def.Params.push_back(Param(NAME, "Name"));
				for (size_t index = 0; index < operation.Count(); ++index)
					AddOperand(
						def,
						operation.Operands[index],
						OperandDefault(operation, index),
						operation.Rule == GraphRule::Sample && index == 0 ? TEXTURE_TYPE : VALUE_TYPE
					);
				def.Outputs.push_back(Port(VALUE, ang::Direction::Output));
				(void)types.DefineNode(std::move(def));
			}
			ang::NodeDef text = Definition(TEXT, "Document", "Unread line");
			text.Params.push_back(Param("text", "Line"));
			(void)types.DefineNode(std::move(text));
			return types;
		}

		void DefineSurface(ang::Registry &types) {
			ang::NodeDef inputs = Definition(INPUTS, "Surface", "Inputs");
			for (const scene::GraphValue &value : scene::MaterialGraphInputs())
				inputs.Outputs.push_back(Port(value.Name, ang::Direction::Output));
			(void)types.DefineNode(std::move(inputs));

			ang::NodeDef base = Definition(BASE, "Surface", "Base surface");
			base.Params.push_back(Choice("mode", "Start from", {"default", "none"}));
			std::vector<std::string> fields;
			for (const scene::GraphValue &value : scene::MaterialGraphFields()) {
				base.Outputs.push_back(Port(value.Name, ang::Direction::Output));
				fields.emplace_back(value.Name);
			}
			(void)types.DefineNode(std::move(base));

			ang::NodeDef parameter = Definition(MaterialGraphCanvas::PARAMETER, "Declare", "Parameter");
			parameter.Params.push_back(Param(NAME, "Name"));
			parameter.Params.push_back(Choice("type", "Type", {"float", "vec2", "vec3", "vec4"}));
			parameter.Params.push_back(Param("default", "Default"));
			parameter.Outputs.push_back(Port(VALUE, ang::Direction::Output));
			(void)types.DefineNode(std::move(parameter));

			ang::NodeDef texture = Definition(MaterialGraphCanvas::TEXTURE, "Declare", "Texture");
			texture.Params.push_back(Param(NAME, "Name"));
			texture.Outputs.push_back(Port(VALUE, ang::Direction::Output, TEXTURE_TYPE));
			(void)types.DefineNode(std::move(texture));

			ang::NodeDef keyword = Definition(MaterialGraphCanvas::KEYWORD, "Declare", "Keyword");
			keyword.Params.push_back(Param(NAME, "Name"));
			(void)types.DefineNode(std::move(keyword));

			ang::NodeDef output = Definition(MaterialGraphCanvas::OUTPUT, "Surface", "Output");
			output.Params.push_back(Choice("field", "Field", std::move(fields)));
			output.Params.push_back(Param("keyword", "Only under keyword"));
			AddOperand(output, VALUE, "0");
			(void)types.DefineNode(std::move(output));

			ang::NodeDef discard = Definition(DISCARD, "Surface", "Discard below one half");
			AddOperand(discard, VALUE, "1");
			(void)types.DefineNode(std::move(discard));
		}

		void DefineInside(ang::Registry &types, const MaterialGraphFunction &function) {
			ang::NodeDef arguments = Definition(ARGUMENTS, "Function", "Arguments");
			for (const auto &[type, name] : function.Arguments)
				arguments.Outputs.push_back(Port(name, ang::Direction::Output));
			(void)types.DefineNode(std::move(arguments));
			ang::NodeDef result = Definition(MaterialGraphCanvas::RETURN, "Function", "Return");
			AddOperand(result, VALUE, "0");
			(void)types.DefineNode(std::move(result));
		}

		// Reads one scope's statements into nodes.
		struct Reader {
			MaterialGraphScope &Scope;
			std::vector<ang::NodeInstance> Nodes{};
			std::vector<ang::Link> Links{};
			// Nodes the document does not place.
			std::vector<size_t> Loose{};
			std::unordered_set<std::string> Ids{};

			// What an operand's word may name: the node and the port it leaves by.
			struct Source {
				std::string Node;
				std::string Port;
			};
			std::unordered_map<std::string, Source> Values{};
			std::unordered_map<std::string, Source> Textures{};
			std::string BaseNode{};

			// Positions of the statement being read, and how many are used.
			std::span<const Vector2> Places{};
			size_t Placed = 0;

			// Adds a node, placed if the statement still has a position for it.
			ang::NodeInstance &Add(std::string id, std::string_view def) {
				const std::string stem = id;
				for (size_t copy = 2; !Ids.insert(id).second; ++copy)
					id = stem + "#" + std::to_string(copy);
				ang::NodeInstance &node = Nodes.emplace_back();
				node.Id = std::move(id);
				node.Def = def;
				if (Placed < Places.size())
					node.Position = Places[Placed++];
				else
					Loose.push_back(Nodes.size() - 1);
				return node;
			}

			// A bracketed word, or a node named like an operation, is just the word.
			void Tidy(GraphOperand &operand) const {
				if (operand.Nested.empty()) return;
				GraphExpression &nested = operand.Nested.front();
				Tidy(nested);
				if (!nested.Operation.empty() || nested.Operands.size() != 1) return;
				GraphOperand inner = std::move(nested.Operands.front());
				operand = std::move(inner);
			}

			void Tidy(GraphExpression &expression) const {
				for (GraphOperand &operand : expression.Operands)
					Tidy(operand);
				if (expression.Operands.empty() && Values.contains(expression.Operation)) {
					expression.Operands.push_back({expression.Operation, {}});
					expression.Operation.clear();
				}
				if (expression.Operation.empty() && expression.Operands.size() == 1 &&
					!expression.Operands.front().Nested.empty()) {
					GraphExpression inner = std::move(expression.Operands.front().Nested.front());
					expression = std::move(inner);
				}
			}

			// The node type an expression is, and where its operands start.
			std::pair<std::string, size_t> TypeOf(const GraphExpression &expression) const {
				if (expression.Operation.empty()) return {std::string(PASS), 0};
				if (expression.Operation != "call") return {std::string(OPERATION) + expression.Operation, 0};
				if (const auto external = ExternalCall(expression.Operands)) return {CallId(*external), 2};
				if (expression.Operands.empty()) return {};
				return {std::string(CALL) + expression.Operands.front().Text, 1};
			}

			// Whether nodes can hold all an expression says. One that cannot be
			// drawn stays a line of text rather than losing part of itself.
			bool Drawable(const GraphExpression &expression) const {
				const auto [type, first] = TypeOf(expression);
				const auto def = Scope.Types.FindNode(type);
				if (def == nullptr) return false;
				const size_t given = expression.Operands.size(), most = def->Inputs.size() + first;
				const GraphOperation *operation = scene::FindGraphOperation(expression.Operation);
				const bool parts = operation != nullptr && operation->Rule == GraphRule::Construct;
				if (parts ? given == 0 || given > most : given != most) return false;
				return std::ranges::all_of(expression.Operands, [&](const GraphOperand &operand) {
					return operand.Nested.empty() || Drawable(operand.Nested.front());
				});
			}

			void
			Wire(const Source &from, std::string_view pick, const std::string &to, const std::string &port) {
				Links.push_back({from.Node, from.Port, to, port});
				if (pick.empty()) return;
				const auto node = std::ranges::find(Nodes, to, &ang::NodeInstance::Id);
				Put(*node, port + PICK, std::string(pick));
			}

			// One word: a wire when it names something above, else text on the node.
			void Read(const std::string &word, const std::string &to, const ang::PortDef &port) {
				const auto keep = [&] {
					Put(*std::ranges::find(Nodes, to, &ang::NodeInstance::Id), port.Name, word);
				};
				const auto &names = port.Type == TEXTURE_TYPE ? Textures : Values;
				const size_t dot = word.find('.');
				const std::string head = word.substr(0, dot);
				const std::string_view rest =
					dot == std::string::npos ? std::string_view{} : std::string_view(word).substr(dot + 1);
				if (head == "base" && !BaseNode.empty() && port.Type != TEXTURE_TYPE) {
					const size_t next = std::min(rest.find('.'), rest.size());
					const std::string field(rest.substr(0, next));
					if (Scope.Types.FindNode(BASE)->FindOutput(field) == nullptr) return keep();
					return Wire(
						{BaseNode, field}, rest.substr(std::min(next + 1, rest.size())), to, port.Name
					);
				}
				const auto found = names.find(head);
				if (found == names.end()) return keep();
				Wire(found->second, rest, to, port.Name);
			}

			// `expression` on the node `id`, whose type it already has.
			void Operands(const GraphExpression &expression, const std::string &id) {
				const auto [type, first] = TypeOf(expression);
				const auto def = Scope.Types.FindNode(type);
				for (size_t index = first; index < expression.Operands.size(); ++index)
					Operand(expression.Operands[index], id, def->Inputs[index - first]);
			}

			void Operand(const GraphOperand &operand, const std::string &id, const ang::PortDef &port) {
				if (operand.Nested.empty()) return Read(operand.Text, id, port);
				Inside(operand.Nested.front(), id, port.Name);
			}

			// An expression nested in `id`: a node of its own, wired to `port`.
			void Inside(const GraphExpression &expression, const std::string &id, const std::string &port) {
				const std::string inner = Add(id + "." + port, TypeOf(expression).first).Id;
				Links.push_back({inner, VALUE, id, port});
				Operands(expression, inner);
			}

			// Reads one statement. Declarations and results included.
			std::string Statement(GraphStatement statement, std::string comment) {
				Places = statement.Positions;
				Placed = 0;
				Tidy(statement.Value);
				const auto add = [&](const std::string &id, std::string_view def) -> ang::NodeInstance & {
					ang::NodeInstance &node = Add(id, def);
					Put(node, COMMENT, std::move(comment));
					Put(node, REMARK, statement.Remark);
					return node;
				};
				using enum GraphStatementKind;
				const bool expression = statement.Kind == Node || statement.Kind == Output ||
										statement.Kind == Discard || statement.Kind == Return;
				const bool inside = Scope.Types.FindNode(ARGUMENTS) != nullptr;
				const bool placed = statement.Kind == Return ? inside : statement.Kind == Node || !inside;
				if (!statement.Error.empty() || !placed || (expression && !Drawable(statement.Value))) {
					ang::NodeInstance &node = add("text:" + std::to_string(statement.Line), TEXT);
					node.Params.erase(REMARK);
					Put(node, "text", statement.Raw);
					return node.Id;
				}
				switch (statement.Kind) {
				case Parameter: {
					ang::NodeInstance &node =
						add("parameter:" + statement.Name, MaterialGraphCanvas::PARAMETER);
					Put(node, NAME, statement.Name);
					Put(node, "type", statement.Type);
					Put(node, "default", statement.Default);
					Values.try_emplace(statement.Name, Source{node.Id, VALUE});
					return node.Id;
				}
				case Texture:
				case Keyword: {
					const bool texture = statement.Kind == Texture;
					ang::NodeInstance &node =
						add((texture ? "texture:" : "keyword:") + statement.Name,
							texture ? MaterialGraphCanvas::TEXTURE : MaterialGraphCanvas::KEYWORD);
					Put(node, NAME, statement.Name);
					if (texture) Textures.try_emplace(statement.Name, Source{node.Id, VALUE});
					return node.Id;
				}
				case Base: {
					ang::NodeInstance &node = add("base", BASE);
					Put(node, "mode", statement.Name);
					BaseNode = node.Id;
					return node.Id;
				}
				case Node: {
					ang::NodeInstance &node = add("node:" + statement.Name, TypeOf(statement.Value).first);
					Put(node, NAME, statement.Name);
					const std::string id = node.Id;
					Operands(statement.Value, id);
					Values.try_emplace(statement.Name, Source{id, VALUE});
					return id;
				}
				case Output:
				case Discard:
				case Return: {
					ang::NodeInstance &node =
						statement.Kind == Output
							? add("output:" + statement.Name +
									  (statement.Keyword.empty() ? "" : "@" + statement.Keyword),
								  MaterialGraphCanvas::OUTPUT)
						: statement.Kind == Discard ? add("discard", DISCARD)
													: add("return", MaterialGraphCanvas::RETURN);
					if (statement.Kind == Output) {
						Put(node, "field", statement.Name);
						Put(node, "keyword", statement.Keyword);
					}
					const std::string id = node.Id;
					if (statement.Value.Operation.empty())
						Operand(statement.Value.Operands.front(), id, Port(VALUE, ang::Direction::Input));
					else
						Inside(statement.Value, id, VALUE);
					return id;
				}
				case Blank:
				case Function:
					break;
				}
				return {};
			}

			// Places what the document did not, below what it did.
			void Finish() {
				if (!Loose.empty()) {
					const engine::angview::Theme theme = MaterialGraphTheme();
					const std::vector<Vector2> arranged = engine::angview::ArrangeByDepth(
						Nodes, Links, theme.NodeWidth + 60.0f, [&](const auto &node) {
							const auto def = Scope.Types.FindNode(node.Def);
							const size_t rows =
								def == nullptr ? 1 : std::max(def->Inputs.size(), def->Outputs.size());
							return theme.HeaderHeight + theme.NodePadding * 2.0f +
								   theme.RowHeight * static_cast<float>(std::max<size_t>(rows, 1));
						}
					);
					float below = 0.0f;
					if (Loose.size() < Nodes.size()) {
						const std::unordered_set<size_t> loose(Loose.begin(), Loose.end());
						for (size_t index = 0; index < Nodes.size(); ++index)
							if (!loose.contains(index))
								below = std::max(below, Nodes[index].Position.Y + 280.0f);
					}
					for (const size_t index : Loose)
						Nodes[index].Position = arranged[index] + Vector2{0.0f, below};
				}
				// Every id is fresh and every link names two of these nodes.
				(void)Scope.Nodes.Load(std::move(Nodes), std::move(Links));
			}
		};

		// Writes one scope's nodes as statements.
		struct Writer {
			MaterialGraphScope &Scope;
			std::string &Out;
			std::vector<MaterialGraphCanvas::Owner> &Lines;
			size_t Index;

			// The wire into `node`.`port`.
			std::unordered_map<std::string, const ang::Link *> Into{};
			std::unordered_map<std::string, size_t> Readers{};
			std::unordered_map<std::string, std::string> Names{};
			std::unordered_set<std::string> Inline{};
			std::unordered_map<std::string, size_t> Heights{};
			std::unordered_set<std::string> Done{};

			static std::string Key(const std::string &node, const std::string &port) {
				return node + "\n" + port;
			}

			std::shared_ptr<const ang::NodeDef> TypeOf(const ang::NodeInstance &node) const {
				return Scope.Types.FindNode(node.Def);
			}

			static bool Computes(const ang::NodeInstance &node) {
				return node.Def.starts_with(OPERATION) || node.Def.starts_with(CALL);
			}

			const ang::Link *Wire(const ang::NodeInstance &node, const std::string &port) const {
				const auto found = Into.find(Key(node.Id, port));
				return found == Into.end() ? nullptr : found->second;
			}

			// The rows of unnamed nodes written inside `node`. One that would nest too
			// deep is taken out, so it gets a line and a name.
			size_t Height(const ang::NodeInstance &node) {
				if (const auto held = Heights.find(node.Id); held != Heights.end()) return held->second;
				Heights[node.Id] = 1;
				size_t height = 1;
				if (const auto def = TypeOf(node))
					for (const ang::PortDef &port : def->Inputs) {
						const ang::Link *wire = Wire(node, port.Name);
						if (wire == nullptr) continue;
						const size_t inner = Height(*Scope.Nodes.FindNode(wire->FromNode));
						if (!Inline.contains(wire->FromNode)) continue;
						if (inner >= INLINE_DEPTH)
							Inline.erase(wire->FromNode);
						else
							height = std::max(height, inner + 1);
					}
				return Heights[node.Id] = height;
			}

			// Decides what every node is called and which are written inside another.
			void Prepare() {
				for (const ang::Link &link : Scope.Nodes.Links()) {
					const auto from = TypeOf(*Scope.Nodes.FindNode(link.FromNode));
					const auto to = TypeOf(*Scope.Nodes.FindNode(link.ToNode));
					if (from == nullptr || to == nullptr || from->FindOutput(link.FromPort) == nullptr ||
						to->FindInput(link.ToPort) == nullptr)
						continue;
					Into[Key(link.ToNode, link.ToPort)] = &link;
					++Readers[link.FromNode];
				}
				std::unordered_set<std::string> taken{"base"};
				for (const scene::GraphValue &value : scene::MaterialGraphInputs())
					taken.emplace(value.Name);
				for (const GraphOperation &operation : scene::MaterialGraphOperations())
					taken.emplace(operation.Name);
				for (const auto &[type, name] : Scope.Function.Arguments)
					taken.insert(name);
				for (const ang::NodeInstance &node : Scope.Nodes.Nodes())
					if (std::string name = Text(node, NAME); !name.empty()) {
						taken.insert(name);
						Names[node.Id] = std::move(name);
					}
				const auto fresh = [&](const std::string &stem) {
					for (size_t count = 1;; ++count)
						if (std::string name = stem + std::to_string(count); taken.insert(name).second)
							return name;
				};
				// A declaration's name is what materials set, so it is settled once.
				std::vector<ang::Edit> named;
				for (const ang::NodeInstance &node : Scope.Nodes.Nodes()) {
					const bool declared = node.Def == MaterialGraphCanvas::PARAMETER ||
										  node.Def == MaterialGraphCanvas::TEXTURE ||
										  node.Def == MaterialGraphCanvas::KEYWORD;
					if (!declared || Names.contains(node.Id)) continue;
					const std::string name = fresh(node.Def.substr(node.Def.find('.') + 1));
					Names[node.Id] = name;
					named.push_back(ang::edit::SetParam{node.Id, NAME, ang::Value(name)});
				}
				for (const ang::Link &link : Scope.Nodes.Links()) {
					const ang::NodeInstance &from = *Scope.Nodes.FindNode(link.FromNode);
					const ang::NodeInstance &to = *Scope.Nodes.FindNode(link.ToNode);
					if (Computes(from) && !Names.contains(from.Id) && Readers[from.Id] == 1 &&
						Wire(to, link.ToPort) == &link && Text(to, link.ToPort + PICK).empty() &&
						Text(from, COMMENT).empty() && Text(from, REMARK).empty())
						Inline.insert(from.Id);
				}
				for (const ang::NodeInstance &node : Scope.Nodes.Nodes())
					(void)Height(node);
				for (const ang::NodeInstance &node : Scope.Nodes.Nodes())
					if (Computes(node) && !Names.contains(node.Id) && !Inline.contains(node.Id)) {
						const auto def = TypeOf(node);
						Names[node.Id] = fresh(MaterialGraphIdentifier(def == nullptr ? "call" : def->Label));
					}
				// Last: applying an edit moves the nodes the wires above point at.
				Pending = std::move(named);
			}
			std::vector<ang::Edit> Pending{};

			void Line(std::string_view text, MaterialGraphCanvas::Owner owner) {
				Out += text;
				Out += '\n';
				Lines.push_back(std::move(owner));
			}

			void Comment(std::string_view text) {
				while (!text.empty()) {
					const size_t end = std::min(text.find('\n'), text.size());
					const std::string_view line = text.substr(0, end);
					// Typed on a node, a comment may lack its mark.
					const size_t first = line.find_first_not_of(" \t");
					const bool bare = first != std::string_view::npos && line[first] != '#';
					Line((bare ? "# " : "") + std::string(line), {std::string::npos, {}});
					text.remove_prefix(std::min(end + 1, text.size()));
				}
			}

			// What an operand reads from `wire`, without its swizzle.
			std::string Reference(const ang::Link &wire) const {
				const std::string &def = Scope.Nodes.FindNode(wire.FromNode)->Def;
				if (def == INPUTS || def == ARGUMENTS) return wire.FromPort;
				if (def == BASE) return "base." + wire.FromPort;
				const auto name = Names.find(wire.FromNode);
				return name == Names.end() ? "0" : name->second;
			}

			GraphOperand Operand(
				const ang::NodeInstance &node,
				const ang::NodeDef &def,
				const ang::PortDef &port,
				GraphStatement &out
			) {
				const ang::Link *wire = Wire(node, port.Name);
				if (wire == nullptr) {
					const auto held = node.Params.find(port.Name);
					const ang::ParamDef *param = def.FindParam(port.Name);
					const std::string fallback =
						param != nullptr && param->Default.Get<std::string>() != nullptr
							? *param->Default.Get<std::string>()
							: std::string{};
					return {Word(held == node.Params.end() ? fallback : Text(node, port.Name), fallback), {}};
				}
				if (Inline.contains(wire->FromNode)) {
					const ang::NodeInstance &inner = *Scope.Nodes.FindNode(wire->FromNode);
					out.Positions.push_back(inner.Position);
					return {{}, {Expression(inner, out)}};
				}
				const std::string pick = Word(Text(node, port.Name + PICK), "");
				return {Reference(*wire) + (pick.empty() ? "" : "." + pick), {}};
			}

			GraphExpression Expression(const ang::NodeInstance &node, GraphStatement &out) {
				GraphExpression expression;
				const auto def = TypeOf(node);
				if (node.Def.starts_with(CALL)) {
					// `call.type Module.Name/count`, or `call.Name`.
					std::string target = node.Def.substr(CALL.size());
					expression.Operation = "call";
					if (const size_t space = target.find(' '); space != std::string::npos) {
						expression.Operands.push_back({target.substr(0, space), {}});
						target = target.substr(space + 1, target.rfind('/') - space - 1);
					}
					expression.Operands.push_back({target, {}});
				} else if (node.Def != PASS) {
					expression.Operation = node.Def.substr(OPERATION.size());
				}
				if (def == nullptr) return expression;
				for (const ang::PortDef &port : def->Inputs)
					expression.Operands.push_back(Operand(node, *def, port, out));
				// A vector's missing parts are left out, and one between two given is 0.
				if (expression.Operation.starts_with("vec")) {
					while (expression.Operands.size() > 1 && expression.Operands.back().Nested.empty() &&
						   expression.Operands.back().Text.empty())
						expression.Operands.pop_back();
					for (GraphOperand &operand : expression.Operands)
						if (operand.Nested.empty() && operand.Text.empty()) operand.Text = "0";
				}
				return expression;
			}

			// Writes `node` after everything it reads.
			void Emit(const ang::NodeInstance &node) {
				if (!Done.insert(node.Id).second) return;
				const auto def = TypeOf(node);
				if (def != nullptr)
					for (const ang::PortDef &port : def->Inputs)
						if (const ang::Link *wire = Wire(node, port.Name))
							if (const ang::NodeInstance &from = *Scope.Nodes.FindNode(wire->FromNode);
								Computes(from))
								Emit(from);
				if (Inline.contains(node.Id)) return;
				Comment(Text(node, COMMENT));
				if (node.Def == TEXT) {
					std::string line = Text(node, "text");
					std::ranges::replace(line, '\n', ' ');
					return Line(line, {Index, node.Id});
				}
				GraphStatement out;
				out.Remark = Text(node, REMARK);
				std::ranges::replace(out.Remark, '\n', ' ');
				out.Positions.push_back(node.Position);
				const auto choice = [&](std::string_view key) {
					std::string held = Text(node, key);
					if (held.empty() && def != nullptr && def->FindParam(key) != nullptr)
						held = *def->FindParam(key)->Default.Get<std::string>();
					return Word(held, "");
				};
				const auto value = [&] {
					GraphOperand read = Operand(node, *def, def->Inputs.front(), out);
					if (read.Nested.empty())
						out.Value.Operands.push_back(std::move(read));
					else {
						GraphExpression inner = std::move(read.Nested.front());
						out.Value = std::move(inner);
					}
				};
				using enum GraphStatementKind;
				if (node.Def == MaterialGraphCanvas::PARAMETER) {
					out.Kind = Parameter;
					out.Name = Names[node.Id];
					out.Type = choice("type");
					for (const char c : Text(node, "default"))
						if (std::string_view("()=#\n").find(c) == std::string_view::npos) out.Default += c;
				} else if (node.Def == MaterialGraphCanvas::TEXTURE ||
						   node.Def == MaterialGraphCanvas::KEYWORD) {
					out.Kind = node.Def == MaterialGraphCanvas::TEXTURE ? Texture : Keyword;
					out.Name = Names[node.Id];
				} else if (node.Def == BASE) {
					out.Kind = Base;
					out.Name = choice("mode");
				} else if (node.Def == MaterialGraphCanvas::OUTPUT) {
					out.Kind = Output;
					out.Name = choice("field");
					out.Keyword = choice("keyword");
					value();
				} else if (node.Def == DISCARD) {
					out.Kind = Discard;
					value();
				} else if (node.Def == MaterialGraphCanvas::RETURN) {
					out.Kind = Return;
					value();
				} else {
					out.Kind = Node;
					out.Name = Names[node.Id];
					out.Value = Expression(node, out);
				}
				Line(scene::FormatGraphStatement(out), {Index, node.Id});
			}

			static bool Declares(const ang::NodeInstance &node) {
				if (node.Def == MaterialGraphCanvas::PARAMETER || node.Def == MaterialGraphCanvas::TEXTURE ||
					node.Def == MaterialGraphCanvas::KEYWORD || node.Def == BASE)
					return true;
				if (node.Def != TEXT) return false;
				const auto read = scene::ParseMaterialGraph(Text(node, "text"));
				using enum GraphStatementKind;
				return !read.empty() && (read[0].Kind == Parameter || read[0].Kind == Texture ||
										 read[0].Kind == Keyword || read[0].Kind == Base);
			}

			void Declarations() {
				for (const ang::NodeInstance &node : Scope.Nodes.Nodes())
					if (Declares(node)) Emit(node);
			}

			void Statements() {
				const ang::NodeInstance *result = nullptr;
				for (const ang::NodeInstance &node : Scope.Nodes.Nodes()) {
					if (node.Def == INPUTS) {
						Line(
							std::string(PLACED_INPUTS) + scene::FormatGraphPosition(node.Position),
							{std::string::npos, {}}
						);
						continue;
					}
					if (node.Def == ARGUMENTS) continue;
					if (node.Def == MaterialGraphCanvas::RETURN) {
						if (result == nullptr) result = &node;
						continue;
					}
					Emit(node);
				}
				if (result != nullptr)
					Emit(*result);
				else if (!Scope.Function.Name.empty())
					Line("return 0", {Index, {}});
				if (!Pending.empty()) (void)Scope.Nodes.Apply(Pending);
			}
		};
	}

	engine::angview::Theme MaterialGraphTheme() {
		engine::angview::Theme theme = engine::angview::Theme::Dark();
		theme.NodeWidth = 150.0f;
		return theme;
	}

	std::string MaterialGraphIdentifier(std::string_view text) {
		std::string out;
		for (const char c : text)
			if (std::isalnum(static_cast<unsigned char>(c)) || c == '_') out += c;
		if (!out.empty() && std::isdigit(static_cast<unsigned char>(out.front()))) out.insert(0, 1, '_');
		return out;
	}

	std::vector<MaterialGraphFunction>
	MaterialGraphModuleFunctions(std::string_view module, std::string_view glsl) {
		// The arguments a compiled graph names, without the compiler's prefix.
		constexpr std::string_view PREFIX = "graph_";
		std::vector<MaterialGraphFunction> out;
		const auto words = [](std::string_view text) {
			std::vector<std::string> found;
			for (size_t at = 0; at < text.size();) {
				const auto space = [&](size_t index) {
					return std::isspace(static_cast<unsigned char>(text[index])) != 0;
				};
				while (at < text.size() && space(at))
					++at;
				const size_t start = at;
				while (at < text.size() && !space(at))
					++at;
				if (at > start) found.emplace_back(text.substr(start, at - start));
			}
			return found;
		};
		for (size_t at = 0; at < glsl.size();) {
			const size_t line = std::min(glsl.find('\n', at), glsl.size());
			const size_t open = glsl.find('(', at);
			const size_t start = std::exchange(at, line + 1);
			if (open >= line) continue;
			const std::vector<std::string> head = words(glsl.substr(start, open - start));
			const size_t close = glsl.find(')', open);
			if (head.size() != 2 || !Known(head[0]) || MaterialGraphIdentifier(head[1]) != head[1] ||
				close == std::string_view::npos)
				continue;
			// A definition, rather than a call or a declaration.
			const size_t body = glsl.find_first_not_of(" \t\r\n", close + 1);
			if (body == std::string_view::npos || glsl[body] != '{') continue;
			MaterialGraphFunction function{std::string(module), head[1], head[0], {}};
			std::string_view list = glsl.substr(open + 1, close - open - 1);
			bool callable = true;
			while (callable && !list.empty()) {
				const size_t comma = std::min(list.find(','), list.size());
				std::vector<std::string> argument = words(list.substr(0, comma));
				list.remove_prefix(std::min(comma + 1, list.size()));
				if (!argument.empty() && argument.front() == "in") argument.erase(argument.begin());
				callable = argument.size() == 2 && Known(argument[0]) &&
						   MaterialGraphIdentifier(argument[1]) == argument[1];
				if (!callable) break;
				if (argument[1].starts_with(PREFIX)) argument[1].erase(0, PREFIX.size());
				function.Arguments.emplace_back(argument[0], argument[1]);
			}
			if (callable && function.Arguments.size() <= scene::MAX_GRAPH_ARGUMENTS)
				out.push_back(std::move(function));
		}
		return out;
	}

	MaterialGraphScope *MaterialGraphCanvas::FunctionNamed(std::string_view name) {
		for (size_t index = 1; index < ScopeList.size(); ++index)
			if (ScopeList[index]->Function.Name == name) return ScopeList[index].get();
		return nullptr;
	}

	void MaterialGraphCanvas::DefineTypes() {
		for (const std::unique_ptr<MaterialGraphScope> &scope : ScopeList) {
			scope->Types = CommonTypes();
			const bool surface = scope == ScopeList.front();
			if (surface)
				DefineSurface(scope->Types);
			else
				DefineInside(scope->Types, scope->Function);
			for (size_t index = 1; index < ScopeList.size(); ++index)
				if (ScopeList[index] != scope) DefineCall(scope->Types, ScopeList[index]->Function);
			// A function calls this document's functions only.
			if (surface)
				for (const MaterialGraphFunction &function : External)
					DefineCall(scope->Types, function);
		}
	}

	void MaterialGraphCanvas::Load(std::string_view document, std::vector<MaterialGraphFunction> library) {
		ScopeList.clear();
		ScopeList.push_back(std::make_unique<MaterialGraphScope>());
		External = std::move(library);
		Tail.clear();
		std::vector<GraphStatement> statements = scene::ParseMaterialGraph(document);
		Lines.assign(statements.size(), {std::string::npos, {}});

		// Every function first, so a call is known wherever it stands.
		std::unordered_map<size_t, size_t> opens;
		std::vector<Vector2> inputsAt;
		for (const GraphStatement &statement : statements) {
			CollectCalls(statement.Value, External);
			if (statement.Kind == GraphStatementKind::Blank && statement.Raw.starts_with(PLACED_INPUTS))
				inputsAt =
					scene::ParseGraphPositions(std::string_view(statement.Raw).substr(PLACED_INPUTS.size()));
			if (statement.Kind != GraphStatementKind::Function || !statement.Error.empty() ||
				FunctionNamed(statement.Name) != nullptr || ScopeList.size() > scene::MAX_GRAPH_FUNCTIONS ||
				statement.Arguments.size() > scene::MAX_GRAPH_ARGUMENTS)
				continue;
			opens[statement.Line] = ScopeList.size();
			auto scope = std::make_unique<MaterialGraphScope>();
			scope->Function = {{}, statement.Name, statement.Type, statement.Arguments};
			scope->Remark = statement.Remark;
			ScopeList.push_back(std::move(scope));
		}
		DefineTypes();

		std::vector<Reader> readers;
		for (const std::unique_ptr<MaterialGraphScope> &scope : ScopeList)
			readers.push_back({*scope});
		readers.front().Places = inputsAt;
		const std::string inputs = readers.front().Add("inputs", INPUTS).Id;
		for (const scene::GraphValue &value : scene::MaterialGraphInputs())
			readers.front().Values.try_emplace(
				std::string(value.Name), Reader::Source{inputs, std::string(value.Name)}
			);

		size_t inside = 0;
		std::string comment;
		const auto close = [&](GraphStatement result) {
			result.Kind = GraphStatementKind::Return;
			if (result.Value.Operands.empty()) result.Value.Operands.push_back({"0", {}});
			(void)readers[inside].Statement(std::move(result), {});
			inside = 0;
		};
		const auto base = [&] {
			if (!readers.front().BaseNode.empty()) return;
			GraphStatement plain;
			plain.Kind = GraphStatementKind::Base;
			plain.Name = "default";
			(void)readers.front().Statement(std::move(plain), {});
		};
		for (GraphStatement &statement : statements) {
			using enum GraphStatementKind;
			const size_t line = statement.Line;
			if (statement.Kind == Blank) {
				if (!statement.Raw.starts_with(PLACED_INPUTS)) comment += statement.Raw + "\n";
				continue;
			}
			const bool declares = statement.Kind == Parameter || statement.Kind == Texture ||
								  statement.Kind == Keyword || statement.Kind == Base ||
								  statement.Kind == Function;
			if (declares && inside != 0) close({});
			if (const auto opened = opens.find(line); opened != opens.end()) {
				inside = opened->second;
				ScopeList[inside]->Comment = std::exchange(comment, {});
				Reader &reader = readers[inside];
				reader.Places = statement.Positions;
				const std::string arguments = reader.Add("arguments", ARGUMENTS).Id;
				reader.Places = {};
				for (const auto &[type, name] : statement.Arguments)
					reader.Values.try_emplace(name, Reader::Source{arguments, name});
				Lines[line - 1] = {inside, {}};
				continue;
			}
			// The surface starts from its base before anything reads it.
			if (inside == 0 && !declares) base();
			const bool ends = inside != 0 && statement.Kind == Return;
			const size_t scope = inside;
			Lines[line - 1] = {
				scope, readers[scope].Statement(std::move(statement), std::exchange(comment, {}))
			};
			if (ends) inside = 0;
		}
		if (inside != 0) close({});
		base();
		Tail = std::move(comment);
		for (Reader &reader : readers)
			reader.Finish();
	}

	std::string MaterialGraphCanvas::Save() {
		std::string out;
		Lines.clear();
		std::vector<Writer> writers;
		for (size_t index = 0; index < ScopeList.size(); ++index) {
			writers.push_back({*ScopeList[index], out, Lines, index});
			writers.back().Prepare();
		}
		if (writers.empty()) return out;
		writers.front().Declarations();

		// A function after those it calls. Two that call each other are written as
		// they stand, and compiling says so.
		std::vector<bool> done(ScopeList.size(), false);
		const auto function = [&](auto &self, size_t index) -> void {
			if (done[index]) return;
			done[index] = true;
			const MaterialGraphScope &scope = *ScopeList[index];
			for (const ang::NodeInstance &node : scope.Nodes.Nodes())
				for (size_t other = 1; other < ScopeList.size(); ++other)
					if (node.Def == CallId(ScopeList[other]->Function)) self(self, other);
			GraphStatement head;
			head.Kind = GraphStatementKind::Function;
			head.Name = scope.Function.Name;
			head.Type = scope.Function.Type;
			head.Arguments = scope.Function.Arguments;
			head.Remark = scope.Remark;
			for (const ang::NodeInstance &node : scope.Nodes.Nodes())
				if (node.Def == ARGUMENTS && head.Positions.empty()) head.Positions.push_back(node.Position);
			writers[index].Comment(scope.Comment);
			writers[index].Line(scene::FormatGraphStatement(head), {index, {}});
			writers[index].Statements();
		};
		for (size_t index = 1; index < ScopeList.size(); ++index)
			function(function, index);
		writers.front().Statements();
		writers.front().Comment(Tail);
		return out;
	}

	const MaterialGraphCanvas::Owner *MaterialGraphCanvas::OwnerOf(size_t line) const {
		if (line == 0 || line > Lines.size() || Lines[line - 1].Scope >= ScopeList.size()) return nullptr;
		return &Lines[line - 1];
	}

	MaterialGraphScope *MaterialGraphCanvas::AddFunction(std::string_view name) {
		if (name.empty() || MaterialGraphIdentifier(name) != name || FunctionNamed(name) != nullptr ||
			ScopeList.empty() || ScopeList.size() > scene::MAX_GRAPH_FUNCTIONS)
			return nullptr;
		auto scope = std::make_unique<MaterialGraphScope>();
		scope->Function = {{}, std::string(name), "float", {{"float", "x"}}};
		ScopeList.push_back(std::move(scope));
		DefineTypes();
		MaterialGraphScope &added = *ScopeList.back();
		(void)added.Nodes.Load(
			{{.Id = "arguments", .Def = std::string(ARGUMENTS)},
			 {.Id = "return", .Def = std::string(RETURN), .Position = {240.0f, 0.0f}}},
			{{"arguments", "x", "return", VALUE}}
		);
		return &added;
	}

	void MaterialGraphCanvas::RemoveFunction(size_t scope) {
		if (scope == 0 || scope >= ScopeList.size()) return;
		ScopeList.erase(ScopeList.begin() + static_cast<std::ptrdiff_t>(scope));
		Lines.clear();
		DefineTypes();
	}

	bool MaterialGraphCanvas::SetFunction(size_t scope, MaterialGraphFunction function) {
		if (scope == 0 || scope >= ScopeList.size() || !Known(function.Type) || function.Name.empty() ||
			MaterialGraphIdentifier(function.Name) != function.Name ||
			function.Arguments.size() > scene::MAX_GRAPH_ARGUMENTS)
			return false;
		const MaterialGraphScope *named = FunctionNamed(function.Name);
		if (named != nullptr && named != ScopeList[scope].get()) return false;
		std::unordered_set<std::string> names{"base"};
		for (const auto &[type, name] : function.Arguments)
			if (!Known(type) || name.empty() || MaterialGraphIdentifier(name) != name ||
				!names.insert(name).second)
				return false;

		function.Module.clear();
		const MaterialGraphFunction before = std::exchange(ScopeList[scope]->Function, function);
		const std::string was = CallId(before), now = CallId(function);
		// What an argument's port is called now, or empty when it is gone.
		const auto renamed = [&](const std::string &port) -> std::string {
			for (size_t index = 0; index < before.Arguments.size(); ++index)
				if (before.Arguments[index].second == port)
					return index < function.Arguments.size() ? function.Arguments[index].second
															 : std::string{};
			return port;
		};
		for (const std::unique_ptr<MaterialGraphScope> &held : ScopeList) {
			std::vector<ang::NodeInstance> nodes(held->Nodes.Nodes().begin(), held->Nodes.Nodes().end());
			std::vector<ang::Link> links(held->Nodes.Links().begin(), held->Nodes.Links().end());
			std::unordered_set<std::string> calls, arguments;
			for (ang::NodeInstance &node : nodes) {
				if (held == ScopeList[scope] && node.Def == ARGUMENTS) arguments.insert(node.Id);
				if (node.Def != was) continue;
				calls.insert(node.Id);
				node.Def = now;
				std::map<std::string, ang::Value> params;
				for (auto &[key, value] : node.Params) {
					// The node's own name and comment pass through as they are.
					const size_t dot =
						key.ends_with(PICK) ? key.size() - std::string_view(PICK).size() : key.size();
					const std::string port = renamed(key.substr(0, dot));
					if (!port.empty()) params[port + key.substr(dot)] = std::move(value);
				}
				node.Params = std::move(params);
			}
			if (calls.empty() && arguments.empty()) continue;
			for (ang::Link &link : links) {
				if (calls.contains(link.ToNode)) link.ToPort = renamed(link.ToPort);
				if (arguments.contains(link.FromNode)) link.FromPort = renamed(link.FromPort);
			}
			std::erase_if(links, [](const ang::Link &link) {
				return link.ToPort.empty() || link.FromPort.empty();
			});
			(void)held->Nodes.Load(std::move(nodes), std::move(links));
		}
		DefineTypes();
		return true;
	}

	std::string MaterialGraphCanvas::Title(const ang::NodeInstance &node) {
		const std::string name = Text(node, NAME);
		if (node.Def == OUTPUT) {
			const std::string field = Text(node, "field"), keyword = Text(node, "keyword");
			return (field.empty() ? "Albedo" : field) + (keyword.empty() ? "" : " @" + keyword);
		}
		if (node.Def == TEXT) return Text(node, "text");
		if (name.empty()) return {};
		if (!node.Def.starts_with(OPERATION) && !node.Def.starts_with(CALL)) return name;
		const std::string kind = node.Def.substr(node.Def.find('.') + 1);
		return node.Def == PASS ? name : name + " = " + kind;
	}
}
