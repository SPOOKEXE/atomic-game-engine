#include "ImageGraphReadback.hpp"

#include <engine/ang/Document.hpp>
#include <engine/core/types/UDim.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/gui/Components.hpp>
#include <engine/gui/NodeCanvas.hpp>
#include <engine/gui/PlayerGui.hpp>
#include <engine/imagegraph/AngGraph.hpp>
#include <engine/imagegraph/Reference.hpp>
#include <engine/procedural/AngGraph.hpp>
#include <engine/script/NodeGraphService.hpp>
#include <engine/script/ProceduralJobs.hpp>
#include <engine/script/ScriptCall.hpp>
#include <engine/script/ServiceSurface.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <map>
#include <mutex>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <variant>

namespace engine::script {

	// Named rather than anonymous: unity builds compile this beside files with
	// their own `Text`, `Number` and `Store`.
	namespace node_graph_detail {
		// A table's identity in cache keys: its contents, never its address.
		uint64_t HashScript(uint64_t hash, const ScriptValue &value) {
			hash = ang::HashMix(hash, static_cast<uint64_t>(value.Tag));
			switch (value.Tag) {
			case ValueTag::Nil:
			case ValueTag::False:
			case ValueTag::True:
				return hash;
			case ValueTag::Number:
				return ang::HashMix(hash, std::bit_cast<uint64_t>(value.Number));
			case ValueTag::String:
				return ang::HashText(hash, value.Text);
			case ValueTag::Array:
				for (const ScriptValue &item : value.Items) {
					hash = HashScript(hash, item);
				}
				return hash;
			case ValueTag::Map:
				for (const auto &[key, item] : value.Entries) {
					hash = HashScript(ang::HashText(hash, key), item);
				}
				return hash;
			case ValueTag::Vector3:
				for (const float part : {value.Vector.X, value.Vector.Y, value.Vector.Z}) {
					hash = ang::HashMix(hash, std::bit_cast<uint32_t>(part));
				}
				return hash;
			case ValueTag::Color3:
				for (const float part : {value.Colour.R, value.Colour.G, value.Colour.B}) {
					hash = ang::HashMix(hash, std::bit_cast<uint32_t>(part));
				}
				return hash;
			case ValueTag::CFrame:
				return ang::HashBytes(hash, &value.Frame, sizeof(value.Frame));
			default: {
				// The format's bytes are the same for equal values, which is what
				// a key needs. An instance has none here and adds only its tag.
				ScriptValue copy = value;
				std::vector<std::byte> bytes;
				if (Encode(copy, bytes) != CodecStatus::Ok) return hash;
				return ang::HashBytes(hash, bytes.data(), bytes.size());
			}
			}
		}

		size_t ScriptBytes(const ScriptValue &value) {
			size_t bytes = sizeof(ScriptValue) + value.Text.size();
			for (const ScriptValue &item : value.Items) {
				bytes += ScriptBytes(item);
			}
			for (const auto &[key, item] : value.Entries) {
				bytes += key.size() + ScriptBytes(item);
			}
			return bytes;
		}

		ScriptValue Number(double number) {
			ScriptValue value(ValueTag::Number);
			value.Number = number;
			return value;
		}

		ScriptValue Text(std::string_view text) {
			ScriptValue value(ValueTag::String);
			value.Text = text;
			return value;
		}

		ScriptValue Boolean(bool flag) {
			ScriptValue value(flag ? ValueTag::True : ValueTag::False);
			value.Boolean = flag;
			return value;
		}

		ScriptValue Colour(const core::Color3 &colour) {
			ScriptValue value(ValueTag::Color3);
			value.Colour = colour;
			return value;
		}

		ScriptValue MapOf(std::vector<std::pair<std::string, ScriptValue>> entries) {
			ScriptValue value(ValueTag::Map);
			value.Entries = std::move(entries);
			return value;
		}

		const ScriptValue *Field(const ScriptValue &record, std::string_view key) {
			for (const auto &[name, value] : record.Entries) {
				if (name == key) {
					return &value;
				}
			}
			return nullptr;
		}

		// An empty Luau table reads as an empty array; treat it as an empty map.
		bool IsRecord(const ScriptValue &value) {
			return value.Tag == ValueTag::Map || (value.Tag == ValueTag::Array && value.Items.empty());
		}

		std::string FieldText(
			ScriptCall &call, const ScriptValue &record, std::string_view key, std::string fallback = {}
		) {
			const ScriptValue *value = Field(record, key);
			if (value == nullptr || value->Tag == ValueTag::Nil) {
				return fallback;
			}
			if (value->Tag != ValueTag::String || value->Text.size() > 256) {
				call.Raise(("NodeGraph: field " + std::string(key) + " must be a short string").c_str());
			}
			return value->Text;
		}

		double FieldNumber(const ScriptValue &record, std::string_view key, double fallback) {
			const ScriptValue *value = Field(record, key);
			return value != nullptr && value->Tag == ValueTag::Number ? value->Number : fallback;
		}

		bool FieldBoolean(const ScriptValue &record, std::string_view key, bool fallback) {
			const ScriptValue *value = Field(record, key);
			if (value == nullptr || value->Tag == ValueTag::Nil) {
				return fallback;
			}
			return value->Tag == ValueTag::True;
		}

		const std::vector<ScriptValue> &
		FieldList(ScriptCall &call, const ScriptValue &record, std::string_view key) {
			static const std::vector<ScriptValue> NONE;
			const ScriptValue *value = Field(record, key);
			if (value == nullptr || value->Tag == ValueTag::Nil ||
				(IsRecord(*value) && value->Items.empty())) {
				return NONE;
			}
			if (value->Tag != ValueTag::Array) {
				call.Raise(("NodeGraph: field " + std::string(key) + " must be a list").c_str());
			}
			return value->Items;
		}
	}

	ang::Value ToGraphValue(const ScriptValue &value, std::string_view type) {
		using namespace node_graph_detail;
		switch (value.Tag) {
		case ValueTag::Nil:
			return {};
		case ValueTag::False:
		case ValueTag::True:
			return ang::Value(value.Tag == ValueTag::True);
		case ValueTag::Number:
			if (type == "int") {
				return ang::Value(static_cast<int64_t>(std::llround(value.Number)));
			}
			return ang::Value(value.Number);
		case ValueTag::String:
			if (type == "name") {
				return ang::Value(core::Name(value.Text));
			}
			return ang::Value(value.Text);
		case ValueTag::Vector3:
			return ang::Value(value.Vector);
		case ValueTag::Color3:
			return ang::Value(value.Colour);
		case ValueTag::Vector2:
			if (const auto *held = value.As<core::Vector2>()) return ang::Value(*held);
			return {};
		default: {
			if (value.Tag == ValueTag::Map && (type == "vector2" || type == "vector4")) {
				const auto part = [&](std::string_view key) {
					return static_cast<float>(FieldNumber(value, key, 0.0));
				};
				if (type == "vector2") {
					return ang::Value(core::Vector2{part("X"), part("Y")});
				}
				return ang::Value(ang::Vector4{part("X"), part("Y"), part("Z"), part("W")});
			}
			auto copy = std::make_shared<ScriptValue>(value);
			const uint64_t identity = HashScript(ang::HASH_SEED, value) | 1u;
			return ang::Value::FromBlob(
				"table", {.Data = copy, .Bytes = ScriptBytes(value), .Identity = identity}
			);
		}
		}
	}

	ScriptValue ToScriptValue(const ang::Value &value) {
		using namespace node_graph_detail;
		return std::visit(
			[&](const auto &held) -> ScriptValue {
				using Held = std::decay_t<decltype(held)>;
				if constexpr (std::is_same_v<Held, std::monostate>) {
					return ScriptValue{};
				} else if constexpr (std::is_same_v<Held, bool>) {
					return Boolean(held);
				} else if constexpr (std::is_same_v<Held, int64_t> || std::is_same_v<Held, double>) {
					return Number(static_cast<double>(held));
				} else if constexpr (std::is_same_v<Held, std::string>) {
					return Text(held);
				} else if constexpr (std::is_same_v<Held, core::Name>) {
					return Text(held.Text());
				} else if constexpr (std::is_same_v<Held, core::Vector3>) {
					ScriptValue vector(ValueTag::Vector3);
					vector.Vector = held;
					return vector;
				} else if constexpr (std::is_same_v<Held, core::Color3>) {
					return Colour(held);
				} else if constexpr (std::is_same_v<Held, core::Vector2>) {
					return MapOf({{"X", Number(held.X)}, {"Y", Number(held.Y)}});
				} else if constexpr (std::is_same_v<Held, ang::Vector4>) {
					return MapOf(
						{{"W", Number(held.W)},
						 {"X", Number(held.X)},
						 {"Y", Number(held.Y)},
						 {"Z", Number(held.Z)}}
					);
				} else {
					if (value.TypeName() == "table" && held.Data != nullptr) {
						return *static_cast<const ScriptValue *>(held.Data.get());
					}
					return ScriptValue{};
				}
			},
			value.Raw()
		);
	}

	// --- the per-VM objects ---------------------------------------------------------------------

	namespace node_graph_detail {
		struct Callbacks {
			std::function<void(CallbackRef)> Release;
			std::vector<CallbackRef> Held;

			Callbacks() = default;
			Callbacks(const Callbacks &) = delete;
			Callbacks &operator=(const Callbacks &) = delete;
			~Callbacks() {
				if (Release) {
					for (const CallbackRef ref : Held) {
						Release(ref);
					}
				}
			}
		};

		// How a node type draws on a canvas, from the presentation fields of
		// its `DefineNode` spec. Empty text leaves what a script set alone.
		struct NodeLook {
			std::string Icon;
			std::optional<core::Color3> Accent{};
			std::string Subtitle;
			std::string Footer;
			float Width = 0.0f;
		};

		struct RegistryObject {
			ang::Registry Types = ang::Registry::WithScalars();
			std::shared_ptr<Callbacks> Retained = std::make_shared<Callbacks>();
			// The engine's own node types, which scripts read and do not extend.
			bool Locked = false;
			// Presentation by node type id, and port shape by value type.
			std::unordered_map<std::string, NodeLook> Looks;
			std::unordered_map<std::string, gui::NodePortShape> Shapes;
			// Wire colours given to types that were already defined, such as
			// the built-in scalars.
			std::unordered_map<std::string, core::Color3> Wires;
		};

		struct GraphObject {
			std::shared_ptr<RegistryObject> Types{};
			ang::Graph Document{};
			bool ReadOnly = false;
			// The image graph this was opened from: its outputs, inputs and bindings.
			std::optional<imagegraph::Document> Image{};
		};

		struct HookEvent {
			std::string Name;
			ScriptValue Info;
		};

		// Filled by the runner's hooks, some on worker threads that may outlive
		// the runner.
		struct HookQueue {
			std::mutex Lock;
			std::vector<HookEvent> Events;
		};

		struct RunnerObject {
			std::shared_ptr<GraphObject> Source;
			ang::Domain Runs = ang::Domain::Tool;
			std::unique_ptr<ang::Runner> Run;
			uint64_t CompiledRevision = 0;
			std::map<std::string, CallbackRef> Hooks;
			std::shared_ptr<Callbacks> Retained = std::make_shared<Callbacks>();
			std::shared_ptr<HookQueue> Queue = std::make_shared<HookQueue>();
			bool Running = false;
			// The last run's report, notes included, for views that show it.
			ang::RunReport Last;
		};

		struct ViewObject {
			std::shared_ptr<GraphObject> Source;
			std::unique_ptr<angview::View> Interaction;
			// The runner whose outputs label the wires, once one has run.
			std::weak_ptr<RunnerObject> Run;
			// Each param widget as the last render wrote it, by "node\nparam",
			// so a person's edit can be told from a graph edit.
			std::unordered_map<std::string, gui::NodeCanvasWidget> RenderedParams;
			// What the last render wrote, so canvas edits can be told from graph edits.
			ecs::Entity Canvas;
			std::unordered_map<std::string, core::Vector2> RenderedPositions;
			std::vector<ang::Link> RenderedLinks;
			// Enabled and bypass as the last render wrote them, per node id.
			std::unordered_map<std::string, std::pair<bool, bool>> RenderedPolicy;
		};

		// A stepped CPU evaluation of an image graph: images of every finished node.
		struct ImageRunObject {
			imagegraph::Stepper Run;
		};

		using Object = std::variant<
			std::shared_ptr<RegistryObject>,
			std::shared_ptr<GraphObject>,
			std::shared_ptr<RunnerObject>,
			std::shared_ptr<ViewObject>,
			std::shared_ptr<ImageRunObject>>;

		// A host value a script holds a handle to. The runner owns the value.
		struct BlobHandle {
			std::string Type;
			std::weak_ptr<const void> Data;
			size_t Bytes = 0;
			uint64_t Identity = 0;
		};

		constexpr size_t MAXIMUM_BLOB_HANDLES = 4096;
		constexpr std::string_view BLOB_FIELD = "NodeGraphBlob";
	}

	struct NodeGraphLibrary::State {
		std::function<void(CallbackRef)> Release;
		NodeGraphLimits Bounds;
		std::unordered_map<uint32_t, node_graph_detail::Object> Objects;
		uint32_t NextHandle = 0;
		// The call running a graph, so script Evaluate functions can reach their VM.
		ScriptCall *ActiveCall = nullptr;
		std::shared_ptr<const NodeGraphHost> Host;
		std::map<uint64_t, node_graph_detail::BlobHandle> Blobs;
		uint64_t NextBlob = 0;
	};

	NodeGraphLibrary::NodeGraphLibrary(
		std::function<void(CallbackRef)> release,
		std::shared_ptr<const NodeGraphHost> host,
		NodeGraphLimits limits
	)
		: Owned(std::make_unique<State>()) {
		Owned->Release = std::move(release);
		Owned->Host = std::move(host);
		Owned->Bounds = limits;
	}

	NodeGraphLibrary::~NodeGraphLibrary() = default;

	const NodeGraphLimits &NodeGraphLibrary::Limits() const {
		return Owned->Bounds;
	}

	size_t NodeGraphLibrary::ObjectCount() const {
		return Owned->Objects.size();
	}

	NodeGraphLibrary::State &NodeGraphLibrary::Data() {
		return *Owned;
	}

	namespace node_graph_detail {
		NodeGraphLibrary::State &StateOf(ScriptCall &call) {
			return call.NodeGraphs().Data();
		}

