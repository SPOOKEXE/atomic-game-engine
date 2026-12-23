// Painted surface masks for scripts: `MaskService`.
//
// Every method is a call into `scene/SurfaceMasks.hpp`, which is also what the
// studio's brush calls, so a script paints what a person would. Positions are
// arrays of `Vector3`, and answers that can be thousands long come as buffers of
// 32-bit floats beside the short form.
//
// Painting is the server's: a client's paint would be overwritten by the next
// thing the server sends, so it is refused. Asking works on both sides.
//
// @tier L9 · shared

#include <engine/core/Name.hpp>
#include <engine/ecs/PropertyType.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/SurfaceMasks.hpp>
#include <engine/script/Codec.hpp>
#include <engine/script/ScriptCall.hpp>
#include <engine/script/ServiceSurface.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace engine::script {
	namespace {
		// The most positions one call takes.
		constexpr size_t MAXIMUM_POSITIONS = 65536;
		// The most points one call answers.
		constexpr size_t MAXIMUM_POINTS = 1u << 20;
		// Structure and text an options table may hold.
		constexpr size_t MAXIMUM_OPTIONS_BYTES = 16384;

		[[noreturn]] void RefuseMaskCall(ScriptCall &call, const std::string &message) {
			call.Raise(message.c_str());
			std::abort();
		}

		// Raises on a client, whose paint the server would overwrite.
		void RequirePainter(ScriptCall &call) {
			if (call.World().AdoptOnly() || (call.Role().Client && !call.Role().Server))
				call.Raise("MaskService can only paint on the server");
		}

		core::Name MaskAt(ScriptCall &call, size_t index) {
			const std::string text = call.AsString(index);
			if (text.empty()) call.Raise("a mask needs a name");
			return core::Name(text);
		}

		// An instance argument, or null when it is left out.
		ecs::Entity SurfaceAt(ScriptCall &call, size_t index) {
			if (call.IsNil(index)) return ecs::NULL_ENTITY;
			const ecs::Entity surface = call.AsInstance(index);
			if (!scene::CanWearMasks(call.World(), scene::MaskHolderOf(call.World(), surface)))
				call.Raise("only a part or the terrain can be painted");
			return surface;
		}

		core::Vector3 PositionAt(ScriptCall &call, size_t index) {
			core::Vector3 position;
			if (!call.ReadProperty(index, ecs::PropertyType::Vector3, {}, &position))
				call.Raise("a position must be a Vector3");
			return position;
		}

		std::vector<core::Vector3> PositionsAt(ScriptCall &call, size_t index) {
			if (call.ListLength(index) > MAXIMUM_POSITIONS) call.Raise("at most 65536 positions at once");
			std::vector<core::Vector3> positions;
			call.ReadVectors(index, positions);
			return positions;
		}

		// An options table, read by name. A name nothing asked for is an error,
		// because a misspelt option is silent otherwise.
		class Options {
		  public:
			Options(ScriptCall &call, size_t index) : Call(call) {
				if (call.IsNil(index)) return;
				CodecStatus why = CodecStatus::Ok;
				if (!call.ReadBoundedValue(index, Table, why, MAXIMUM_OPTIONS_BYTES))
					RefuseMaskCall(call, "the options " + call.Refused(why, "cannot be an option"));
				if (Table.Tag != ValueTag::Map && !(Table.Tag == ValueTag::Array && Table.Items.empty()))
					call.Raise("the options must be a table of named values");
			}

			float Number(std::string_view name, float otherwise) {
				const ScriptValue *value = Find(name);
				if (value == nullptr) return otherwise;
				if (value->Tag != ValueTag::Number || !std::isfinite(value->Number)) Wrong(name, "a number");
				return static_cast<float>(value->Number);
			}
			// A whole number that fits what a double holds exactly.
			uint64_t Whole(std::string_view name, uint64_t otherwise) {
				const ScriptValue *value = Find(name);
				if (value == nullptr) return otherwise;
				if (value->Tag != ValueTag::Number || !(value->Number >= 0.0) || value->Number > 0x1p53 ||
					value->Number != std::floor(value->Number))
					Wrong(name, "a whole number from 0");
				return static_cast<uint64_t>(value->Number);
			}
			bool Flag(std::string_view name) {
				const ScriptValue *value = Find(name);
				if (value == nullptr) return false;
				if (value->Tag != ValueTag::True && value->Tag != ValueTag::False) Wrong(name, "a boolean");
				return value->Tag == ValueTag::True;
			}
			std::optional<core::Vector3> Vector(std::string_view name) {
				const ScriptValue *value = Find(name);
				if (value == nullptr) return std::nullopt;
				if (value->Tag != ValueTag::Vector3) Wrong(name, "a Vector3");
				return value->Vector;
			}
			std::optional<core::CFrame> Frame(std::string_view name) {
				const ScriptValue *value = Find(name);
				if (value == nullptr) return std::nullopt;
				if (value->Tag != ValueTag::CFrame) Wrong(name, "a CFrame");
				return value->Frame;
			}
			// Raises for a name no reader above asked for.
			void Finish() {
				for (const auto &[name, value] : Table.Entries)
					if (std::ranges::find(Asked, name) == Asked.end())
						RefuseMaskCall(Call, "there is no option named '" + name + "'");
			}

		  private:
			const ScriptValue *Find(std::string_view name) {
				Asked.emplace_back(name);
				const auto entry =
					std::ranges::find_if(Table.Entries, [&](const auto &held) { return held.first == name; });
				return entry == Table.Entries.end() || entry->second.Tag == ValueTag::Nil ? nullptr
																						  : &entry->second;
			}
			[[noreturn]] void Wrong(std::string_view name, std::string_view kind) {
				RefuseMaskCall(Call, "the option '" + std::string(name) + "' must be " + std::string(kind));
			}

			ScriptCall &Call;
			ScriptValue Table{ValueTag::Map};
			std::vector<std::string> Asked;
		};

		// Presses a brush and answers how many instances changed.
		void Press(ScriptCall &call, scene::MaskBrushMode mode, const std::vector<core::Vector3> &positions) {
			RequirePainter(call);
			const ecs::Entity surface = SurfaceAt(call, 0);
			scene::MaskBrush brush;
			brush.Mode = mode;
			brush.Radius = static_cast<float>(call.AsNumber(2));
			brush.Strength = static_cast<float>(call.AsNumber(3));
			brush.Mask = MaskAt(call, 4);
			Options options(call, 5);
			brush.Hardness = options.Number("Hardness", brush.Hardness);
			brush.AllSides = options.Flag("AllSides");
			const core::Vector3 normal = options.Vector("Normal").value_or(core::Vector3{});
			if (options.Flag("Erase")) brush.Mode = scene::MaskBrushMode::Erase;
			options.Finish();
			if (!(brush.Radius > 0.0f) || !std::isfinite(brush.Radius))
				call.Raise("the radius must be above 0");
			if (!(brush.Strength >= 0.0f) || !(brush.Strength <= 1.0f))
				call.Raise("the strength must be from 0 to 1");

			std::vector<scene::MaskStamp> stamps;
			stamps.reserve(positions.size());
			for (const core::Vector3 &position : positions)
				stamps.push_back({position, normal});
			const std::span<const ecs::Entity> surfaces =
				surface == ecs::NULL_ENTITY ? std::span<const ecs::Entity>{} : std::span(&surface, 1);
			const scene::MaskEdit edit = scene::PaintSurfaces(call.World(), brush, stamps, surfaces);
			if (edit.Refused > 0) call.Raise("a painted instance would hold more than it may");
			call.ReturnNumber(static_cast<double>(edit.Surfaces));
		}

		// `MaskService:Paint(instance?, position, radius, strength, mask, options?)`
		void ServicePaint(ScriptCall &call) {
			Press(call, scene::MaskBrushMode::Paint, {PositionAt(call, 1)});
		}
		// `MaskService:Erase(...)`, shaped as `Paint`.
		void ServiceErase(ScriptCall &call) {
			Press(call, scene::MaskBrushMode::Erase, {PositionAt(call, 1)});
		}
		// `MaskService:PaintStroke(instance?, positions, radius, strength, mask, options?)`
		//
		// One edit however many positions, which is far cheaper than as many
		// calls of `Paint`.
		void ServicePaintStroke(ScriptCall &call) {
			Press(call, scene::MaskBrushMode::Paint, PositionsAt(call, 1));
		}

		// `MaskService:Fill(instance, mask, weight?, normal?)`
		void ServiceFill(ScriptCall &call) {
			RequirePainter(call);
			if (call.IsNil(0)) call.Raise("Fill needs an instance");
			const ecs::Entity surface = SurfaceAt(call, 0);
			const core::Name mask = MaskAt(call, 1);
			const double weight = call.IsNil(2) ? 1.0 : call.AsNumber(2);
			if (!(weight >= 0.0) || !(weight <= 1.0)) call.Raise("the weight must be from 0 to 1");
			const core::Vector3 normal = call.IsNil(3) ? core::Vector3{} : PositionAt(call, 3);
			const scene::MaskEdit edit =
				scene::FillSurface(call.World(), surface, mask, static_cast<float>(weight), normal);
			if (edit.Refused > 0) call.Raise("the painted instance would hold more than it may");
			call.ReturnBoolean(edit.Surfaces > 0);
		}

		// `MaskService:Clear(instance, mask?)`. Every mask when none is named.
		void ServiceClear(ScriptCall &call) {
			RequirePainter(call);
			if (call.IsNil(0)) call.Raise("Clear needs an instance");
			const ecs::Entity surface = SurfaceAt(call, 0);
			call.ReturnBoolean(
				scene::ClearSurface(call.World(), surface, call.IsNil(1) ? core::Name{} : MaskAt(call, 1))
			);
		}

		// `MaskService:Sample(instance, mask, position, normal?)` -> number
		void ServiceSample(ScriptCall &call) {
			const ecs::Entity surface = call.AsInstance(0);
			const core::Name mask = MaskAt(call, 1);
			const core::Vector3 position = PositionAt(call, 2);
			const core::Vector3 normal = call.IsNil(3) ? core::Vector3{} : PositionAt(call, 3);
			call.ReturnNumber(scene::SampleSurfaceMask(call.World(), surface, mask, position, normal));
		}

		// `MaskService:SamplePoints(instance, mask, positions, normal?)` -> buffer
		//
		// One 32-bit float for each position, in order.
		void ServiceSamplePoints(ScriptCall &call) {
			const ecs::Entity surface = call.AsInstance(0);
			const core::Name mask = MaskAt(call, 1);
			const std::vector<core::Vector3> positions = PositionsAt(call, 2);
			const core::Vector3 normal = call.IsNil(3) ? core::Vector3{} : PositionAt(call, 3);
			std::vector<float> weights;
			weights.reserve(positions.size());
			for (const core::Vector3 &position : positions)
				weights.push_back(scene::SampleSurfaceMask(call.World(), surface, mask, position, normal));
			call.ReturnBytes(std::as_bytes(std::span(weights)));
		}

		// `MaskService:GetMasks(instance?)` -> `{ string }`, by text. The world's
		// names without an instance, else the ones painted on it.
		void ServiceGetMasks(ScriptCall &call) {
			std::vector<core::Name> names;
			if (call.IsNil(0)) {
				names = scene::NamedSurfaceMasks(call.World());
			} else {
				const ecs::Entity holder = scene::MaskHolderOf(call.World(), call.AsInstance(0));
				if (const auto *masks = call.World().Get<scene::SurfaceMasks>(holder))
					for (const scene::SurfaceMaskLayer &layer : masks->Layers)
						names.push_back(layer.Mask);
			}
			std::vector<std::string_view> text;
			for (const core::Name &name : names)
				text.push_back(name.Text());
			call.ReturnStrings(text);
		}

		// `MaskService:GetPainted(mask)` -> `{ Instance }`
		void ServiceGetPainted(ScriptCall &call) {
			call.ReturnInstances(scene::PaintedSurfaces(call.World(), MaskAt(call, 0)));
		}

		// `MaskService:GetArea(instance, mask)` -> square metres
		void ServiceGetArea(ScriptCall &call) {
			const ecs::Entity surface = call.AsInstance(0);
			call.ReturnNumber(scene::MeasureSurfaceMask(call.World(), surface, MaskAt(call, 1)).Area);
		}

		std::vector<scene::SurfacePoint> PointsFor(ScriptCall &call) {
			const core::Name mask = MaskAt(call, 0);
			Options options(call, 1);
			scene::ScatterRequest request;
			request.Spacing = options.Number("Spacing", request.Spacing);
			request.Seed = options.Whole("Seed", request.Seed);
			request.MinimumSlopeDegrees = options.Number("MinSlope", request.MinimumSlopeDegrees);
			request.MaximumSlopeDegrees = options.Number("MaxSlope", request.MaximumSlopeDegrees);
			request.MaximumPoints =
				std::min<uint64_t>(options.Whole("MaxPoints", MAXIMUM_POINTS), MAXIMUM_POINTS);
			request.Bounds.Minimum = options.Vector("Min").value_or(request.Bounds.Minimum);
			request.Bounds.Maximum = options.Vector("Max").value_or(request.Bounds.Maximum);
			request.Frame = options.Frame("Frame");
			options.Finish();
			if (!call.IsNil(2)) request.Surface = SurfaceAt(call, 2);
			if (!(request.Spacing >= scene::MINIMUM_SCATTER_SPACING))
				call.Raise("the option 'Spacing' must be at least 0.05");
			std::vector<scene::SurfacePoint> points;
			scene::ScatterMask(call.World(), mask, request, points);
			if (points.empty() && scene::ScatterTooLarge(call.World(), mask, request))
				call.Raise("that is too many points at once; ask for smaller boxes with 'Min' and 'Max'");
			return points;
		}

		ScriptValue NumberOf(double value) {
			ScriptValue number{ValueTag::Number};
			number.Number = value;
			return number;
		}
		ScriptValue VectorOf(const core::Vector3 &value) {
			ScriptValue vector{ValueTag::Vector3};
			vector.Vector = value;
			return vector;
		}

		// A key as sixteen hexadecimal digits: a script number holds only 53 bits.
		ScriptValue KeyOf(uint64_t key) {
			constexpr std::string_view DIGITS = "0123456789abcdef";
			ScriptValue text{ValueTag::String};
			for (int shift = 60; shift >= 0; shift -= 4)
				text.Text += DIGITS[(key >> shift) & 15];
			return text;
		}

		// `MaskService:Scatter(mask, options?, instance?)`
		// -> `{ {Position, Normal, Weight, Key, Instance} }`
		void ServiceScatter(ScriptCall &call) {
			ScriptValue list{ValueTag::Array};
			for (const scene::SurfacePoint &point : PointsFor(call)) {
				ScriptValue entry{ValueTag::Map};
				entry.Entries.emplace_back("Position", VectorOf(point.Position));
				entry.Entries.emplace_back("Normal", VectorOf(point.Normal));
				entry.Entries.emplace_back("Weight", NumberOf(point.Weight));
				entry.Entries.emplace_back("Key", KeyOf(point.Key));
				ScriptValue surface{ValueTag::Instance};
				surface.Instance = point.Surface;
				entry.Entries.emplace_back("Instance", std::move(surface));
				list.Items.push_back(std::move(entry));
			}
			call.ReturnValue(list);
		}

		// `MaskService:ScatterBuffer(mask, options?, instance?)` -> `{Count, Points}`
		//
		// Seven 32-bit floats a point: position, normal, weight.
		void ServiceScatterBuffer(ScriptCall &call) {
			const std::vector<scene::SurfacePoint> points = PointsFor(call);
			std::vector<float> values;
			values.reserve(points.size() * 7);
			for (const scene::SurfacePoint &point : points)
				for (const float value :
					 {point.Position.X,
					  point.Position.Y,
					  point.Position.Z,
					  point.Normal.X,
					  point.Normal.Y,
					  point.Normal.Z,
					  point.Weight})
					values.push_back(value);
			ScriptValue record{ValueTag::Map};
			record.Entries.emplace_back("Count", NumberOf(static_cast<double>(points.size())));
			const ScriptCall::NamedBytes bytes{"Points", std::as_bytes(std::span(values))};
			call.ReturnRecord(record, {&bytes, 1});
		}

		// `MaskService:SetMaskColor(mask, color)`
		void ServiceSetMaskColor(ScriptCall &call) {
			RequirePainter(call);
			const core::Name mask = MaskAt(call, 0);
			core::Color3 colour;
			if (!call.ReadProperty(1, ecs::PropertyType::Color3, {}, &colour))
				call.Raise("a colour must be a Color3");
			call.ReturnBoolean(scene::SetSurfaceMaskColour(call.World(), mask, colour));
		}

		// `MaskService:GetMaskColor(mask)`
		void ServiceGetMaskColor(ScriptCall &call) {
			ScriptValue colour{ValueTag::Color3};
			colour.Colour = scene::SurfaceMaskColour(call.World(), MaskAt(call, 0));
			call.ReturnValue(colour);
		}

		// `MaskService:GetMaskChangedSignal(mask)`. The handler gets the instance,
		// or nil when it was destroyed or left Workspace.
		void ServiceGetMaskChangedSignal(ScriptCall &call) {
			call.ReturnSignal(SignalKind::SurfaceMaskChanged, MaskAt(call, 0));
		}

		constexpr std::array<ServiceMethod, 15> MASK_METHODS{{
			{"Paint", ServicePaint},
			{"Erase", ServiceErase},
			{"PaintStroke", ServicePaintStroke},
			{"Fill", ServiceFill},
			{"Clear", ServiceClear},
			{"Sample", ServiceSample},
			{"SamplePoints", ServiceSamplePoints},
			{"GetMasks", ServiceGetMasks},
			{"GetPainted", ServiceGetPainted},
			{"GetArea", ServiceGetArea},
			{"Scatter", ServiceScatter},
			{"ScatterBuffer", ServiceScatterBuffer},
			{"SetMaskColor", ServiceSetMaskColor},
			{"GetMaskColor", ServiceGetMaskColor},
			{"GetMaskChangedSignal", ServiceGetMaskChangedSignal},
		}};
	}

	const ServiceSurface &MaskServiceSurface() {
		static const ServiceSurface SURFACE = [] {
			ServiceSurface surface;
			surface.Name = "MaskService";
			surface.Methods = MASK_METHODS;
			return surface;
		}();
		return SURFACE;
	}
}