		uint32_t Store(ScriptCall &call, Object object) {
			NodeGraphLibrary::State &state = StateOf(call);
			if (state.Objects.size() >= state.Bounds.MaximumObjects) {
				call.Raise(
					"NodeGraph: too many registries, graphs, runners and views in this script context"
				);
			}
			const uint32_t handle = ++state.NextHandle;
			state.Objects.emplace(handle, std::move(object));
			return handle;
		}

		template <typename T> std::shared_ptr<T> Find(ScriptCall &call, size_t index, const char *what) {
			const double number = call.AsNumber(index);
			NodeGraphLibrary::State &state = StateOf(call);
			const auto found = state.Objects.find(static_cast<uint32_t>(number));
			if (found == state.Objects.end() || !std::holds_alternative<std::shared_ptr<T>>(found->second)) {
				call.Raise((std::string("NodeGraph: not a live ") + what).c_str());
			}
			return std::get<std::shared_ptr<T>>(found->second);
		}

		ScriptValue Read(ScriptCall &call, size_t index) {
			ScriptValue value;
			CodecStatus why = CodecStatus::Ok;
			if (call.IsNil(index)) {
				return value;
			}
			if (!call.ReadValue(index, value, why)) {
				call.Raise("NodeGraph: value has no script form");
			}
			return value;
		}

		// The script form of a value; a host blob becomes a handle of this VM.
		ScriptValue ToScript(NodeGraphLibrary::State &state, const ang::Value &value) {
			const ang::Blob *blob = value.Get<ang::Blob>();
			if (blob == nullptr || value.TypeName() == "table" || blob->Data == nullptr) {
				return ToScriptValue(value);
			}
			uint64_t handle = 0;
			for (const auto &[id, held] : state.Blobs) {
				if (held.Data.lock() == blob->Data && held.Identity == blob->Identity &&
					held.Type == value.TypeName()) {
					handle = id;
				}
			}
			if (handle == 0) {
				if (state.Blobs.size() >= MAXIMUM_BLOB_HANDLES) {
					std::erase_if(state.Blobs, [](const auto &entry) { return entry.second.Data.expired(); });
				}
				if (state.Blobs.size() >= MAXIMUM_BLOB_HANDLES) {
					state.Blobs.erase(state.Blobs.begin());
				}
				handle = ++state.NextBlob;
				state.Blobs[handle] = {value.TypeName(), blob->Data, blob->Bytes, blob->Identity};
			}
			return MapOf({
				{"Bytes", Number(static_cast<double>(blob->Bytes))},
				{std::string(BLOB_FIELD), Number(static_cast<double>(handle))},
				{"Type", Text(value.TypeName())},
			});
		}

		// The value a script value stands for. False when it is a handle to a
		// host value nothing holds any more.
		bool FromScript(
			NodeGraphLibrary::State &state, const ScriptValue &value, std::string_view type, ang::Value &out
		) {
			const ScriptValue *field = value.Tag == ValueTag::Map ? Field(value, BLOB_FIELD) : nullptr;
			if (field == nullptr || field->Tag != ValueTag::Number) {
				out = ToGraphValue(value, type);
				return true;
			}
			const auto found = field->Number >= 1.0 && field->Number <= 9007199254740992.0
								   ? state.Blobs.find(static_cast<uint64_t>(field->Number))
								   : state.Blobs.end();
			std::shared_ptr<const void> data =
				found != state.Blobs.end() ? found->second.Data.lock() : nullptr;
			if (data == nullptr) {
				return false;
			}
			const BlobHandle &held = found->second;
			out = ang::Value::FromBlob(
				held.Type, {.Data = std::move(data), .Bytes = held.Bytes, .Identity = held.Identity}
			);
			return true;
		}

		ang::Value FromScript(ScriptCall &call, const ScriptValue &value, std::string_view type) {
			ang::Value out;
			if (!FromScript(StateOf(call), value, type, out)) {
				call.Raise("NodeGraph: the host value behind this handle is gone");
			}
			return out;
		}

		ang::PortDef ReadPort(ScriptCall &call, const ScriptValue &spec, ang::Direction direction) {
			if (!IsRecord(spec)) {
				call.Raise("NodeGraph: a port is a table with Name and Type");
			}
			ang::PortDef port;
			port.Name = FieldText(call, spec, "Name");
			port.Type = FieldText(call, spec, "Type", std::string(ang::ANY_TYPE));
			port.Dir = direction;
			port.Optional = FieldBoolean(spec, "Optional", false);
			port.MaximumLinks =
				static_cast<uint16_t>(std::clamp(FieldNumber(spec, "MaximumLinks", 1.0), 0.0, 65535.0));
			port.Generic = FieldText(call, spec, "Generic");
			for (const ScriptValue &constraint : FieldList(call, spec, "Constraints")) {
				if (constraint.Tag == ValueTag::String) {
					port.Constraints.push_back(constraint.Text);
				}
			}
			if (const ScriptValue *fallback = Field(spec, "Default")) {
				port.Default = ToGraphValue(*fallback, port.Type);
			}
			return port;
		}

		ScriptValue NodeInfo(const ang::NodeInfo &info) {
			return MapOf({
				{"Def", Text(info.Def)},
				{"Node", Text(info.Id)},
				{"RunNumber", Number(static_cast<double>(info.RunNumber))},
				{"Wave", Number(info.Wave)},
			});
		}

		ScriptValue Report(const ang::Plan &plan, const ang::RunReport &report) {
			ScriptValue nodes(ValueTag::Map);
			for (size_t index = 0; index < plan.Nodes.size() && index < report.Nodes.size(); ++index) {
				const ang::NodeReport &entry = report.Nodes[index];
				nodes.Entries.emplace_back(
					plan.Nodes[index].Id,
					MapOf({
						{"Bytes", Number(static_cast<double>(entry.Bytes))},
						{"Milliseconds", Number(entry.Milliseconds)},
						{"Note", Text(entry.Note)},
						{"Status", Text(ang::Describe(entry.Status))},
					})
				);
			}
			return MapOf({
				{"Budget", Number(static_cast<double>(report.Budget))},
				{"Bypassed", Number(static_cast<double>(report.Bypassed))},
				{"Cached", Number(static_cast<double>(report.Cached))},
				{"Complete", Boolean(report.Complete)},
				{"Failed", Number(static_cast<double>(report.Failed))},
				{"Milliseconds", Number(report.Milliseconds)},
				{"Nodes", std::move(nodes)},
				{"PeakBytes", Number(static_cast<double>(report.PeakBytes))},
				{"Ran", Number(static_cast<double>(report.Ran))},
				{"RetainedBytes", Number(static_cast<double>(report.RetainedBytes))},
				{"RunNumber", Number(static_cast<double>(report.RunNumber))},
				{"Skipped", Number(static_cast<double>(report.Skipped))},
				{"Waiting", Number(static_cast<double>(report.Waiting))},
			});
		}

		std::string Diagnostics(const ang::CompileResult &result) {
			std::string text = "NodeGraph: graph refused:";
			for (const ang::Diagnostic &diagnostic : result.Diagnostics) {
				text += " [" + diagnostic.Node + (diagnostic.Port.empty() ? "" : "." + diagnostic.Port) +
						"] " + diagnostic.Message + ";";
			}
			return text;
		}

		ang::Plan Compile(ScriptCall &call, const GraphObject &graph, ang::Domain domain) {
			const NodeGraphLimits &limits = StateOf(call).Bounds;
			ang::Plan plan;
			const ang::CompileResult result = ang::Compile(
				graph.Document,
				graph.Types->Types,
				{.Runs = domain, .MaximumNodes = limits.MaximumNodes, .MaximumLinks = limits.MaximumLinks},
				plan
			);
			if (!result.Ok) {
				call.Raise(Diagnostics(result).c_str());
			}
			return plan;
		}

		void Edit(ScriptCall &call, GraphObject &graph, const ang::Edit &change) {
			if (graph.ReadOnly) {
				call.Raise("NodeGraph: this graph is read-only");
			}
			const ang::EditResult result = graph.Document.Apply(change);
			if (!result.Ok) {
				call.Raise(("NodeGraph: " + result.Error).c_str());
			}
		}

		// Whether a removal applied; a read-only graph raises.
		bool Remove(ScriptCall &call, GraphObject &graph, const ang::Edit &change) {
			if (graph.ReadOnly) {
				call.Raise("NodeGraph: this graph is read-only");
			}
			return graph.Document.Apply(change).Ok;
		}

		std::shared_ptr<RegistryObject> FindOwnRegistry(ScriptCall &call) {
			auto registry = Find<RegistryObject>(call, 0, "registry");
			if (registry->Locked) {
				call.Raise("NodeGraph: the engine's node types cannot be changed");
			}
			return registry;
		}

		// --- registry ---------------------------------------------------------------------------

		void CreateRegistry(ScriptCall &call) {
			auto object = std::make_shared<RegistryObject>();
			object->Retained->Release = StateOf(call).Release;
			object->Types.DefineType({.Id = "table", .Label = "Table"});
			call.ReturnNumber(Store(call, object));
		}

		void DefineType(ScriptCall &call) {
			auto registry = FindOwnRegistry(call);
			const std::string id = call.AsBoundedString(1, 128);
			const ScriptValue spec = Read(call, 2);
			ang::DataType type{
				.Id = id, .Label = IsRecord(spec) ? FieldText(call, spec, "Label") : std::string()
			};
			if (const ScriptValue *wire = IsRecord(spec) ? Field(spec, "Wire") : nullptr;
				wire && wire->Tag == ValueTag::Color3) {
				type.Wire = wire->Colour;
			}
			// The dot a port of this type draws on a canvas.
			if (IsRecord(spec)) {
				const std::string shape = FieldText(call, spec, "Shape");
				if (shape == "Square") {
					registry->Shapes[id] = gui::NodePortShape::Square;
				} else if (shape == "Diamond") {
					registry->Shapes[id] = gui::NodePortShape::Diamond;
				} else if (shape == "Circle") {
					registry->Shapes[id] = gui::NodePortShape::Circle;
				} else if (!shape.empty()) {
					call.Raise("NodeGraph: a type's Shape is Circle, Square or Diamond");
				}
			}
			// A type that already exists, such as `number`, keeps its
			// definition and takes the new look.
			if (registry->Types.FindType(id) != nullptr) {
				if (IsRecord(spec) && Field(spec, "Wire") != nullptr) {
					registry->Wires[id] = type.Wire;
				}
				return;
			}
			const ang::RegistryResult result = registry->Types.DefineType(std::move(type));
			if (!result.Ok) {
				call.Raise(("NodeGraph: " + result.Error).c_str());
			}
		}

		void DefineNode(ScriptCall &call) {
			auto registry = FindOwnRegistry(call);
			const ScriptValue spec = Read(call, 1);
			if (!IsRecord(spec)) {
				call.Raise("NodeGraph: DefineNode takes a table");
			}
			ang::NodeDef def;
			def.Id = FieldText(call, spec, "Id");
			def.Version = static_cast<uint32_t>(std::max(1.0, FieldNumber(spec, "Version", 1.0)));
			def.Category = FieldText(call, spec, "Category");
			def.Label = FieldText(call, spec, "Label");
			def.Pure = FieldBoolean(spec, "Pure", true) ? ang::Purity::Pure : ang::Purity::Impure;
			for (const ScriptValue &port : FieldList(call, spec, "Inputs")) {
				def.Inputs.push_back(ReadPort(call, port, ang::Direction::Input));
			}
			for (const ScriptValue &port : FieldList(call, spec, "Outputs")) {
				def.Outputs.push_back(ReadPort(call, port, ang::Direction::Output));
			}
			for (const ScriptValue &param : FieldList(call, spec, "Params")) {
				if (!IsRecord(param)) {
					call.Raise("NodeGraph: a param is a table with Name and Type");
				}
				ang::ParamDef entry{
					.Name = FieldText(call, param, "Name"),
					.Type = FieldText(call, param, "Type", std::string(ang::ANY_TYPE)),
					.Label = FieldText(call, param, "Label"),
					.Widget = FieldText(call, param, "Widget"),
					.Minimum = FieldNumber(param, "Minimum", 0.0),
					.Maximum = FieldNumber(param, "Maximum", 0.0),
				};
				if (const ScriptValue *fallback = Field(param, "Default")) {
					entry.Default = ToGraphValue(*fallback, entry.Type);
				}
				for (const ScriptValue &choice : FieldList(call, param, "Choices")) {
					if (choice.Tag == ValueTag::String) {
						entry.Choices.push_back(choice.Text);
					}
				}
				def.Params.push_back(std::move(entry));
			}
			for (const ScriptValue &route : FieldList(call, spec, "Bypass")) {
				if (IsRecord(route)) {
					def.Bypass.push_back({FieldText(call, route, "Input"), FieldText(call, route, "Output")});
				}
			}
			// How the type draws on a canvas: icon, accent, subtitle, footer, width.
			NodeLook look{
				.Icon = FieldText(call, spec, "Icon"),
				.Subtitle = FieldText(call, spec, "Subtitle"),
				.Footer = FieldText(call, spec, "Footer"),
				.Width = static_cast<float>(std::clamp(FieldNumber(spec, "Width", 0.0), 0.0, 2048.0)),
			};
			if (const ScriptValue *accent = Field(spec, "Color"); accent && accent->Tag == ValueTag::Color3) {
				look.Accent = accent->Colour;
			}
			const std::string lookId = def.Id;
			if (!call.IsNil(2)) {
				const CallbackRef evaluate = call.RetainCallback(2);
				registry->Retained->Held.push_back(evaluate);
				NodeGraphLibrary::State *state = &StateOf(call);
				const bool readOnly = def.Pure == ang::Purity::Pure;
				std::vector<std::string> outputs;
				std::vector<std::string> outputTypes;
				for (const ang::PortDef &port : def.Outputs) {
					outputs.push_back(port.Name);
					outputTypes.push_back(port.Type);
				}
				std::vector<std::string> inputs;
				for (const ang::PortDef &port : def.Inputs) {
					inputs.push_back(port.Name);
				}
				std::vector<std::string> params;
				for (const ang::ParamDef &param : def.Params) {
					params.push_back(param.Name);
				}
				def.Evaluate = [state, evaluate, readOnly, inputs, outputs, outputTypes, params](
								   ang::EvalContext &context
							   ) {
					if (state->ActiveCall == nullptr) {
						return ang::NodeResult::Failure("script nodes run only inside Runner:Run");
					}
					ScriptValue given(ValueTag::Map);
					for (const std::string &input : inputs) {
						given.Entries.emplace_back(input, ToScript(*state, context.Input(input)));
					}
					// `ctx.Params`: the node's params, defaults filled in.
					ScriptValue values(ValueTag::Map);
					for (const std::string &param : params) {
						values.Entries.emplace_back(param, ToScript(*state, context.Param(param)));
					}
					ScriptValue info =
						MapOf({{"Node", Text(context.NodeId())}, {"Params", std::move(values)}});
					const std::array arguments{std::move(info), std::move(given)};
					ScriptValue result;
					std::string error;
					if (!state->ActiveCall->InvokeCallback(evaluate, arguments, result, error, readOnly)) {
						return ang::NodeResult::Failure(error);
					}
					if (result.Tag == ValueTag::Nil) {
						return ang::NodeResult::Success();
					}
					if (!IsRecord(result)) {
						return ang::NodeResult::Failure("Evaluate must return a table of outputs");
					}
					for (size_t index = 0; index < outputs.size(); ++index) {
						if (const ScriptValue *value = Field(result, outputs[index])) {
							ang::Value output;
							if (!FromScript(*state, *value, outputTypes[index], output)) {
								return ang::NodeResult::Failure("the host value behind a handle is gone");
							}
							context.SetOutput(outputs[index], std::move(output));
						}
					}
					return ang::NodeResult::Success();
				};
			}
			const ang::RegistryResult result = registry->Types.DefineNode(std::move(def));
			if (!result.Ok) {
				call.Raise(("NodeGraph: " + result.Error).c_str());
			}
			registry->Looks[lookId] = std::move(look);
		}

		// --- graph ------------------------------------------------------------------------------

		void CreateGraph(ScriptCall &call) {
			auto registry = Find<RegistryObject>(call, 0, "registry");
			call.ReturnNumber(Store(call, std::make_shared<GraphObject>(GraphObject{.Types = registry})));
		}

		void AddNode(ScriptCall &call) {
			auto graph = Find<GraphObject>(call, 0, "graph");
			const std::string def = call.AsBoundedString(1, 128);
			const ScriptValue params = Read(call, 2);
			if (graph->Document.Nodes().size() >= StateOf(call).Bounds.MaximumNodes) {
				call.Raise("NodeGraph: graph node limit reached");
			}
			const auto definition = graph->Types->Types.FindNode(def);
			ang::NodeInstance node{
				.Id = call.IsNil(5) ? graph->Document.NewNodeId(def) : call.AsBoundedString(5, 128),
				.Def = def,
				.Version = definition != nullptr ? definition->Version : 0,
				.Position = {
					call.IsNil(3) ? 0.0f : static_cast<float>(call.AsNumber(3)),
					call.IsNil(4) ? 0.0f : static_cast<float>(call.AsNumber(4))
				},
			};
			if (IsRecord(params)) {
				for (const auto &[name, value] : params.Entries) {
					const ang::ParamDef *declared =
						definition != nullptr ? definition->FindParam(name) : nullptr;
					node.Params[name] =
						FromScript(call, value, declared != nullptr ? declared->Type : std::string_view{});
				}
			}
			const std::string id = node.Id;
			Edit(call, *graph, ang::edit::AddNode{std::move(node)});
			call.ReturnString(id);
		}

		void RemoveNode(ScriptCall &call) {
			auto graph = Find<GraphObject>(call, 0, "graph");
			call.ReturnBoolean(Remove(call, *graph, ang::edit::RemoveNode{call.AsBoundedString(1, 128)}));
		}

		ang::Link ReadLink(ScriptCall &call) {
			return {
				call.AsBoundedString(1, 128),
				call.AsBoundedString(2, 128),
				call.AsBoundedString(3, 128),
				call.AsBoundedString(4, 128)
			};
		}

		void Link(ScriptCall &call) {
			auto graph = Find<GraphObject>(call, 0, "graph");
			const ang::Link wire = ReadLink(call);
			if (graph->Document.Links().size() >= StateOf(call).Bounds.MaximumLinks) {
				call.Raise("NodeGraph: graph link limit reached");
			}
			const ang::LinkVerdict verdict = ang::CheckNewLink(graph->Document, graph->Types->Types, wire);
			if (!verdict.Ok) {
				call.Raise(("NodeGraph: link refused: " + verdict.Reason).c_str());
			}
			Edit(call, *graph, ang::edit::AddLink{wire});
		}

		void Unlink(ScriptCall &call) {
			auto graph = Find<GraphObject>(call, 0, "graph");
			call.ReturnBoolean(Remove(call, *graph, ang::edit::RemoveLink{ReadLink(call)}));
		}

		void SetParam(ScriptCall &call) {
			auto graph = Find<GraphObject>(call, 0, "graph");
			const std::string node = call.AsBoundedString(1, 128);
			const std::string name = call.AsBoundedString(2, 128);
			const ang::NodeInstance *instance = graph->Document.FindNode(node);
			const auto definition =
				instance != nullptr ? graph->Types->Types.FindNode(instance->Def) : nullptr;
			const ang::ParamDef *declared = definition != nullptr ? definition->FindParam(name) : nullptr;
			Edit(
				call,
				*graph,
				ang::edit::SetParam{
					node,
					name,
					FromScript(call, Read(call, 3), declared != nullptr ? declared->Type : std::string_view{})
				}
			);
		}

		void MoveNode(ScriptCall &call) {
			auto graph = Find<GraphObject>(call, 0, "graph");
			Edit(
				call,
				*graph,
				ang::edit::MoveNode{
					call.AsBoundedString(1, 128),
					{static_cast<float>(call.AsNumber(2)), static_cast<float>(call.AsNumber(3))}
				}
			);
		}

		void SetBypass(ScriptCall &call) {
			auto graph = Find<GraphObject>(call, 0, "graph");
			Edit(
				call,
				*graph,
				ang::edit::SetBypass{call.AsBoundedString(1, 128), call.OptionalBoolean(2, true)}
			);
		}

		void SetCollapsed(ScriptCall &call) {
			auto graph = Find<GraphObject>(call, 0, "graph");
			Edit(
				call,
				*graph,
				ang::edit::SetCollapsed{call.AsBoundedString(1, 128), call.OptionalBoolean(2, true)}
			);
		}

		// A disabled node is skipped by every run until it is enabled again.
		void SetDisabled(ScriptCall &call) {
			auto graph = Find<GraphObject>(call, 0, "graph");
			Edit(
				call,
				*graph,
				ang::edit::SetDisabled{call.AsBoundedString(1, 128), call.OptionalBoolean(2, true)}
			);
		}

		void GetNodes(ScriptCall &call) {
			auto graph = Find<GraphObject>(call, 0, "graph");
			ScriptValue nodes(ValueTag::Array);
			for (const ang::NodeInstance &node : graph->Document.Nodes()) {
				ScriptValue params(ValueTag::Map);
				for (const auto &[name, value] : node.Params) {
					params.Entries.emplace_back(name, ToScript(StateOf(call), value));
				}
				nodes.Items.push_back(MapOf({
					{"Bypassed", Boolean(node.Bypassed)},
					{"Collapsed", Boolean(node.Collapsed)},
					{"Def", Text(node.Def)},
					{"Disabled", Boolean(node.Disabled)},
					{"Id", Text(node.Id)},
					{"Params", std::move(params)},
					{"X", Number(node.Position.X)},
					{"Y", Number(node.Position.Y)},
				}));
			}
			call.ReturnValue(nodes);
		}

		void GetLinks(ScriptCall &call) {
			auto graph = Find<GraphObject>(call, 0, "graph");
			ScriptValue links(ValueTag::Array);
			for (const ang::Link &wire : graph->Document.Links()) {
				links.Items.push_back(MapOf({
					{"From", Text(wire.FromNode)},
					{"FromPort", Text(wire.FromPort)},
					{"To", Text(wire.ToNode)},
					{"ToPort", Text(wire.ToPort)},
				}));
			}
			call.ReturnValue(links);
		}

		// --- documents ----------------------------------------------------------------------------

		void Save(ScriptCall &call) {
			auto graph = Find<GraphObject>(call, 0, "graph");
			std::string text, error;
			if (!ang::WriteGraph(graph->Document, text, error)) {
				call.Raise(("NodeGraph: " + error).c_str());
			}
			call.ReturnString(text);
		}

		void Load(ScriptCall &call) {
			auto graph = Find<GraphObject>(call, 0, "graph");
			if (graph->ReadOnly) {
				call.Raise("NodeGraph: this graph is read-only");
			}
			const NodeGraphLimits &limits = StateOf(call).Bounds;
			const std::string text = call.AsString(1);
			std::string error;
			if (!ang::ReadGraph(
					text,
					graph->Document,
					error,
					{.MaximumBytes = limits.MaximumValueBytes,
					 .MaximumNodes = limits.MaximumNodes,
					 .MaximumLinks = limits.MaximumLinks}
				)) {
				call.Raise(("NodeGraph: " + error).c_str());
			}
		}

		// Hands an opened engine graph to the prelude as its two handles.
		void ReturnOpened(ScriptCall &call, ang::Registry types, GraphObject graph) {
			auto registry = std::make_shared<RegistryObject>();
			registry->Types = std::move(types);
			registry->Locked = true;
			graph.Types = registry;
			const uint32_t registryHandle = Store(call, registry);
			const uint32_t graphHandle = Store(call, std::make_shared<GraphObject>(std::move(graph)));
			call.ReturnValue(MapOf({{"Graph", Number(graphHandle)}, {"Registry", Number(registryHandle)}}));
		}

		void OpenImageGraph(ScriptCall &call) {
			const std::string encoded = call.AsString(0);
			imagegraph::Document document;
			imagegraph::Diagnostic diagnostic;
			GraphObject graph;
			if (encoded.empty()) {
				call.Raise("NodeGraph: the image graph has no runtime document");
			}
			if (!imagegraph::Read(encoded, document, diagnostic) ||
				!imagegraph::ToAngGraph(document, graph.Document, diagnostic)) {
				call.Raise(
					("NodeGraph: image graph refused: " + diagnostic.Node + " " + diagnostic.Message).c_str()
				);
			}
			graph.Image = std::move(document);
			ReturnOpened(call, imagegraph::GraphTypes(), std::move(graph));
		}

		[[noreturn]] void RefuseImage(ScriptCall &call, const imagegraph::Diagnostic &diagnostic) {
			const std::string message = "NodeGraph: image graph refused: " +
										(diagnostic.Node.empty() ? std::string() : diagnostic.Node + " ") +
										diagnostic.Message;
			call.Raise(message.c_str());
			std::abort();
		}

		std::shared_ptr<GraphObject> FindImage(ScriptCall &call) {
			auto graph = Find<GraphObject>(call, 0, "graph");
			if (!graph->Image) call.Raise("NodeGraph: only an image graph has image outputs and inputs");
			return graph;
		}

		// The image graph document the edited graph describes. Bindings to removed
		// nodes go with them; an output of one is refused. `extra` adds a private
		// output so a graph with none can still evaluate one node.
		bool BuildImageDocument(
			const GraphObject &graph,
			imagegraph::Document &out,
			imagegraph::Diagnostic &diagnostic,
			const imagegraph::Output *extra = nullptr
		) {
			std::vector<imagegraph::Output> outputs = graph.Image->Outputs;
			if (extra != nullptr) outputs.push_back(*extra);
			imagegraph::Document document;
			if (!imagegraph::FromAngGraph(graph.Document, outputs, document, diagnostic)) return false;
			document.Parameters = graph.Image->Parameters;
			document.Storage = graph.Image->Storage;
			for (const imagegraph::Binding &binding : graph.Image->Bindings)
				if (graph.Document.FindNode(binding.Node) != nullptr) document.Bindings.push_back(binding);
			out = std::move(document);
			return true;
		}

		void WriteImageGraph(ScriptCall &call) {
			auto graph = Find<GraphObject>(call, 0, "graph");
			if (!graph->Image) {
				call.Raise("NodeGraph: only an image graph can be written as an image document");
			}
			imagegraph::Document document;
			imagegraph::Diagnostic diagnostic;
			std::string encoded;
			if (!BuildImageDocument(*graph, document, diagnostic) ||
				!imagegraph::Write(document, encoded, diagnostic))
				RefuseImage(call, diagnostic);
			call.ReturnString(encoded);
		}

		// An empty image graph over the composer's node types, with no outputs yet.
		void NewImageGraph(ScriptCall &call) {
			ReturnOpened(call, imagegraph::GraphTypes(), GraphObject{.Image = imagegraph::Document{}});
		}

		ScriptValue InputScript(const imagegraph::InputValue &value) {
			if (const auto *number = std::get_if<double>(&value)) return Number(*number);
			if (const auto *flag = std::get_if<bool>(&value)) return Boolean(*flag);
			if (const auto *colour = std::get_if<std::array<uint8_t, 4>>(&value))
				return Colour({(*colour)[0] / 255.0f, (*colour)[1] / 255.0f, (*colour)[2] / 255.0f});
			return Text(std::get<std::string>(value));
		}

		imagegraph::InputValue ReadInput(ScriptCall &call, size_t index) {
			ScriptValue value;
			CodecStatus why{};
			if (!call.ReadValue(index, value, why))
				call.Raise("NodeGraph: image inputs are a number, boolean, Color3 or string");
			switch (value.Tag) {
			case ValueTag::Number:
				if (!std::isfinite(value.Number)) call.Raise("NodeGraph: image input numbers must be finite");
				return value.Number;
			case ValueTag::True:
			case ValueTag::False:
				return value.Tag == ValueTag::True;
			case ValueTag::String:
				return value.Text;
			case ValueTag::Color3: {
				std::array<uint8_t, 4> rgba{0, 0, 0, 255};
				const std::array channels{value.Colour.R, value.Colour.G, value.Colour.B};
				for (size_t channel = 0; channel < 3; ++channel) {
					if (!std::isfinite(channels[channel]) || channels[channel] < 0 || channels[channel] > 1)
						call.Raise("NodeGraph: image input colours must be within 0..1");
					rgba[channel] = static_cast<uint8_t>(std::lround(channels[channel] * 255));
				}
				return rgba;
			}
			default:
				call.Raise("NodeGraph: image inputs are a number, boolean, Color3 or string");
			}
			return 0.0;
		}

		void ImageOutputs(ScriptCall &call) {
			auto graph = FindImage(call);
			ScriptValue list(ValueTag::Array);
			for (const auto &output : graph->Image->Outputs)
				list.Items.push_back(MapOf({
					{"Name", Text(output.Name)},
					{"Node", Text(output.Node)},
					{"Space", Text(output.Space == imagegraph::OutputSpace::Linear ? "linear" : "srgb")},
					{"Format",
					 Text(
						 output.Format == imagegraph::OutputFormat::R16F	  ? "r16f"
						 : output.Format == imagegraph::OutputFormat::RGBA16F ? "rgba16f"
																			  : "rgba8"
					 )},
				}));
			call.ReturnValue(list);
		}

		// Adds or moves an output. Runtime outputs are portable tokens.
		void SetImageOutput(ScriptCall &call) {
			auto graph = FindImage(call);
			const std::string name = call.AsBoundedString(1, 128);
			const std::string node = call.AsBoundedString(2, 128);
			if (!imagegraph::IsReferenceToken(name))
				call.Raise("NodeGraph: an image output name is 1 to 128 of A-Z a-z 0-9 _ - .");
			if (graph->Document.FindNode(node) == nullptr)
				call.Raise("NodeGraph: the output node does not exist");
			imagegraph::Output output{name, node};
			if (!call.IsNil(3)) {
				ScriptValue options;
				CodecStatus why{};
				if (!call.ReadValue(3, options, why) || !IsRecord(options))
					call.Raise("NodeGraph: output options are { Space = ..., Format = ... }");
				const std::string space = FieldText(call, options, "Space", "srgb");
				const std::string format = FieldText(call, options, "Format", "rgba8");
				if (space != "srgb" && space != "linear")
					call.Raise("NodeGraph: Space is \"srgb\" or \"linear\"");
				output.Space =
					space == "linear" ? imagegraph::OutputSpace::Linear : imagegraph::OutputSpace::SRGB;
				if (format == "rgba8")
					output.Format = imagegraph::OutputFormat::RGBA8;
				else if (format == "r16f")
					output.Format = imagegraph::OutputFormat::R16F;
				else if (format == "rgba16f")
					output.Format = imagegraph::OutputFormat::RGBA16F;
				else
					call.Raise("NodeGraph: Format is \"rgba8\", \"r16f\" or \"rgba16f\"");
			}
			auto &outputs = graph->Image->Outputs;
			const auto found = std::find_if(outputs.begin(), outputs.end(), [&](const auto &item) {
				return item.Name == name;
			});
			if (found != outputs.end())
				*found = std::move(output);
			else {
				if (outputs.size() >= imagegraph::Limits::MaximumOutputs)
					call.Raise("NodeGraph: an image graph has at most 16 outputs");
				outputs.push_back(std::move(output));
			}
		}

		void RemoveImageOutput(ScriptCall &call) {
			auto graph = FindImage(call);
			const std::string name = call.AsBoundedString(1, 128);
			call.ReturnBoolean(std::erase_if(graph->Image->Outputs, [&](const auto &output) {
								   return output.Name == name;
							   }) > 0);
		}

		void ImageParameters(ScriptCall &call) {
			auto graph = FindImage(call);
			ScriptValue list(ValueTag::Array);
			for (const auto &parameter : graph->Image->Parameters)
				list.Items.push_back(
					MapOf({{"Name", Text(parameter.Name)}, {"Default", InputScript(parameter.Default)}})
				);
			call.ReturnValue(list);
		}

		// The value type a bound node property takes, or -1 when it cannot be bound.
		int BoundType(
			ScriptCall &call, const GraphObject &graph, std::string_view node, std::string_view property
		) {
			const auto *placed = graph.Document.FindNode(node);
			if (placed == nullptr) return -1;
			imagegraph::Operation operation;
			imagegraph::Diagnostic diagnostic;
			if (!imagegraph::ReadGraphOperation(*placed, operation, diagnostic))
				RefuseImage(call, diagnostic);
			return imagegraph::PropertyType(operation, property);
		}

		// Adds a named input or changes its default. A new type must still fit
		// every property the input is bound to.
		void SetImageParameter(ScriptCall &call) {
			auto graph = FindImage(call);
			const std::string name = call.AsBoundedString(1, 128);
			if (!imagegraph::IsReferenceToken(name))
				call.Raise("NodeGraph: an image input name is 1 to 128 of A-Z a-z 0-9 _ - .");
			imagegraph::InputValue value = ReadInput(call, 2);
			for (const auto &binding : graph->Image->Bindings)
				if (binding.Input == name && BoundType(call, *graph, binding.Node, binding.Property) !=
												 static_cast<int>(value.index()))
					call.Raise(("NodeGraph: input " + name + " is bound to " + binding.Node + "." +
								binding.Property + ", which takes another type")
								   .c_str());
			auto &parameters = graph->Image->Parameters;
			const auto found = std::find_if(parameters.begin(), parameters.end(), [&](const auto &item) {
				return item.Name == name;
			});
			if (found != parameters.end())
				found->Default = std::move(value);
			else {
				if (parameters.size() >= imagegraph::Limits::MaximumParameters)
					call.Raise("NodeGraph: an image graph has at most 64 inputs");
				parameters.push_back({name, std::move(value)});
			}
		}

		void RemoveImageParameter(ScriptCall &call) {
			auto graph = FindImage(call);
			const std::string name = call.AsBoundedString(1, 128);
			std::erase_if(graph->Image->Bindings, [&](const auto &binding) { return binding.Input == name; });
			call.ReturnBoolean(std::erase_if(graph->Image->Parameters, [&](const auto &parameter) {
								   return parameter.Name == name;
							   }) > 0);
		}

		void ImageBindings(ScriptCall &call) {
			auto graph = FindImage(call);
			ScriptValue list(ValueTag::Array);
			for (const auto &binding : graph->Image->Bindings)
				list.Items.push_back(MapOf({
					{"Node", Text(binding.Node)},
					{"Property", Text(binding.Property)},
					{"Input", Text(binding.Input)},
				}));
			call.ReturnValue(list);
		}

		// Binds a node property to a named input. A missing input is created from
		// the property's current value, as the Studio composer does.
		void BindImage(ScriptCall &call) {
			auto graph = FindImage(call);
			const std::string node = call.AsBoundedString(1, 128);
			const std::string property = call.AsBoundedString(2, 128);
			const std::string input = call.AsBoundedString(3, 128);
			if (!imagegraph::IsReferenceToken(input))
				call.Raise("NodeGraph: an image input name is 1 to 128 of A-Z a-z 0-9 _ - .");
			const auto *placed = graph->Document.FindNode(node);
			if (placed == nullptr) call.Raise("NodeGraph: the bound node does not exist");
			imagegraph::Operation operation;
			imagegraph::Diagnostic diagnostic;
			if (!imagegraph::ReadGraphOperation(*placed, operation, diagnostic))
				RefuseImage(call, diagnostic);
			const int type = imagegraph::PropertyType(operation, property);
			if (type < 0) call.Raise(("NodeGraph: " + node + "." + property + " cannot be bound").c_str());
			auto &parameters = graph->Image->Parameters;
			const auto found = std::find_if(parameters.begin(), parameters.end(), [&](const auto &item) {
				return item.Name == input;
			});
			if (found != parameters.end() && static_cast<int>(found->Default.index()) != type)
				call.Raise(
					("NodeGraph: input " + input + " has another type than " + node + "." + property).c_str()
				);
			auto &bindings = graph->Image->Bindings;
			if (found == parameters.end()) {
				if (parameters.size() >= imagegraph::Limits::MaximumParameters)
					call.Raise("NodeGraph: an image graph has at most 64 inputs");
				imagegraph::InputValue initial;
				if (!imagegraph::GetProperty(operation, property, initial))
					call.Raise("NodeGraph: the property has no value to start the input from");
				parameters.push_back({input, std::move(initial)});
			}
			std::erase_if(bindings, [&](const auto &binding) {
				return binding.Node == node && binding.Property == property;
			});
			if (bindings.size() >= imagegraph::Limits::MaximumBindings)
				call.Raise("NodeGraph: an image graph has at most 256 bindings");
			bindings.push_back({node, property, input});
		}

		void UnbindImage(ScriptCall &call) {
			auto graph = FindImage(call);
			const std::string node = call.AsBoundedString(1, 128);
			const std::string property = call.AsBoundedString(2, 128);
			call.ReturnBoolean(std::erase_if(graph->Image->Bindings, [&](const auto &binding) {
								   return binding.Node == node && binding.Property == property;
							   }) > 0);
		}

		void SetImagePrecision(ScriptCall &call) {
			auto graph = FindImage(call);
			const std::string precision = call.AsBoundedString(1, 16);
			if (precision != "byte" && precision != "wide")
				call.Raise("NodeGraph: precision is \"byte\" or \"wide\"");
			graph->Image->Storage =
				precision == "wide" ? imagegraph::Precision::Wide : imagegraph::Precision::Byte;
		}

		void ImagePrecision(ScriptCall &call) {
			call.ReturnString(
				FindImage(call)->Image->Storage == imagegraph::Precision::Wide ? "wide" : "byte"
			);
		}

		std::string_view PropertyKindName(imagegraph::PropertyKind kind) {
			using enum imagegraph::PropertyKind;
			switch (kind) {
			case Dimension:
				return "dimension";
			case Count:
				return "count";
			case Offset:
				return "offset";
			case Number:
				return "number";
			case Flag:
				return "flag";
			case Choice:
				return "choice";
			case Colour:
				return "colour";
			case Text:
				return "text";
			case Stops:
				return "stops";
			case Vector:
				return "vector";
			case ChannelSet:
				return "channels";
			case Picks:
				return "picks";
			case Rows:
				return "rows";
			}
			return "number";
		}

		// Every image node kind: its ports and its properties, from the same tables
		// the evaluator and the composer use.
		void ImageKinds(ScriptCall &call) {
			ScriptValue kinds(ValueTag::Array);
			for (const auto &type : imagegraph::GraphTypes().Nodes()) {
				if (type->Category != "Image Composer") continue;
				ScriptValue inputs(ValueTag::Array);
				for (const auto &port : type->Inputs)
					inputs.Items.push_back(
						MapOf({{"Name", Text(port.Name)}, {"Optional", Boolean(port.Optional)}})
					);
				ScriptValue properties(ValueTag::Array);
				for (const auto &spec : imagegraph::DescribeKind(type->Id)) {
					ScriptValue choices(ValueTag::Array);
					for (const auto &choice : spec.Choices)
						choices.Items.push_back(Text(choice));
					properties.Items.push_back(MapOf({
						{"Key", Text(spec.Key)},
						{"Kind", Text(PropertyKindName(spec.Kind))},
						{"Minimum", Number(spec.Minimum)},
						{"Maximum", Number(spec.Maximum)},
						{"Choices", choices},
						{"Bindable", Boolean(spec.Bindable)},
					}));
				}
				kinds.Items.push_back(MapOf({
					{"Id", Text(type->Id)},
					{"Label", Text(type->Label)},
					{"Inputs", inputs},
					{"Properties", properties},
				}));
			}
			call.ReturnValue(kinds);
		}

		// Starts a stepped CPU evaluation of an output, or of one node when the
		// third argument is true. Sources resolve in the calling world.
		void BeginImageRun(ScriptCall &call) {
			auto graph = FindImage(call);
			const std::string target = call.IsNil(1) ? std::string() : call.AsBoundedString(1, 128);
			ScriptValue flag;
			CodecStatus why{};
			const bool node = !call.IsNil(2) && call.ReadValue(2, flag, why) && flag.Tag == ValueTag::True;
			imagegraph::Document document;
			imagegraph::Diagnostic diagnostic;
			const imagegraph::Output probe{"step.probe", target};
			if (!BuildImageDocument(
					*graph, document, diagnostic, node && graph->Image->Outputs.empty() ? &probe : nullptr
				))
				RefuseImage(call, diagnostic);
			auto run = std::make_shared<ImageRunObject>();
			if (!run->Run.Begin(document, target, node, WorldResolvers(call.World()), diagnostic))
				RefuseImage(call, diagnostic);
			call.ReturnNumber(Store(call, run));
		}

		ScriptValue RunProgress(const imagegraph::Stepper &run) {
			ScriptValue nodes(ValueTag::Array);
			std::string current;
			for (const auto &node : run.Nodes()) {
				if (current.empty() && !node.Done) current = node.Id;
				nodes.Items.push_back(MapOf({
					{"Id", Text(node.Id)},
					{"Kind", Text(node.Kind)},
					{"Done", Boolean(node.Done)},
					{"Milliseconds", Number(node.Milliseconds)},
					{"Width", Number(node.Width)},
					{"Height", Number(node.Height)},
				}));
			}
			return MapOf({
				{"Done", Number(static_cast<double>(run.Done()))},
				{"Total", Number(static_cast<double>(run.Total()))},
				{"Finished", Boolean(run.Finished())},
				{"Next", current.empty() ? ScriptValue(ValueTag::Nil) : Text(current)},
				{"Nodes", nodes},
			});
		}

		// Runs up to count nodes (all when nil) and returns the progress.
		void StepImageRun(ScriptCall &call) {
			auto run = Find<ImageRunObject>(call, 0, "image run");
			const size_t count =
				call.IsNil(1) ? run->Run.Total() : static_cast<size_t>(std::max(0.0, call.AsNumber(1)));
			imagegraph::Diagnostic diagnostic;
			if (!run->Run.Step(count, diagnostic)) RefuseImage(call, diagnostic);
			call.ReturnValue(RunProgress(run->Run));
		}

		void ImageRunProgress(ScriptCall &call) {
			call.ReturnValue(RunProgress(Find<ImageRunObject>(call, 0, "image run")->Run));
		}

		// A finished node's RGBA8 pixels, or the run's result when the id is nil.
		void ReadImageRun(ScriptCall &call) {
			auto run = Find<ImageRunObject>(call, 0, "image run");
			imagegraph::Image image;
			imagegraph::Diagnostic diagnostic;
			const bool read = call.IsNil(1)
								  ? run->Run.Result(image, diagnostic)
								  : run->Run.NodeImage(call.AsBoundedString(1, 128), image, diagnostic);
			if (!read) RefuseImage(call, diagnostic);
			call.ReturnBytes(image.Pixels);
		}

		void OpenProcedural(ScriptCall &call) {
			const ecs::Store &store = call.World();
			const auto *authority = ecs::Components::Assigned<ProceduralAuthority>().IsValid()
										? store.Resource<ProceduralAuthority>()
										: nullptr;
			procedural::Recipe recipe;
			procedural::Diagnostic diagnostic;
			GraphObject graph{.ReadOnly = true};
			if (authority == nullptr || authority->RecipeBytes.empty() ||
				procedural::DecodeRecipe(authority->RecipeBytes, recipe, diagnostic) !=
					procedural::Status::Ok ||
				!procedural::ToAngGraph(recipe, graph.Document)) {
				call.Raise("NodeGraph: this world has no procedural recipe");
			}
			ReturnOpened(call, procedural::RecipeGraphTypes(), std::move(graph));
		}

		void HostGraphNames(ScriptCall &call) {
			const auto &host = StateOf(call).Host;
			ScriptValue names(ValueTag::Array);
			if (host != nullptr && host->Names) {
				for (const std::string &name : host->Names()) {
					names.Items.push_back(Text(name));
				}
			}
			call.ReturnValue(names);
		}

		void OpenHostGraph(ScriptCall &call) {
			const auto &host = StateOf(call).Host;
			const std::string name = call.AsBoundedString(0, 256);
			if (host == nullptr || !host->Open) {
				call.Raise("NodeGraph: this host shows no graphs");
			}
			ang::Registry types;
			GraphObject graph{.ReadOnly = true};
			std::string error;
			if (!host->Open(name, types, graph.Document, error)) {
				call.Raise(("NodeGraph: " + error).c_str());
			}
			ReturnOpened(call, std::move(types), std::move(graph));
		}

		ang::Domain ReadDomain(ScriptCall &call, size_t index) {
			if (call.IsNil(index)) {
				return ang::Domain::Tool;
			}
			const auto domain = ang::DomainFromName(call.AsBoundedString(index, 16));
			if (!domain) {
				call.Raise("NodeGraph: domain is Tick, Frame or Tool");
			}
			return *domain;
		}

		void Validate(ScriptCall &call) {
			auto graph = Find<GraphObject>(call, 0, "graph");
			ang::Plan plan;
			const ang::CompileResult result =
				ang::Compile(graph->Document, graph->Types->Types, {.Runs = ReadDomain(call, 1)}, plan);
			ScriptValue found(ValueTag::Array);
			for (const ang::Diagnostic &diagnostic : result.Diagnostics) {
				found.Items.push_back(MapOf({
					{"Code", Text(ang::Describe(diagnostic.Code))},
					{"Message", Text(diagnostic.Message)},
					{"Node", Text(diagnostic.Node)},
					{"Port", Text(diagnostic.Port)},
				}));
			}
			call.ReturnValue(found);
		}

		// --- runner -----------------------------------------------------------------------------

		void CreateRunner(ScriptCall &call) {
			auto graph = Find<GraphObject>(call, 0, "graph");
			auto runner = std::make_shared<RunnerObject>();
			runner->Source = graph;
			runner->Runs = ReadDomain(call, 1);
			runner->Retained->Release = StateOf(call).Release;
			runner->Run = std::make_unique<ang::Runner>(
				Compile(call, *graph, runner->Runs),
				ang::RunnerOptions{
					.MaximumMilliseconds = StateOf(call).Bounds.MaximumRunMilliseconds,
					.MaximumProducedBytes = StateOf(call).Bounds.MaximumValueBytes,
				}
			);
			runner->CompiledRevision = graph->Document.Revision();
			call.ReturnNumber(Store(call, runner));
		}

		void SetHook(ScriptCall &call) {
			auto runner = Find<RunnerObject>(call, 0, "runner");
			const std::string name = call.AsBoundedString(1, 32);
			static constexpr std::array<std::string_view, 6> NAMES{
				"PreRun", "PostRun", "PreNode", "PostNode", "PreCompute", "PostCompute"
			};
			if (std::find(NAMES.begin(), NAMES.end(), name) == NAMES.end()) {
				call.Raise(
					"NodeGraph: hooks are PreRun, PostRun, PreNode, PostNode, PreCompute and PostCompute"
				);
			}
			if (auto found = runner->Hooks.find(name); found != runner->Hooks.end()) {
				std::erase(runner->Retained->Held, found->second);
				call.ReleaseCallback(found->second);
				runner->Hooks.erase(found);
			}
			if (!call.IsNil(2)) {
				const CallbackRef hook = call.RetainCallback(2);
				runner->Retained->Held.push_back(hook);
				runner->Hooks.emplace(name, hook);
			}
		}

		// Installs ang hooks that queue events for the hooks a script set. Each
		// names its hook rather than the function, so one a script has replaced
		// since is never called.
		void ArmHooks(RunnerObject &runner) {
			ang::Hooks &hooks = runner.Run->Callbacks();
			hooks = {};
			const auto queue = [queue = runner.Queue](const char *name, ScriptValue info) {
				const std::lock_guard lock(queue->Lock);
				queue->Events.push_back({name, std::move(info)});
			};
			const auto hook = [&](const char *name) { return runner.Hooks.contains(name); };
			if (hook("PreRun")) {
				hooks.PreRun = [queue](const ang::RunInfo &info) {
					queue("PreRun", MapOf({{"RunNumber", Number(static_cast<double>(info.RunNumber))}}));
				};
			}
			if (hook("PostRun")) {
				hooks.PostRun = [queue](const ang::RunInfo &info) {
					queue(
						"PostRun",
						MapOf(
							{{"Milliseconds", Number(info.Report->Milliseconds)},
							 {"RunNumber", Number(static_cast<double>(info.RunNumber))}}
						)
					);
				};
			}
			if (hook("PreNode")) {
				hooks.PreNode = [queue](const ang::NodeInfo &info) { queue("PreNode", NodeInfo(info)); };
			}
			if (hook("PostNode")) {
				hooks.PostNode = [queue](const ang::NodeInfo &info, ang::NodeStatus status) {
					ScriptValue entry = NodeInfo(info);
					entry.Entries.emplace_back("Status", Text(ang::Describe(status)));
					queue("PostNode", std::move(entry));
				};
			}
			if (hook("PreCompute")) {
				hooks.PreCompute = [queue](const ang::NodeInfo &info) {
					queue("PreCompute", NodeInfo(info));
				};
			}
			if (hook("PostCompute")) {
				hooks.PostCompute = [queue](const ang::NodeInfo &info, ang::ComputeResult &result) {
					ScriptValue entry = NodeInfo(info);
					entry.Entries.emplace_back("Status", Text(ang::Describe(result.Status)));
					queue("PostCompute", std::move(entry));
				};
			}
		}

		// Restores the enclosing call when a run ends, a raise included.
		struct ActiveScope {
			NodeGraphLibrary::State &State;
			ScriptCall *Previous;
			RunnerObject &Runner;
			ActiveScope(NodeGraphLibrary::State &state, ScriptCall &call, RunnerObject &runner)
				: State(state), Previous(state.ActiveCall), Runner(runner) {
				State.ActiveCall = &call;
				Runner.Running = true;
			}
			~ActiveScope() {
				State.ActiveCall = Previous;
				Runner.Running = false;
			}
		};

		void Run(ScriptCall &call) {
			auto runner = Find<RunnerObject>(call, 0, "runner");
			NodeGraphLibrary::State &state = StateOf(call);
			if (runner->Running) {
				call.Raise("NodeGraph: a runner cannot run itself from inside its own run");
			}
			if (runner->CompiledRevision != runner->Source->Document.Revision()) {
				runner->Run->SetPlan(Compile(call, *runner->Source, runner->Runs));
				runner->CompiledRevision = runner->Source->Document.Revision();
			}
			ang::RunInputs inputs;
			const ScriptValue given = Read(call, 1);
			if (IsRecord(given)) {
				const ang::Plan &plan = runner->Run->CurrentPlan();
				for (const auto &[node, ports] : given.Entries) {
					const int64_t index = plan.Find(node);
					if (index < 0 || !IsRecord(ports)) {
						continue;
					}
					for (const auto &[port, value] : ports.Entries) {
						std::string_view type;
						for (const ang::PlannedInput &input : plan.Nodes[static_cast<size_t>(index)].Inputs) {
							if (input.Port == port) {
								type = input.Type;
							}
						}
						inputs[node][port] = FromScript(call, value, type);
					}
				}
			}
			ArmHooks(*runner);
			ang::RunReport report;
			{
				const ActiveScope scope(state, call, *runner);
				report = runner->Run->Run(inputs);
			}
			runner->Last = report;
			// Deliver the hook events on the script thread, in firing order.
			std::vector<HookEvent> events;
			{
				const std::lock_guard lock(runner->Queue->Lock);
				events.swap(runner->Queue->Events);
			}
			for (const HookEvent &event : events) {
				const auto hook = runner->Hooks.find(event.Name);
				if (hook == runner->Hooks.end()) {
					continue;
				}
				ScriptValue ignored;
				std::string error;
				const std::array arguments{event.Info};
				if (!call.InvokeCallback(hook->second, arguments, ignored, error, false)) {
					call.Raise(("NodeGraph: hook failed: " + error).c_str());
				}
			}
			if (!report.LimitReached.empty()) {
				call.Raise(
					("NodeGraph: the run was stopped at its " + report.LimitReached + " limit").c_str()
				);
			}
			call.ReturnValue(Report(runner->Run->CurrentPlan(), report));
		}

		void Output(ScriptCall &call) {
			auto runner = Find<RunnerObject>(call, 0, "runner");
			const ang::Value *value =
				runner->Run->Output(call.AsBoundedString(1, 128), call.AsBoundedString(2, 128));
			if (value == nullptr) {
				call.ReturnNil();
				return;
			}
			call.ReturnValue(ToScript(StateOf(call), *value));
		}

		// --- view -------------------------------------------------------------------------------

		angview::Theme ReadTheme(ScriptCall &call, const ScriptValue &options, angview::Theme theme) {
			if (!IsRecord(options)) {
				return theme;
			}
			const std::string preset = FieldText(call, options, "Theme");
			if (!preset.empty()) {
				const auto found = angview::Theme::Preset(preset);
				if (!found) {
					call.Raise("NodeGraph: themes are Dark, HighContrast, Blueprint and Minimal");
				}
				theme = *found;
			}
			const auto colour = [&](std::string_view key, angview::Rgba &out) {
				if (const ScriptValue *value = Field(options, key); value && value->Tag == ValueTag::Color3) {
					out = angview::FromColor3(value->Colour, out.A);
				}
			};
			colour("Background", theme.Background);
			colour("NodeBody", theme.NodeBody);
			colour("NodeHeader", theme.NodeHeader);
			colour("NodeBorder", theme.NodeBorder);
			colour("Text", theme.Text);
			theme.ShowGrid = FieldBoolean(options, "ShowGrid", theme.ShowGrid);
			theme.ShowTimings = FieldBoolean(options, "ShowTimings", theme.ShowTimings);
			theme.NodeWidth = static_cast<float>(FieldNumber(options, "NodeWidth", theme.NodeWidth));
			const std::string wires = FieldText(call, options, "Wires");
			if (wires == "Bezier") {
				theme.Wires = angview::WireStyle::Bezier;
			} else if (wires == "Straight") {
				theme.Wires = angview::WireStyle::Straight;
			} else if (wires == "Orthogonal") {
				theme.Wires = angview::WireStyle::Orthogonal;
			}
			return theme;
		}

		void CreateView(ScriptCall &call) {
			auto graph = Find<GraphObject>(call, 0, "graph");
			auto view = std::make_shared<ViewObject>();
			view->Source = graph;
			view->Interaction = std::make_unique<angview::View>(
				graph->Document, graph->Types->Types, ReadTheme(call, Read(call, 1), angview::Theme::Dark())
			);
			call.ReturnNumber(Store(call, view));
		}

		void SetViewTheme(ScriptCall &call) {
			auto view = Find<ViewObject>(call, 0, "view");
			view->Interaction->SetTheme(ReadTheme(call, Read(call, 1), view->Interaction->CurrentTheme()));
		}

		void SetViewRun(ScriptCall &call) {
			auto view = Find<ViewObject>(call, 0, "view");
			auto runner = Find<RunnerObject>(call, 1, "runner");
			view->Run = runner;
			const ang::RunTimeline &timeline = runner->Run->Timeline();
			view->Interaction->SetTimeline(timeline);
			// The last run's own report carries failure notes; without one, the
			// per-node statuses are rebuilt from the latest timeline samples.
			if (runner->Last.Nodes.size() == runner->Run->CurrentPlan().Nodes.size() &&
				!runner->Last.Nodes.empty()) {
				view->Interaction->SetRunReport(runner->Run->CurrentPlan(), runner->Last);
				return;
			}
			ang::RunReport report;
			report.Nodes.resize(runner->Run->CurrentPlan().Nodes.size());
			if (const ang::TimelineRun *latest = timeline.Latest()) {
				for (const ang::TimelineSample &sample : latest->Samples) {
					if (sample.Node < report.Nodes.size()) {
						report.Nodes[sample.Node].Status = sample.Outcome;
						report.Nodes[sample.Node].Milliseconds =
							static_cast<double>(sample.EndNanoseconds - sample.BeginNanoseconds) / 1.0e6;
					}
				}
			}
			view->Interaction->SetRunReport(runner->Run->CurrentPlan(), report);
		}

		const char *KindName(angview::DrawKind kind) {
			switch (kind) {
			case angview::DrawKind::Rect:
				return "Rect";
			case angview::DrawKind::Line:
				return "Line";
			case angview::DrawKind::Bezier:
				return "Bezier";
			case angview::DrawKind::Circle:
				return "Circle";
			case angview::DrawKind::Diamond:
				return "Diamond";
			case angview::DrawKind::Text:
				return "Text";
			case angview::DrawKind::Image:
				return "Image";
			case angview::DrawKind::PushClip:
				return "PushClip";
			case angview::DrawKind::PopClip:
				return "PopClip";
			}
			return "Rect";
		}

		void GetDrawCommands(ScriptCall &call) {
			auto view = Find<ViewObject>(call, 0, "view");
			view->Interaction->SetViewport(
				{static_cast<float>(call.AsNumber(1)), static_cast<float>(call.AsNumber(2))}
			);
			ScriptValue commands(ValueTag::Array);
			for (const angview::DrawCommand &command : view->Interaction->Paint()) {
				commands.Items.push_back(MapOf({
					{"Ax", Number(command.A.X)},
					{"Ay", Number(command.A.Y)},
					{"Bx", Number(command.B.X)},
					{"By", Number(command.B.Y)},
					{"Cx", Number(command.C.X)},
					{"Cy", Number(command.C.Y)},
					{"Dx", Number(command.D.X)},
					{"Dy", Number(command.D.Y)},
					{"Fill", Colour({command.Fill.R, command.Fill.G, command.Fill.B})},
					{"FillAlpha", Number(command.Fill.A)},
					{"Kind", Text(KindName(command.Kind))},
					{"Radius", Number(command.Radius)},
					{"Stroke", Colour({command.Stroke.R, command.Stroke.G, command.Stroke.B})},
					{"StrokeAlpha", Number(command.Stroke.A)},
					{"Text", Text(command.Text)},
					{"TextSize", Number(command.TextSize)},
					{"Thickness", Number(command.Thickness)},
				}));
			}
			call.ReturnValue(commands);
		}

		// --- view on a NodeCanvas -----------------------------------------------------------------

		// A new child of the canvas. One under a client's own canvas belongs to
		// that client, so it never takes a row the authority may assign.
		ecs::Entity
		MakeChild(ecs::Store &store, ecs::Entity parent, std::string_view klass, std::string_view name) {
			const ecs::ClassId id = ecs::Classes::Find(core::Name(klass));
			const bool local = ecs::IsClientLocalInstance(store, parent);
			const ecs::Entity made =
				local ? store.CreatePredictedInstance(id, name) : store.CreateInstance(id, name);
			if (local) {
				store.Set(made, ecs::ClientLocal{});
			}
			store.SetParent(made, parent);
			return made;
		}

		ecs::Entity
		ChildNamed(ecs::Store &store, ecs::Entity parent, std::string_view name, std::string_view klass) {
			ecs::Entity found = ecs::NULL_ENTITY;
			store.EachChild(parent, [&](ecs::Entity child) {
				if (found == ecs::NULL_ENTITY && store.IsA(child, ecs::Classes::Find(core::Name(klass))) &&
					store.Get<ecs::InstanceName>(child) != nullptr &&
					store.Get<ecs::InstanceName>(child)->Value.Text() == name) {
					found = child;
				}
			});
			if (found != ecs::NULL_ENTITY) {
				return found;
			}
			return MakeChild(store, parent, klass, name);
		}

		void Box(ecs::Store &store, ecs::Entity entity, core::Vector2 position, core::Vector2 size) {
			gui::Element element = store.Get<gui::Element>(entity) != nullptr
									   ? *store.Get<gui::Element>(entity)
									   : gui::Element{};
			element.Position = core::UDim2{0.0f, position.X, 0.0f, position.Y};
			element.Size = core::UDim2{0.0f, size.X, 0.0f, size.Y};
			store.Set(entity, element);
		}

		void Fill(
			ecs::Store &store,
			ecs::Entity entity,
			const angview::Rgba &colour,
			const angview::Rgba &border,
			int32_t borderPixels
		) {
			gui::Background background = store.Get<gui::Background>(entity) != nullptr
											 ? *store.Get<gui::Background>(entity)
											 : gui::Background{};
			background.Color = {colour.R, colour.G, colour.B};
			background.Transparency = 1.0f - colour.A;
			background.BorderColor = {border.R, border.G, border.B};
			background.BorderSizePixel = borderPixels;
			store.Set(entity, background);
		}

		// The attribute a node instance carries its params in, so a copy the
		// canvas made of it (duplicate, paste, undo of a delete) comes back into
		// the graph with them.
		const core::Name PARAMS_ATTRIBUTE{"NodeGraphParams"};

		// A one-node document holding `node`'s def and params, or empty.
		std::string ParamsText(const ang::NodeInstance &node) {
			if (node.Params.empty()) {
				return {};
			}
			ang::Graph single;
			single.Apply(ang::edit::AddNode{{.Id = node.Id, .Def = node.Def, .Params = node.Params}});
			std::string text;
			std::string error;
			return ang::WriteGraph(single, text, error) ? text : std::string{};
		}

		// The params a copied node should start with: its own attribute, then
		// the node it was copied from by its `_N` stem, then none.
		std::map<std::string, ang::Value> CopiedParams(
			const ecs::Store &store, ecs::Entity entity, const ang::Graph &document, const std::string &id
		) {
			if (ecs::AttributeValue value; ecs::GetAttribute(store, entity, PARAMS_ATTRIBUTE, value) &&
										   value.Type == ecs::PropertyType::String) {
				ang::Graph single;
				std::string error;
				if (ang::ReadGraph(value.String, single, error) && single.Nodes().size() == 1) {
					return single.Nodes().front().Params;
				}
			}
			const size_t underscore = id.rfind('_');
			if (underscore != std::string::npos) {
				if (const ang::NodeInstance *source = document.FindNode(id.substr(0, underscore))) {
					return source->Params;
				}
			}
			return {};
		}

		// The dot a port of `type` draws: the registry's choice for the type,
		// then the theme's.
		gui::NodePortShape
		PortShapeOf(const RegistryObject &types, const angview::Theme &theme, const ang::TypeId &type) {
			if (const auto found = types.Shapes.find(type); found != types.Shapes.end()) {
				return found->second;
			}
			switch (theme.ShapeFor(type)) {
			case angview::PortShape::Circle:
				return gui::NodePortShape::Circle;
			case angview::PortShape::Square:
				return gui::NodePortShape::Square;
			case angview::PortShape::Diamond:
				return gui::NodePortShape::Diamond;
			}
			return gui::NodePortShape::Circle;
		}

		// The widget that edits `param`, showing `value`. False for a param
		// type no widget edits, such as a table.
		bool ParamWidget(const ang::ParamDef &param, const ang::Value &value, gui::NodeCanvasWidget &out) {
			out.Key = core::Name(param.Name);
			out.Caption = param.Label.empty() ? param.Name : param.Label;
			const std::string_view type = param.Type;
			if (type == "number" || type == "int" || type == "float") {
				const bool ranged = param.Maximum > param.Minimum;
				out.Kind = param.Widget == "slider" || (ranged && param.Widget.empty())
							   ? gui::NodeWidgetKind::Slider
							   : gui::NodeWidgetKind::Number;
				out.Minimum = param.Minimum;
				out.Maximum = param.Maximum;
				out.Step = type == "int" ? 1.0 : 0.0;
				out.Precision = type == "int" ? 0 : 2;
				out.Value = value.AsNumber(0.0);
				return true;
			}
			if (type == "bool") {
				out.Kind = gui::NodeWidgetKind::Toggle;
				out.Checked = value.AsNumber(0.0) != 0.0;
				return true;
			}
			if (type == "string" || type == "name") {
				const std::string *text = value.Get<std::string>();
				const core::Name *name = value.Get<core::Name>();
				out.Text = text != nullptr	 ? *text
						   : name != nullptr ? std::string(name->Text())
											 : std::string{};
				if (!param.Choices.empty() || param.Widget == "select") {
					out.Kind = gui::NodeWidgetKind::Dropdown;
					for (const std::string &choice : param.Choices) {
						out.Options += (out.Options.empty() ? "" : "\n") + choice;
					}
				} else {
					out.Kind = gui::NodeWidgetKind::Text;
				}
				return true;
			}
			if (type == "color3") {
				out.Kind = gui::NodeWidgetKind::Color;
				if (const core::Color3 *colour = value.Get<core::Color3>()) {
					out.Color = *colour;
				}
				return true;
			}
			return false;
		}

		// Whether a person changed what `before` showed, and the param value
		// the widget now holds.
		bool ChangedParam(
			const gui::NodeCanvasWidget &before,
			const gui::NodeCanvasWidget &now,
			const ang::ParamDef &param,
			ang::Value &out
		) {
			switch (now.Kind) {
			case gui::NodeWidgetKind::Slider:
			case gui::NodeWidgetKind::Number:
				if (now.Value == before.Value) {
					return false;
				}
				out = param.Type == "int" ? ang::Value(static_cast<int64_t>(std::llround(now.Value)))
										  : ang::Value(now.Value).WithType(param.Type);
				return true;
			case gui::NodeWidgetKind::Toggle:
				if (now.Checked == before.Checked) {
					return false;
				}
				out = ang::Value(now.Checked);
				return true;
			case gui::NodeWidgetKind::Text:
			case gui::NodeWidgetKind::Dropdown:
				if (now.Text == before.Text) {
					return false;
				}
				out = param.Type == "name" ? ang::Value(core::Name(now.Text)) : ang::Value(now.Text);
				return true;
			case gui::NodeWidgetKind::Color:
				if (now.Color == before.Color) {
					return false;
				}
				out = ang::Value(now.Color);
				return true;
			case gui::NodeWidgetKind::Step:
			case gui::NodeWidgetKind::Image:
				return false;
			}
			return false;
		}

		// A value as the short text a wire's tag shows.
		std::string ShortValue(const ang::Value &value) {
			constexpr size_t MOST = 24;
			char text[96];
			const auto number = [&](double number) {
				std::snprintf(text, sizeof(text), "%.4g", number);
				return std::string(text);
			};
			return std::visit(
				[&](const auto &held) -> std::string {
					using Held = std::decay_t<decltype(held)>;
					if constexpr (std::is_same_v<Held, std::monostate>) {
						return {};
					} else if constexpr (std::is_same_v<Held, bool>) {
						return held ? "true" : "false";
					} else if constexpr (std::is_same_v<Held, int64_t> || std::is_same_v<Held, double>) {
						return number(static_cast<double>(held));
					} else if constexpr (std::is_same_v<Held, std::string>) {
						return held.size() > MOST ? held.substr(0, MOST - 3) + "..." : held;
					} else if constexpr (std::is_same_v<Held, core::Name>) {
						return std::string(held.Text());
					} else if constexpr (std::is_same_v<Held, core::Vector2>) {
						return "(" + number(held.X) + ", " + number(held.Y) + ")";
					} else if constexpr (std::is_same_v<Held, core::Vector3>) {
						return "(" + number(held.X) + ", " + number(held.Y) + ", " + number(held.Z) + ")";
					} else if constexpr (std::is_same_v<Held, core::Color3>) {
						std::snprintf(
							text,
							sizeof(text),
							"#%02X%02X%02X",
							static_cast<int>(std::lround(std::clamp(held.R, 0.0f, 1.0f) * 255.0f)),
							static_cast<int>(std::lround(std::clamp(held.G, 0.0f, 1.0f) * 255.0f)),
							static_cast<int>(std::lround(std::clamp(held.B, 0.0f, 1.0f) * 255.0f))
						);
						return text;
					} else {
						return std::string(value.TypeName());
					}
				},
				value.Raw()
			);
		}

		// Takes the canvas edits made since the last render into the graph:
		// moved nodes, nodes a player removed or copied, wires a player made
		// and wires a player removed.
		void Pull(ViewObject &view, ecs::Store &store) {
			if (view.Source->ReadOnly || view.Canvas == ecs::NULL_ENTITY || !store.Alive(view.Canvas)) {
				return;
			}
			ang::Graph &document = view.Source->Document;
			std::unordered_set<std::string> onCanvasNodes;
			store.EachChild(view.Canvas, [&](ecs::Entity child) {
				const gui::NodeCanvasNode *node = store.Get<gui::NodeCanvasNode>(child);
				const gui::Element *element = store.Get<gui::Element>(child);
				if (node == nullptr || element == nullptr || !node->Id.IsValid()) {
					return;
				}
				const std::string id(node->Id.Text());
				onCanvasNodes.insert(id);
				const core::Vector2 now{element->Position.X.Offset, element->Position.Y.Offset};
				if (document.FindNode(id) == nullptr) {
					// A node the canvas made: its type is the def it was drawn from.
					if (!view.RenderedPositions.contains(id) && node->Type.IsValid() &&
						view.Source->Types->Types.FindNode(node->Type.Text()) != nullptr) {
						document.Apply(
							ang::edit::AddNode{
								{.Id = id,
								 .Def = std::string(node->Type.Text()),
								 .Params = CopiedParams(store, child, document, id),
								 .Position = now}
							}
						);
					}
					return;
				}
				const auto rendered = view.RenderedPositions.find(id);
				if (rendered != view.RenderedPositions.end() &&
					(rendered->second.X != now.X || rendered->second.Y != now.Y)) {
					document.Apply(ang::edit::MoveNode{id, now});
				}
				// Enabled and bypass are canvas policy the graph runs by. A bypass
				// whose ports no longer form a valid input to output route is
				// refused, because the run would forward nothing.
				// Only a value that moved since the render is a canvas edit.
				const auto policy = view.RenderedPolicy.find(id);
				if (policy == view.RenderedPolicy.end()) {
					return;
				}
				const ang::NodeInstance *held = document.FindNode(id);
				if (held != nullptr && policy->second.first != node->Enabled &&
					held->Disabled == node->Enabled) {
					document.Apply(ang::edit::SetDisabled{id, !node->Enabled});
				}
				const bool bypass = node->BypassMode == gui::NodeBypassMode::Bypass;
				if (held != nullptr && policy->second.second != bypass && held->Bypassed != bypass &&
					(!bypass ||
					 gui::ValidateNodeCanvasBypass(store, child) == gui::NodeBypassResult::Valid)) {
					document.Apply(ang::edit::SetBypass{id, bypass});
				}
				// A param a person set on one of the node's widgets.
				const auto definition =
					held != nullptr ? view.Source->Types->Types.FindNode(held->Def) : nullptr;
				store.EachChild(child, [&](ecs::Entity part) {
					const gui::NodeCanvasWidget *widget = store.Get<gui::NodeCanvasWidget>(part);
					if (widget == nullptr || widget->Editing || definition == nullptr) {
						return;
					}
					const std::string param(widget->Key.Text());
					const ang::ParamDef *declared = definition->FindParam(param);
					const auto before = view.RenderedParams.find(id + "\n" + param);
					ang::Value value;
					if (declared != nullptr && before != view.RenderedParams.end() &&
						ChangedParam(before->second, *widget, *declared, value)) {
						document.Apply(ang::edit::SetParam{id, param, std::move(value)});
					}
				});
			});
			for (const auto &[id, position] : view.RenderedPositions) {
				if (!onCanvasNodes.contains(id) && document.FindNode(id) != nullptr) {
					document.Apply(ang::edit::RemoveNode{id});
				}
			}
			std::vector<ang::Link> onCanvas;
			store.EachChild(view.Canvas, [&](ecs::Entity child) {
				if (const gui::NodeCanvasLink *link = store.Get<gui::NodeCanvasLink>(child)) {
					onCanvas.push_back(
						{std::string(link->FromNode.Text()),
						 std::string(link->FromPort.Text()),
						 std::string(link->ToNode.Text()),
						 std::string(link->ToPort.Text())}
					);
				}
			});
			for (const ang::Link &wire : view.RenderedLinks) {
				if (std::find(onCanvas.begin(), onCanvas.end(), wire) == onCanvas.end()) {
					document.Apply(ang::edit::RemoveLink{wire});
				}
			}
			for (const ang::Link &wire : onCanvas) {
				const auto links = document.Links();
				const bool known = std::find(links.begin(), links.end(), wire) != links.end();
				if (!known && ang::CheckNewLink(document, view.Source->Types->Types, wire).Ok) {
					document.Apply(ang::edit::AddLink{wire});
				}
			}
		}

		// A run note as one short line under a node: the first line, without
		// the `chunk:line:` a script error starts with.
		std::string ShortNote(std::string_view note) {
			note = note.substr(0, note.find('\n'));
			for (size_t colon = note.find(':'); colon != std::string_view::npos;
				 colon = note.find(':', colon + 1)) {
				size_t digits = colon + 1;
				while (digits < note.size() && note[digits] >= '0' && note[digits] <= '9') {
					digits++;
				}
				if (digits > colon + 1 && digits + 1 < note.size() && note[digits] == ':' &&
					note[digits + 1] == ' ') {
					return std::string(note.substr(digits + 2));
				}
			}
			return std::string(note);
		}

		// The canvas state for an ang run outcome.
		gui::NodeState StateOf(ang::NodeStatus status) {
			switch (status) {
			case ang::NodeStatus::Idle:
				return gui::NodeState::Idle;
			case ang::NodeStatus::Ran:
			case ang::NodeStatus::Cached:
				return gui::NodeState::Succeeded;
			case ang::NodeStatus::Waiting:
				return gui::NodeState::Running;
			case ang::NodeStatus::Skipped:
			case ang::NodeStatus::Cancelled:
				return gui::NodeState::Warning;
			case ang::NodeStatus::Failed:
			case ang::NodeStatus::Budget:
				return gui::NodeState::Failed;
			case ang::NodeStatus::Bypassed:
				return gui::NodeState::Bypassed;
			}
			return gui::NodeState::Idle;
		}

		// Writes the graph onto a NodeCanvas as its nodes, ports and links,
		// coloured by the view's theme; stale children are removed. A node
		// carries its def as its `NodeType`, a header with its title, a label
		// per port, and its last run as its state and status line.
		//
		// `timings` is off where nobody looks at this world: a duration is this
		// machine's, and in a server's world it would be replicated and recorded.
		void Push(ViewObject &view, ecs::Store &store, bool timings) {
			const angview::Theme &theme = view.Interaction->CurrentTheme();
			const angview::Layout &layout = view.Interaction->Geometry();
			const ang::Graph &document = view.Source->Document;
			if (gui::NodeCanvas *canvas = store.GetMutable<gui::NodeCanvas>(view.Canvas)) {
				canvas->GridVisible = theme.ShowGrid;
				canvas->GridSize = theme.GridSpacing;
			}
			Fill(store, view.Canvas, theme.Background, theme.Background, 0);
			std::unordered_set<std::string> nodes;
			view.RenderedPositions.clear();
			view.RenderedPolicy.clear();
			for (const angview::NodeLayout &node : layout.Nodes()) {
				nodes.insert(node.Id);
				const ang::NodeInstance *instance = document.FindNode(node.Id);
				const ecs::Entity entity = ChildNamed(store, view.Canvas, node.Id, "NodeCanvasNode");
				const core::Vector2 size = node.Bounds.Max - node.Bounds.Min;
				Box(store, entity, node.Bounds.Min, size);
				view.RenderedPositions[node.Id] = node.Bounds.Min;
				Fill(
					store, entity, theme.NodeBody, theme.NodeBorder, static_cast<int32_t>(theme.BorderWidth)
				);
				gui::NodeCanvasNode state = store.Get<gui::NodeCanvasNode>(entity) != nullptr
												? *store.Get<gui::NodeCanvasNode>(entity)
												: gui::NodeCanvasNode{};
				state.Id = core::Name(node.Id);
				state.Title = node.Title;
				if (instance != nullptr) {
					state.Type = core::Name(instance->Def);
					state.Enabled = !instance->Disabled;
					state.BypassMode =
						instance->Bypassed ? gui::NodeBypassMode::Bypass : gui::NodeBypassMode::None;
					const auto definition = view.Source->Types->Types.FindNode(instance->Def);
					const bool routed = definition != nullptr && !definition->Bypass.empty();
					state.BypassInput = routed ? core::Name(definition->Bypass.front().Input) : core::Name{};
					view.RenderedPolicy[node.Id] = {
						state.Enabled, state.BypassMode == gui::NodeBypassMode::Bypass
					};
					state.BypassOutput =
						routed ? core::Name(definition->Bypass.front().Output) : core::Name{};
				}
				// The node lays itself out in rows: header, ports, a widget per
				// param, progress and footer. Its height comes from those.
				state.MinimumSize = core::Vector2{80.0f, 48.0f};
				state.Resizable = false;
				state.InputLayout = gui::InputPortLayout::Rows;
				store.Set(entity, state);
				const NodeLook *look = nullptr;
				if (instance != nullptr) {
					const auto found = view.Source->Types->Looks.find(instance->Def);
					look = found != view.Source->Types->Looks.end() ? &found->second : nullptr;
				}
				if (gui::Element *element = store.GetMutable<gui::Element>(entity)) {
					element->Size.X.Offset =
						look != nullptr && look->Width > 0.0f ? look->Width : theme.CanvasNodeWidth;
				}
				gui::NodeCanvasNodeStyle style = store.Get<gui::NodeCanvasNodeStyle>(entity) != nullptr
													 ? *store.Get<gui::NodeCanvasNodeStyle>(entity)
													 : gui::NodeCanvasNodeStyle{};
				style.Accent = look != nullptr && look->Accent
								   ? *look->Accent
								   : core::Color3{theme.Accent.R, theme.Accent.G, theme.Accent.B};
				style.TitleColor = core::Color3{theme.Text.R, theme.Text.G, theme.Text.B};
				style.CornerRadius = theme.CanvasCornerRadius;
				style.ShowHeader = theme.ShowHeaders;
				style.Collapsed = instance != nullptr && instance->Collapsed;
				if (look != nullptr && !look->Icon.empty()) {
					style.Icon = look->Icon;
				}
				if (look != nullptr && !look->Subtitle.empty()) {
					style.Subtitle = look->Subtitle;
				}
				if (look != nullptr && !look->Footer.empty()) {
					style.Footer = look->Footer;
				}
				store.Set(entity, style);
				if (instance != nullptr) {
					const std::string params = ParamsText(*instance);
					ecs::AttributeValue held;
					const bool has = ecs::GetAttribute(store, entity, PARAMS_ATTRIBUTE, held);
					const bool same = params.empty() ? !has
													 : has && held.Type == ecs::PropertyType::String &&
														   held.String == params;
					if (!same) {
						ecs::AttributeValue value;
						if (!params.empty()) {
							value.Type = ecs::PropertyType::String;
							value.String = params;
						}
						ecs::SetAttribute(store, entity, PARAMS_ATTRIBUTE, value);
					}
				}

				// The run, when there is one, as the node's state and status line.
				// A node with no feedback keeps whatever a script set.
				if (const angview::NodeStatusView *status = view.Interaction->StatusOf(node.Id)) {
					gui::NodeCanvasNodeStatus shown = store.Get<gui::NodeCanvasNodeStatus>(entity) != nullptr
														  ? *store.Get<gui::NodeCanvasNodeStatus>(entity)
														  : gui::NodeCanvasNodeStatus{};
					shown.State = StateOf(status->Status);
					// A note is the footer; the timing or a cache hit is the
					// header badge, as a node editor shows them.
					shown.Text = status->Note.empty() ? std::string{} : ShortNote(status->Note);
					store.Set(entity, shown);
					gui::NodeCanvasNodeStyle badged = *store.Get<gui::NodeCanvasNodeStyle>(entity);
					if (status->Status == ang::NodeStatus::Cached) {
						badged.Badge = "cached";
					} else if (timings && theme.ShowTimings && status->Status != ang::NodeStatus::Idle) {
						char timing[32];
						std::snprintf(timing, sizeof(timing), "%.2f ms", status->Milliseconds);
						badged.Badge = timing;
					} else {
						badged.Badge.clear();
					}
					store.Set(entity, badged);
				}

				std::unordered_set<std::string> generated;
				for (const auto *list : {&node.Inputs, &node.Outputs}) {
					for (const angview::PortLayout &port : *list) {
						const bool input = port.Dir == ang::Direction::Input;
						const std::string name = (input ? "in:" : "out:") + port.Name;
						generated.insert(name);
						const ecs::Entity portEntity = ChildNamed(store, entity, name, "NodeCanvasPort");
						const float radius = theme.PortRadius;
						const core::Vector2 centre = port.Centre - node.Bounds.Min;
						Box(store,
							portEntity,
							centre - core::Vector2{radius, radius},
							{radius * 2.0f, radius * 2.0f});
						const ang::DataType *type = view.Source->Types->Types.FindType(port.Type);
						const auto restyled = view.Source->Types->Wires.find(port.Type);
						const angview::Rgba colour = restyled != view.Source->Types->Wires.end()
														 ? angview::FromColor3(restyled->second)
													 : type != nullptr && port.Type != ang::ANY_TYPE
														 ? angview::FromColor3(type->Wire)
														 : theme.WireFallback;
						Fill(store, portEntity, colour, colour, 0);
						if (gui::Element *element = store.GetMutable<gui::Element>(portEntity)) {
							element->Active = true;
						}
						gui::NodeCanvasPort described = store.Get<gui::NodeCanvasPort>(portEntity) != nullptr
															? *store.Get<gui::NodeCanvasPort>(portEntity)
															: gui::NodeCanvasPort{};
						described.Id = core::Name(port.Name);
						described.ValueType = core::Name(port.Type);
						described.Direction =
							input ? gui::NodePortDirection::Input : gui::NodePortDirection::Output;
						store.Set(portEntity, described);
						gui::NodeCanvasPortStyle portStyle;
						portStyle.Label = port.Name;
						portStyle.Shape = PortShapeOf(*view.Source->Types, theme, port.Type);
						store.Set(portEntity, portStyle);
					}
				}

				// A widget per param the canvas can edit, in declaration order.
				if (instance != nullptr) {
					if (const auto definition = view.Source->Types->Types.FindNode(instance->Def)) {
						for (const ang::ParamDef &param : definition->Params) {
							gui::NodeCanvasWidget shown;
							const auto held = instance->Params.find(param.Name);
							if (!ParamWidget(
									param,
									held != instance->Params.end() ? held->second : param.Default,
									shown
								)) {
								continue;
							}
							const std::string name = "param:" + param.Name;
							generated.insert(name);
							const ecs::Entity widget = ChildNamed(store, entity, name, "NodeCanvasWidget");
							const gui::NodeCanvasWidget *current = store.Get<gui::NodeCanvasWidget>(widget);
							// An edit in progress keeps its field until it commits.
							if (current != nullptr && current->Editing) {
								continue;
							}
							store.Set(widget, shown);
							view.RenderedParams[node.Id + "\n" + param.Name] = shown;
						}
					}
				}

				// What earlier renders made and the graph no longer has goes,
				// with the header and labels views drew before nodes drew their own.
				std::vector<ecs::Entity> stale;
				store.EachChild(entity, [&](ecs::Entity child) {
					const auto *name = store.Get<ecs::InstanceName>(child);
					const std::string_view text = name != nullptr ? name->Value.Text() : std::string_view{};
					const bool made = store.Get<gui::NodeCanvasPort>(child) != nullptr ||
									  store.Get<gui::NodeCanvasWidget>(child) != nullptr;
					const bool legacy = text == "Header" || text == "Title" || text.starts_with("label:");
					if (legacy || (made && !generated.contains(std::string(text)))) {
						stale.push_back(child);
					}
				});
				for (const ecs::Entity child : stale) {
					store.DestroyInstance(child);
				}
			}

			// Nodes the graph no longer has go; wires are matched by value, so
			// one that is still in the graph keeps its instance.
			std::vector<ang::Link> wanted(document.Links().begin(), document.Links().end());
			std::vector<ecs::Entity> stale;
			std::vector<std::pair<ecs::Entity, size_t>> kept;
			store.EachChild(view.Canvas, [&](ecs::Entity child) {
				const gui::NodeCanvasNode *node = store.Get<gui::NodeCanvasNode>(child);
				if (node != nullptr && !nodes.contains(std::string(node->Id.Text()))) {
					stale.push_back(child);
					return;
				}
				const gui::NodeCanvasLink *link = store.Get<gui::NodeCanvasLink>(child);
				if (link == nullptr) {
					return;
				}
				const ang::Link value{
					std::string(link->FromNode.Text()),
					std::string(link->FromPort.Text()),
					std::string(link->ToNode.Text()),
					std::string(link->ToPort.Text())
				};
				const auto match = std::find(wanted.begin(), wanted.end(), value);
				if (match == wanted.end()) {
					stale.push_back(child);
				} else {
					kept.emplace_back(child, static_cast<size_t>(match - wanted.begin()));
					match->FromNode.clear();
				}
			});
			for (const ecs::Entity child : stale) {
				store.DestroyInstance(child);
			}
			const auto style = [&](ecs::Entity entity, const ang::Link &wire) {
				gui::NodeCanvasLink state = store.Get<gui::NodeCanvasLink>(entity) != nullptr
												? *store.Get<gui::NodeCanvasLink>(entity)
												: gui::NodeCanvasLink{};
				state.FromNode = core::Name(wire.FromNode);
				state.FromPort = core::Name(wire.FromPort);
				state.ToNode = core::Name(wire.ToNode);
				state.ToPort = core::Name(wire.ToPort);
				const ang::TypeId type = ang::PortType(
					document, view.Source->Types->Types, wire.FromNode, wire.FromPort, ang::Direction::Output
				);
				const ang::DataType *data = view.Source->Types->Types.FindType(type);
				const auto restyled = view.Source->Types->Wires.find(type);
				state.LineColor =
					restyled != view.Source->Types->Wires.end() ? restyled->second
					: data != nullptr && type != ang::ANY_TYPE
						? data->Wire
						: core::Color3{theme.WireFallback.R, theme.WireFallback.G, theme.WireFallback.B};
				state.LineThickness = theme.WireWidth;
				store.Set(entity, state);
				// The route the theme draws, and the value the last run sent
				// down the wire as its tag.
				gui::NodeCanvasLinkStyle look = store.Get<gui::NodeCanvasLinkStyle>(entity) != nullptr
													? *store.Get<gui::NodeCanvasLinkStyle>(entity)
													: gui::NodeCanvasLinkStyle{};
				look.Route = theme.Wires == angview::WireStyle::Straight	 ? gui::NodeLinkRoute::Straight
							 : theme.Wires == angview::WireStyle::Orthogonal ? gui::NodeLinkRoute::Orthogonal
																			 : gui::NodeLinkRoute::Bezier;
				if (const std::shared_ptr<RunnerObject> runner = view.Run.lock()) {
					const ang::Value *sent = runner->Run->Output(wire.FromNode, wire.FromPort);
					look.ValueText = sent != nullptr ? ShortValue(*sent) : std::string{};
				}
				store.Set(entity, look);
			};
			const auto links = document.Links();
			for (const auto &[entity, index] : kept) {
				style(entity, links[index]);
			}
			for (size_t index = 0; index < wanted.size(); index++) {
				if (!wanted[index].FromNode.empty()) {
					style(MakeChild(store, view.Canvas, "NodeCanvasLink", "Link"), links[index]);
				}
			}
			view.RenderedLinks.assign(links.begin(), links.end());
		}

		void RenderView(ScriptCall &call) {
			auto view = Find<ViewObject>(call, 0, "view");
			ecs::Entity canvas = call.AsInstance(1);
			ecs::Store &store = call.World();
			if (store.Get<gui::NodeCanvas>(canvas) == nullptr) {
				call.Raise("NodeGraph: a view is parented to a NodeCanvas");
			}
			const bool client = (call.Role().Client && !call.Role().Server) || store.AdoptOnly();
			if (client) {
				// A client draws on its own copy of a PlayerGui canvas. A script
				// that found the template before the copy was made holds the
				// template; it draws on the copy once there is one, and until then
				// the next refresh tries again.
				if (const ecs::Entity copy = gui::FindPlayerGuiCopy(store, canvas);
					copy != ecs::NULL_ENTITY) {
					canvas = copy;
				} else if (!ecs::IsClientLocalInstance(store, canvas)) {
					for (ecs::Entity cursor = store.ParentOf(canvas); cursor != ecs::NULL_ENTITY;
						 cursor = store.ParentOf(cursor)) {
						if (store.InstanceNameOf(cursor) == core::Name("PlayerGui")) {
							call.ReturnNil();
							return;
						}
					}
				}
			}
			const bool local = ecs::IsClientLocalInstance(store, canvas);
			if (client != local) {
				call.Raise(
					client ? "NodeGraph: client scripts may only draw on their own local canvas"
						   : "NodeGraph: server scripts cannot draw on a client-local canvas"
				);
			}
			if (view->Canvas != canvas) {
				view->RenderedPositions.clear();
				view->RenderedLinks.clear();
				view->RenderedPolicy.clear();
				view->Canvas = canvas;
			} else {
				Pull(*view, store);
			}
			view->Interaction->GraphChanged();
			Push(*view, store, call.Role().Client || call.Role().Studio);
			// The canvas actually drawn on, which the library listens to for
			// insert requests: a client's copy rather than the template it named.
			call.ReturnInstance(canvas);
		}

		// The port a canvas port instance names in graph terms, for an insert
		// that should take a dropped wire.
		struct PulledPort {
			std::string Node;
			std::string Port;
			ang::Direction Dir = ang::Direction::Output;
			ang::TypeId Type;
		};

		std::optional<PulledPort> PulledFrom(ScriptCall &call, const GraphObject &graph, size_t argument) {
			if (call.IsNil(argument)) {
				return std::nullopt;
			}
			const ecs::Store &store = call.World();
			const ecs::Entity entity = call.AsInstance(argument);
			const gui::NodeCanvasPort *port = store.Get<gui::NodeCanvasPort>(entity);
			const gui::NodeCanvasNode *node = store.Get<gui::NodeCanvasNode>(store.ParentOf(entity));
			if (port == nullptr || node == nullptr || !node->Id.IsValid() || !port->Id.IsValid()) {
				return std::nullopt;
			}
			PulledPort pulled{
				std::string(node->Id.Text()),
				std::string(port->Id.Text()),
				port->Direction == gui::NodePortDirection::Input ? ang::Direction::Input
																 : ang::Direction::Output,
				{},
			};
			pulled.Type =
				ang::PortType(graph.Document, graph.Types->Types, pulled.Node, pulled.Port, pulled.Dir);
			return pulled;
		}

		// `Service:InsertMatches(view, filter, port)`: the node types an insert
		// menu offers, as `{ Id, Label }` rows. Filtered by name, and by whether
		// a port of the type could take the wire from `port` when one is given.
		void InsertMatches(ScriptCall &call) {
			auto view = Find<ViewObject>(call, 0, "view");
			const ang::Registry &types = view->Source->Types->Types;
			const std::string filter = [&] {
				std::string text = call.IsNil(1) ? std::string{} : call.AsBoundedString(1, 128);
				std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) {
					return static_cast<char>(std::tolower(c));
				});
				return text;
			}();
			const std::optional<PulledPort> pulled = PulledFrom(call, *view->Source, 2);
			const auto lower = [](std::string text) {
				std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) {
					return static_cast<char>(std::tolower(c));
				});
				return text;
			};
			ScriptValue rows(ValueTag::Array);
			for (const auto &def : types.Nodes()) {
				const bool named = filter.empty() || lower(def->Id).find(filter) != std::string::npos ||
								   lower(def->Label).find(filter) != std::string::npos ||
								   lower(def->Category).find(filter) != std::string::npos;
				if (!named) {
					continue;
				}
				if (pulled) {
					const bool fromOutput = pulled->Dir == ang::Direction::Output;
					const auto &ports = fromOutput ? def->Inputs : def->Outputs;
					const bool fits = std::any_of(ports.begin(), ports.end(), [&](const ang::PortDef &port) {
						if (!port.Generic.empty()) {
							return port.Constraints.empty() ||
								   std::find(
									   port.Constraints.begin(), port.Constraints.end(), pulled->Type
								   ) != port.Constraints.end();
						}
						return fromOutput ? types.CheckLink(pulled->Type, port.Type).Ok
										  : types.CheckLink(port.Type, pulled->Type).Ok;
					});
					if (!fits) {
						continue;
					}
				}
				rows.Items.push_back(
					MapOf({{"Id", Text(def->Id)}, {"Label", Text(def->Label.empty() ? def->Id : def->Label)}})
				);
			}
			call.ReturnValue(rows);
		}

		// `Service:LinkInserted(view, node, port)`: wires the dropped wire's
		// `port` to the first port of the new `node` that takes it. True when linked.
		void LinkInserted(ScriptCall &call) {
			auto view = Find<ViewObject>(call, 0, "view");
			GraphObject &graph = *view->Source;
			const std::string node = call.AsBoundedString(1, 128);
			const std::optional<PulledPort> pulled = PulledFrom(call, graph, 2);
			const ang::NodeInstance *instance = graph.Document.FindNode(node);
			if (!pulled || instance == nullptr || graph.ReadOnly) {
				call.ReturnBoolean(false);
				return;
			}
			const bool fromOutput = pulled->Dir == ang::Direction::Output;
			for (const ang::PortDef &port : angview::PortsOf(
					 graph.Document,
					 graph.Types->Types,
					 *instance,
					 fromOutput ? ang::Direction::Input : ang::Direction::Output
				 )) {
				const ang::Link candidate = fromOutput
												? ang::Link{pulled->Node, pulled->Port, node, port.Name}
												: ang::Link{node, port.Name, pulled->Node, pulled->Port};
				if (ang::CheckNewLink(graph.Document, graph.Types->Types, candidate).Ok) {
					Edit(call, graph, ang::edit::AddLink{candidate});
					call.ReturnBoolean(true);
					return;
				}
			}
			call.ReturnBoolean(false);
		}

		// `Service:SpliceInserted(view, node, link)`: puts `node` into the wire
		// a canvas link instance names, from the wire's source into the node's
		// first input that takes it and from its first output that fits into
		// the wire's destination. The wire goes; if neither half can be made it
		// stays. Returns whether anything changed.
		void SpliceInserted(ScriptCall &call) {
			auto view = Find<ViewObject>(call, 0, "view");
			GraphObject &graph = *view->Source;
			const std::string node = call.AsBoundedString(1, 128);
			const gui::NodeCanvasLink *wire = call.World().Get<gui::NodeCanvasLink>(call.AsInstance(2));
			const ang::NodeInstance *instance = graph.Document.FindNode(node);
			if (wire == nullptr || instance == nullptr || graph.ReadOnly) {
				call.ReturnBoolean(false);
				return;
			}
			const ang::Link old{
				std::string(wire->FromNode.Text()),
				std::string(wire->FromPort.Text()),
				std::string(wire->ToNode.Text()),
				std::string(wire->ToPort.Text())
			};
			const auto links = graph.Document.Links();
			if (std::find(links.begin(), links.end(), old) == links.end()) {
				call.ReturnBoolean(false);
				return;
			}
			graph.Document.Apply(ang::edit::RemoveLink{old});
			const auto first = [&](ang::Direction direction, auto make) -> std::optional<ang::Link> {
				for (const ang::PortDef &port : angview::PortsOf(
						 graph.Document, graph.Types->Types, *graph.Document.FindNode(node), direction
					 )) {
					const ang::Link candidate = make(port.Name);
					if (ang::CheckNewLink(graph.Document, graph.Types->Types, candidate).Ok) {
						return candidate;
					}
				}
				return std::nullopt;
			};
			const auto in = first(ang::Direction::Input, [&](const std::string &port) {
				return ang::Link{old.FromNode, old.FromPort, node, port};
			});
			if (in) {
				graph.Document.Apply(ang::edit::AddLink{*in});
			}
			const auto out = first(ang::Direction::Output, [&](const std::string &port) {
				return ang::Link{node, port, old.ToNode, old.ToPort};
			});
			if (out) {
				graph.Document.Apply(ang::edit::AddLink{*out});
			}
			if (!in && !out) {
				graph.Document.Apply(ang::edit::AddLink{old});
			}
			call.ReturnBoolean(in || out);
		}

		void SyncView(ScriptCall &call) {
			auto view = Find<ViewObject>(call, 0, "view");
			Pull(*view, call.World());
		}

		// Forgets what the view last rendered, so the next render takes the graph
		// over the canvas instead of reading the canvas as edits.
		void ResetView(ScriptCall &call) {
			Find<ViewObject>(call, 0, "view")->Canvas = ecs::NULL_ENTITY;
		}

		void Destroy(ScriptCall &call) {
			StateOf(call).Objects.erase(static_cast<uint32_t>(call.AsNumber(0)));
		}

		// `Service:IconNames()`: the built-in icons a canvas node's Icon may name.
		void IconNames(ScriptCall &call) {
			ScriptValue names(ValueTag::Array);
			for (const std::string_view name : gui::NodeCanvasIconNames()) {
				names.Items.push_back(Text(name));
			}
			call.ReturnValue(names);
		}

		void Count(ScriptCall &call) {
			call.ReturnNumber(static_cast<double>(StateOf(call).Objects.size()));
		}

		constexpr std::array<ServiceMethod, 59> METHODS{{
			{"CreateRegistry", CreateRegistry},
			{"DefineType", DefineType},
			{"DefineNode", DefineNode},
			{"CreateGraph", CreateGraph},
			{"AddNode", AddNode},
			{"RemoveNode", RemoveNode},
			{"Link", Link},
			{"Unlink", Unlink},
			{"SetParam", SetParam},
			{"MoveNode", MoveNode},
			{"SetBypass", SetBypass},
			{"SetCollapsed", SetCollapsed},
			{"SetDisabled", SetDisabled},
			{"Save", Save},
			{"Load", Load},
			{"OpenImageGraph", OpenImageGraph},
			{"WriteImageGraph", WriteImageGraph},
			{"NewImageGraph", NewImageGraph},
			{"ImageOutputs", ImageOutputs},
			{"SetImageOutput", SetImageOutput},
			{"RemoveImageOutput", RemoveImageOutput},
			{"ImageParameters", ImageParameters},
			{"SetImageParameter", SetImageParameter},
			{"RemoveImageParameter", RemoveImageParameter},
			{"ImageBindings", ImageBindings},
			{"BindImage", BindImage},
			{"UnbindImage", UnbindImage},
			{"SetImagePrecision", SetImagePrecision},
			{"ImagePrecision", ImagePrecision},
			{"ImageKinds", ImageKinds},
			{"BeginImageRun", BeginImageRun},
			{"StepImageRun", StepImageRun},
			{"ImageRunProgress", ImageRunProgress},
			{"ReadImageRun", ReadImageRun},
			{"OpenProcedural", OpenProcedural},
			{"HostGraphNames", HostGraphNames},
			{"OpenHostGraph", OpenHostGraph},
			{"GetNodes", GetNodes},
			{"GetLinks", GetLinks},
			{"Validate", Validate},
			{"CreateRunner", CreateRunner},
			{"SetHook", SetHook},
			{"Run", Run},
			{"Output", Output},
			{"CreateView", CreateView},
			{"SetViewTheme", SetViewTheme},
			{"SetViewRun", SetViewRun},
			{"GetDrawCommands", GetDrawCommands},
			{"RenderView", RenderView},
			{"InsertMatches", InsertMatches},
			{"LinkInserted", LinkInserted},
			{"IconNames", IconNames},
			{"SpliceInserted", SpliceInserted},
			{"SyncView", SyncView},
			{"ResetView", ResetView},
			{"Destroy", Destroy},
			{"ObjectCount", Count},
			{"ThemeNames",
			 [](ScriptCall &call) {
				 ScriptValue names(ValueTag::Array);
				 for (const std::string &name : angview::Theme::PresetNames()) {
					 names.Items.push_back(Text(name));
				 }
				 call.ReturnValue(names);
			 }},
			{"Domains", [](ScriptCall &call) {
				 ScriptValue names(ValueTag::Array);
				 for (const ang::Domain domain : {ang::Domain::Tick, ang::Domain::Frame, ang::Domain::Tool}) {
					 names.Items.push_back(Text(ang::DomainName(domain)));
				 }
				 call.ReturnValue(names);
			 }},
		}};
	}

	const ServiceSurface &NodeGraphServiceSurface() {
		static const ServiceSurface SURFACE = [] {
			ServiceSurface surface;
			surface.Name = "NodeGraphService";
			surface.Methods = node_graph_detail::METHODS;
			return surface;
		}();
		return SURFACE;
	}
}
