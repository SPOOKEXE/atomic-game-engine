#include "StrandCoats.hpp"

#include "PartMaterials.hpp"
#include "RecordedWrite.hpp"

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/content/StockShaders.hpp>
#include <engine/scene/editable/EditableImage.hpp>
#include <engine/scene/editable/EditableMesh.hpp>
#include <engine/scene/materials/MaterialRef.hpp>
#include <engine/scene/materials/Materials.hpp>
#include <engine/scene/materials/SurfaceAppearance.hpp>

#include <algorithm>
#include <cmath>
#include <iterator>
#include <numbers>
#include <studio/Commands.hpp>
#include <utility>

namespace studio {
	namespace {
		using engine::core::Name;
		using engine::core::Vector3;
		using engine::ecs::Entity;
		using engine::ecs::NULL_ENTITY;
		using engine::ecs::PropertyType;
		using engine::ecs::Store;
		using engine::game::PropertyValue;
		using engine::scene::MaterialRef;
		using engine::scene::StrandStyle;

		constexpr float PI = std::numbers::pi_v<float>;

		// A number of the shader, set or by default.
		float CoatNumber(const MaterialRef &row, std::string_view name, uint32_t part = 0) {
			const engine::scene::MaterialParameter *const parameter = CoatLayout().Find(name);
			if (parameter == nullptr) return 0.0f;
			const uint32_t at = parameter->Offset + part;
			return (row.ParameterMask >> at & 1u) != 0 ? row.Parameters[at] : parameter->Default[part];
		}

		PropertyValue NameOf(std::string_view text) {
			PropertyValue value;
			value.Type = PropertyType::Name;
			value.Name = Name(text);
			return value;
		}

		StrandCoat CoatFrom(std::string_view style, float size, float height, float droop, float wind) {
			StrandCoat coat;
			(void)engine::scene::ParseStrandStyle(style, coat.Style);
			coat.Size = size;
			coat.Height = height;
			coat.Droop = droop;
			coat.Wind = wind;
			return coat;
		}

		// --- the head -------------------------------------------------------------
		//
		// The same shapes as in builtin_demos/Fur/Fur.luau.

		constexpr float WIDE = 0.86f, HIGH = 1.1f, DEEP = 0.8f;

		struct SkinPoint {
			Vector3 Place, Out;
		};

		// The skin of a rounded block, `turn` radians from the face and `up` from -1 to 1.
		SkinPoint OnHead(float turn, float up) {
			float x = std::sin(turn), z = std::cos(turn);
			const float ring = std::pow(std::max(1.0f - std::pow(std::abs(up), 4.0f), 0.0f), 0.25f) /
							   std::cbrt(std::pow(std::abs(x), 3.0f) + std::pow(std::abs(z), 3.0f));
			x *= ring;
			z *= ring;
			const Vector3 out{
				std::copysign(x * x, x) / WIDE,
				std::copysign(std::pow(std::abs(up), 3.0f), up) / HIGH * 1.33f,
				std::copysign(z * z, z) / DEEP
			};
			return {{x * WIDE, up * HIGH, z * DEEP}, out.Unit()};
		}

		void AddVertex(engine::assets::MeshData &mesh, const SkinPoint &point, float u, float v) {
			const auto &[place, out] = point;
			mesh.Vertices.push_back({{place.X, place.Y, place.Z}, {out.X, out.Y, out.Z}, {u, v}});
		}

		// A sheet of quads whose places `at` answers for u and v from 0 to 1.
		template <class At>
		void
		AddSheet(engine::assets::MeshData &mesh, uint32_t columns, uint32_t rows, bool flip, const At &at) {
			const auto first = static_cast<uint32_t>(mesh.Vertices.size());
			for (uint32_t row = 0; row <= rows; ++row)
				for (uint32_t column = 0; column <= columns; ++column) {
					const float u = float(column) / float(columns), v = float(row) / float(rows);
					AddVertex(mesh, at(u, v), u, v);
				}
			for (uint32_t row = 0; row < rows; ++row)
				for (uint32_t column = 0; column < columns; ++column) {
					const uint32_t a = first + row * (columns + 1) + column, b = a + 1, c = a + columns + 1;
					if (flip)
						mesh.Indices.insert(mesh.Indices.end(), {a, b, c, b, c + 1, c});
					else
						mesh.Indices.insert(mesh.Indices.end(), {a, c, b, b, c, c + 1});
				}
		}

		Vector3 Between(const Vector3 &from, const Vector3 &to, float share) {
			return from + (to - from) * share;
		}

		// One half of the hair, seen from outside or from within: from the parting over the
		// crown and down beside the face to the back.
		void AddHairHalf(engine::assets::MeshData &mesh, float side, float outward) {
			AddSheet(mesh, 22, 18, side * outward < 0.0f, [&](float across, float v) {
				// The roll in front is as wide as the rest, so it gets its share of the strands.
				const float u = std::pow(across, 1.7f);
				// The front edge sweeps from the brow back to the cheek, so the hair frames the face.
				const float sweep = (1.0f - u) * (1.0f - u) * std::pow(std::max(0.0f, 1.0f - v / 0.7f), 1.5f);
				const float turn = (46.0f + 134.0f * u - 30.0f * sweep) * PI / 180.0f;
				const Vector3 beside = OnHead(turn, 0.1f).Place, out{beside.X, 0.0f, beside.Z};
				// In front it starts low on the brow and rolls up over the crown behind.
				const float rise = std::sin(std::min(u / 0.35f, 1.0f) * PI * 0.5f);
				const Vector3 root{0.015f, HIGH * (0.84f + 0.15f * rise), DEEP * (0.9f - 1.27f * u)};
				const Vector3 crown{
					out.X * 0.7f, HIGH * (0.98f + 0.27f * rise), root.Z * 0.8f + out.Z * 0.2f
				};
				const Vector3 temple = out * 1.12f + Vector3{0.0f, HIGH * (0.72f + 0.23f * rise), 0.0f};
				const Vector3 cheek = out * 1.13f + Vector3{0.0f, HIGH * 0.1f, 0.0f};
				const Vector3 ends = out * 1.02f + Vector3{0.0f, HIGH * -1.12f, 0.0f};
				const auto path = [&](float t) {
					if (t >= 0.55f) return Between(cheek, ends, (t - 0.55f) / 0.45f);
					const float s = t / 0.55f;
					const Vector3 a = Between(root, crown, s), b = Between(crown, temple, s),
								  c = Between(temple, cheek, s);
					return Between(Between(a, b, s), Between(b, c, s), s);
				};
				const Vector3 down = path(std::min(v + 0.02f, 1.0f)) - path(std::max(v - 0.02f, 0.0f));
				Vector3 normal = Vector3{std::cos(turn), 0.0f, -std::sin(turn)}.Cross(down).Unit();
				if (normal.Dot(out + Vector3{0.0f, HIGH * (1.0f - v), 0.0f}) < 0.0f) normal = normal * -1.0f;
				Vector3 place = path(v) + normal * (0.01f * outward);
				place.X *= side;
				normal.X *= side;
				return SkinPoint{place, normal * outward};
			});
		}

		void AddMoustacheHalf(engine::assets::MeshData &mesh, float side) {
			constexpr uint32_t RINGS = 10, SIDES = 10;
			const auto middle = [side](float t) {
				const SkinPoint skin =
					OnHead(side * (0.02f + t * 0.62f), -0.2f - 0.12f * std::sin(t * 2.4f) + 0.1f * t * t);
				return skin.Place + skin.Out * 0.02f;
			};
			for (uint32_t ring = 0; ring <= RINGS; ++ring) {
				const float t = float(ring) / RINGS;
				// The sine of a float pi is a little under zero, which has no such power.
				const float thick =
					std::pow(std::max(std::sin(std::min(t * 1.25f + 0.18f, 1.0f) * PI), 0.0f), 0.7f);
				const float wide = 0.03f * thick + 0.006f, high = 0.055f * thick + 0.006f;
				const Vector3 ahead =
					(middle(std::min(t + 0.1f, 1.0f)) - middle(std::max(t - 0.1f, 0.0f))).Unit();
				const Vector3 right = ahead.Cross({0.0f, 1.0f, 0.0f}).Unit(), up = right.Cross(ahead);
				for (uint32_t corner = 0; corner <= SIDES; ++corner) {
					const float turn = float(corner) / SIDES * PI * 2.0f;
					const float x = -std::sin(turn), y = -std::cos(turn);
					AddVertex(
						mesh,
						{middle(t) + right * (x * wide) + up * (y * high),
						 (right * (x * high) + up * (y * wide)).Unit()},
						t,
						float(corner) / SIDES
					);
				}
			}
			for (uint32_t ring = 0; ring < RINGS; ++ring)
				for (uint32_t corner = 0; corner < SIDES; ++corner) {
					const uint32_t a = ring * (SIDES + 1) + corner, b = a + 1, c = a + SIDES + 1;
					mesh.Indices.insert(mesh.Indices.end(), {a, b, c, b, c + 1, c});
				}
		}
	}

	const engine::scene::MaterialLayout &CoatLayout() {
		static const engine::scene::MaterialLayout layout =
			engine::scene::ParseMaterialLayout(engine::scene::StockSurfaceShader(COAT_SHADER).value_or(""));
		return layout;
	}

	void PutCoatValues(const StrandCoat &coat, std::span<float, 16> values, uint16_t &mask) {
		for (const auto &[name, value] :
			 {std::pair{"size", coat.Size},
			  {"height", coat.Height},
			  {"droop", coat.Droop},
			  {"wind", coat.Wind}})
			if (const auto *const parameter = CoatLayout().Find(name)) {
				values[parameter->Offset] = value;
				mask = static_cast<uint16_t>(mask | 1u << parameter->Offset);
			}
	}

	std::optional<StrandCoat> CoatOf(const Store &store, Entity material) {
		const auto *const row = store.Alive(material) ? store.Get<MaterialRef>(material) : nullptr;
		if (row == nullptr || row->Shader.Text() != COAT_SHADER) return std::nullopt;
		StrandCoat coat;
		coat.Size = CoatNumber(*row, "size");
		coat.Height = CoatNumber(*row, "height");
		coat.Droop = CoatNumber(*row, "droop");
		coat.Wind = CoatNumber(*row, "wind");
		StrandStyle &style = coat.Style;
		if (engine::scene::ParseStrandStyle(row->MaterialTexture1.Text(), style)) return coat;
		// As engine.Fur.glsl fills its coat in when it has no style.
		style.RootWidth = CoatNumber(*row, "thickness");
		style.MiddleWidth =
			style.RootWidth * std::pow(0.5f, std::clamp(CoatNumber(*row, "taper"), 0.05f, 2.0f));
		style.Strands = CoatNumber(*row, "strands");
		style.Tufts = CoatNumber(*row, "tufts");
		style.Clump = CoatNumber(*row, "clump");
		style.Fill = CoatNumber(*row, "fill");
		style.Uneven = CoatNumber(*row, "uneven");
		style.Comb = std::abs(CoatNumber(*row, "comb"));
		style.CombTurn = CoatNumber(*row, "comb") < 0.0f ? 180.0f : 0.0f;
		style.Tip = {CoatNumber(*row, "tip", 0), CoatNumber(*row, "tip", 1), CoatNumber(*row, "tip", 2)};
		style.Shade = 1.0f - CoatNumber(*row, "root");
		return coat;
	}

	bool WriteCoat(
		Store &store,
		engine::world::WorldId world,
		Entity material,
		const StrandCoat &coat,
		CommandLog &commands
	) {
		const auto *const row = store.Alive(material) ? store.Get<MaterialRef>(material) : nullptr;
		if (row == nullptr) return false;
		engine::scene::SurfaceAppearance values;
		// Numbers of another shader mean something else in this one.
		if (row->Shader.Text() == COAT_SHADER) {
			std::ranges::copy(row->Parameters, std::begin(values.MaterialParameters));
			values.MaterialParameterMask = row->ParameterMask;
		}
		PutCoatValues(coat, values.MaterialParameters, values.MaterialParameterMask);
		PropertyValue numbers;
		numbers.Type = PropertyType::String;
		numbers.String = engine::scene::FormatMaterialParameters(values);
		const auto write = [&](std::string_view name, const PropertyValue &value) {
			return WriteRecorded(store, world, material, name, value, "Edit a coat of strands", commands);
		};
		bool changed = write("Shader", NameOf(COAT_SHADER));
		changed = write("Parameters", numbers) || changed;
		return write("MaterialTexture1", NameOf(engine::scene::FormatStrandStyle(coat.Style))) || changed;
	}

	Entity CreateCoat(
		Store &store,
		engine::world::WorldId world,
		const std::string &name,
		const StrandCoat &coat,
		std::span<const Entity> parts,
		CommandLog &commands,
		Name map
	) {
		const PartMaterialsFolder folder = EnsurePartMaterialsFolder(store);
		if (folder.Folder == NULL_ENTITY) return NULL_ENTITY;
		std::string label = name;
		for (size_t suffix = 2; store.FindFirstChild(folder.Folder, label) != NULL_ENTITY; ++suffix)
			label = name + " " + std::to_string(suffix);
		const Entity material = store.CreateInstance(engine::scene::MaterialClass(), label);
		if (material == NULL_ENTITY) return NULL_ENTITY;
		MaterialRef row;
		row.Shader = Name(COAT_SHADER);
		PutCoatValues(coat, row.Parameters, row.ParameterMask);
		row.MaterialTexture0 = map;
		row.MaterialTexture1 = Name(engine::scene::FormatStrandStyle(coat.Style));
		store.Set(material, row);
		(void)store.SetParent(material, folder.Folder);
		// A new folder's record already holds the Material.
		(void)commands.Track(world, material);
		commands.RecordCreate(store, world, folder.Created ? folder.Folder : material, "New coat of strands");
		PropertyValue worn;
		worn.Type = PropertyType::Reference;
		worn.Reference = material;
		for (const Entity part : parts)
			(void)WriteRecorded(
				store, world, part, "MaterialInstance", worn, "Wear a coat of strands", commands
			);
		return material;
	}

	std::span<const CoatPreset> CoatPresets() {
		static const std::vector<CoatPreset> presets = [] {
			// The spikes, the hair, the moustache and the stubble are the ones of builtin_demos/Fur.
			const std::string moustache =
				"strand:strands=90;tufts=14;clump=0.45;loose=1;comb=2;stray=1;uneven=0.55;scatter=1;"
				"rootWidth=0.8;middleWidth=0.62;tipWidth=0.1;fill=0.12;tip=1.5,1.45,1.3;shade=0.88;"
				"strandTint=0.9;layers=40;accent=0.6;accentShare=0.3;shine=0.45";
			return std::vector<CoatPreset>{
				{"Fur", CoatFrom("strand:", 1.0f, 0.1f, 0.35f, 0.3f), {0.42f, 0.26f, 0.15f}},
				{"Fox",
				 CoatFrom(
					 "strand:strands=150;tufts=22;fill=0.1;comb=0.75;biomeClump=0.2", 1.0f, 0.17f, 0.25f, 0.3f
				 ),
				 {0.56f, 0.2f, 0.05f}},
				{"Wool",
				 CoatFrom(
					 "strand:strands=60;rootWidth=0.95;middleWidth=0.75;tufts=7;clump=0.85;fill=0.3;uneven=0."
					 "6;curl=0.35;tip=1.6,1.4,1.2;shade=0.84;shine=0.1",
					 1.0f,
					 0.2f,
					 0.5f,
					 0.1f
				 ),
				 {0.0685f, 0.0242f, 0.00972f}},
				{"Long hair",
				 CoatFrom(
					 "strand:lying=1;strands=170;density=0.8;tufts=26;clump=0.8;loose=0.35;uneven=0.55;stray="
					 "0.45;scatter=1;rootWidth=1.05;middleWidth=1;tipWidth=0.12;middleAt=0.6;fill=0.05;"
					 "biomeSize=0.25;biomeClump=0.25;biomeLean=0.35;root=0.5,0.4,0.28;middle=1,1,1;tip=1.15,"
					 "1.14,1.08;colourAt=0.3;shade=0.95;strandTint=0.7;tuftTint=0.6;shine=0.55;layers=28;"
					 "layerCurve=0.3;fins=0",
					 1.0f,
					 0.13f,
					 0.0f,
					 0.0f
				 ),
				 {0.287f, 0.175f, 0.0612f}},
				{"Moustache", CoatFrom(moustache, 1.0f, 0.09f, 0.35f, 0.0f), {0.102f, 0.0529f, 0.0144f}},
				{"Moustache, left",
				 CoatFrom(moustache + ";combTurn=180", 1.0f, 0.09f, 0.35f, 0.0f),
				 {0.102f, 0.0529f, 0.0144f}},
				{"Stubble",
				 CoatFrom(
					 "strand:strands=80;density=0.42;scatter=1;clump=0;tufts=6;patches=0.6;patchSize=0.14;"
					 "comb=0.8;stray=1;uneven=0.5;fill=0;rootWidth=0.42;middleWidth=0.42;tipWidth=0.2;root=1,"
					 "1,1;middle=0.34,0.46,0.3;tip=0.75,1.05,0.75;colourAt=0.2;shade=0.25;strandTint=0.9;"
					 "layers=16;shine=0.4",
					 1.0f,
					 0.055f,
					 0.3f,
					 0.0f
				 ),
				 {0.527f, 0.246f, 0.181f}},
				{"Spikes",
				 CoatFrom(
					 "strand:strands=5.5;rootWidth=1.15;middleWidth=0.8;tipWidth=0;middleAt=0.55;clump=0;"
					 "tufts=1;fill=0.04;uneven=0.15;scatter=0.7;comb=0.55;root=0.55,0.5,0.6;middle=1,1,1;tip="
					 "2.1,1.9,1.5;colourAt=0.5;shade=0.6;strandTint=0.2;tuftTint=0;shine=0.6;layers=64",
					 1.0f,
					 0.5f,
					 0.0f,
					 0.0f
				 ),
				 {0.0482f, 0.00518f, 0.209f}},
				{"Grass",
				 CoatFrom(
					 "strand:strands=34;aspect=0.2;turn=1;rootWidth=0.8;middleWidth=0.6;clump=0.2;stray=0.5;"
					 "uneven=0.6;fill=0.03;patches=0.3;root=0.5,0.45,0.3;tip=1.6,1.5,0.9;shade=0.75;layers="
					 "40",
					 1.0f,
					 0.3f,
					 0.1f,
					 0.6f
				 ),
				 {0.08f, 0.2f, 0.03f}},
			};
		}();
		return presets;
	}

	const CoatPreset *FindCoatPreset(std::string_view name) {
		for (const CoatPreset &preset : CoatPresets())
			if (preset.Name == name) return &preset;
		return nullptr;
	}

	const std::array<HeadPieceShape, HEAD_PIECES> &HeadShapes() {
		static const std::array<HeadPieceShape, HEAD_PIECES> shapes = [] {
			std::array<HeadPieceShape, HEAD_PIECES> made{
				{{"Stubble", "Stubble", {}},
				 {"Hair", "Long hair", {}},
				 {"Moustache right", "Moustache", {}},
				 {"Moustache left", "Moustache, left", {}}}
			};
			AddSheet(made[size_t(HeadPiece::Stubble)].Mesh, 40, 24, true, [](float u, float v) {
				// Rows lie closer where the block rounds off.
				return OnHead((u - 0.5f) * PI * 2.0f, std::sin((v - 0.5f) * PI));
			});
			for (const float outward : {1.0f, -1.0f})
				for (const float side : {-1.0f, 1.0f})
					AddHairHalf(made[size_t(HeadPiece::Hair)].Mesh, side, outward);
			AddMoustacheHalf(made[size_t(HeadPiece::MoustacheRight)].Mesh, 1.0f);
			AddMoustacheHalf(made[size_t(HeadPiece::MoustacheLeft)].Mesh, -1.0f);
			for (HeadPieceShape &piece : made)
				piece.Mesh.ComputeBounds();
			return made;
		}();
		return shapes;
	}

	const engine::assets::TextureData &HeadStubbleMap() {
		static const engine::assets::TextureData map = [] {
			constexpr uint32_t SIDE = 256;
			engine::assets::TextureData made;
			made.Width = made.Height = SIDE;
			made.Pixels.resize(size_t(SIDE) * SIDE * 4);
			const auto hash = [](int x, int y) {
				uint32_t n = uint32_t(x) * 374761393u + uint32_t(y) * 668265263u;
				n = (n ^ (n >> 13)) * 1274126177u;
				return float((n ^ (n >> 16)) & 0xffffu) / 65535.0f;
			};
			// Noise with `cells` across that joins at the back of the head.
			const auto noise = [&](float u, float v, int cells) {
				const float x = u * float(cells), y = v * float(cells);
				const int left = int(x), low = int(y);
				const auto ease = [](float t) { return t * t * (3.0f - 2.0f * t); };
				const float across = ease(x - float(left)), up = ease(y - float(low));
				const auto at = [&](int right, int over) {
					return hash((left + right) % cells + cells * 7, low + over);
				};
				return std::lerp(
					std::lerp(at(0, 0), at(1, 0), across), std::lerp(at(0, 1), at(1, 1), across), up
				);
			};
			for (uint32_t row = 0; row < SIDE; ++row)
				for (uint32_t column = 0; column < SIDE; ++column) {
					const float u = (float(column) + 0.5f) / SIDE, v = (float(row) + 0.5f) / SIDE;
					// `u` a half is the middle of the face.
					const float mouth = 0.15f * std::clamp((0.12f - std::abs(u - 0.5f)) / 0.08f, 0.0f, 1.0f);
					const float ragged = (noise(u, v, 24) + noise(u, v, 56) * 0.5f - 0.75f) * 0.09f;
					const float jaw = std::clamp((0.41f - v - mouth + ragged) / 0.15f, 0.0f, 1.0f);
					const float grown = jaw * (0.4f + 0.6f * noise(u, v, 40));
					// Green and blue: it lies downwards.
					const std::array<float, 4> texel{grown, 0.5f, 0.2f, 1.0f};
					for (size_t channel = 0; channel < 4; ++channel)
						made.Pixels[(size_t(row) * SIDE + column) * 4 + channel] =
							std::byte(uint8_t(std::lround(texel[channel] * 255.0f)));
				}
			return made;
		}();
		return map;
	}

	Entity InsertHead(
		Store &store,
		engine::world::WorldId world,
		const Vector3 &place,
		const std::array<StrandCoat, HEAD_PIECES> &coats,
		CommandLog &commands
	) {
		const Entity workspace = engine::scene::WorkspaceOf(store);
		const auto make = [&](const char *kind, const std::string &name) {
			return store.CreateInstance(engine::ecs::Classes::Find(Name(kind)), name);
		};
		const Entity head = workspace != NULL_ENTITY ? make("Model", "Head") : NULL_ENTITY;
		if (head == NULL_ENTITY) return NULL_ENTITY;
		std::array<Entity, HEAD_PIECES> parts{};
		bool made = true;
		Name jaw;
		if (const Entity image = make("EditableImage", "Stubble map"); image != NULL_ENTITY) {
			const engine::assets::TextureData &map = HeadStubbleMap();
			made = store.SetParent(image, head) &&
				   engine::scene::SetEditableImagePixels(store, image, map.Width, map.Height, map.Pixels);
			jaw = engine::scene::EditableImageContentName(store, image);
		}
		for (size_t index = 0; index < HEAD_PIECES && made; ++index) {
			const HeadPieceShape &shape = HeadShapes()[index];
			Vector3 low, high;
			engine::scene::EditableMeshGeometry geometry;
			for (const engine::assets::MeshVertex &vertex : shape.Mesh.Vertices) {
				const Vector3 at{vertex.Position[0], vertex.Position[1], vertex.Position[2]};
				low = geometry.Positions.empty()
						  ? at
						  : Vector3{std::min(low.X, at.X), std::min(low.Y, at.Y), std::min(low.Z, at.Z)};
				high = geometry.Positions.empty()
						   ? at
						   : Vector3{std::max(high.X, at.X), std::max(high.Y, at.Y), std::max(high.Z, at.Z)};
				geometry.Positions.push_back(at);
				geometry.Normals.push_back({vertex.Normal[0], vertex.Normal[1], vertex.Normal[2]});
				geometry.UVs.push_back({vertex.TexCoord[0], vertex.TexCoord[1]});
			}
			const Vector3 middle = (low + high) * 0.5f;
			for (Vector3 &position : geometry.Positions)
				position = position - middle;
			geometry.Colours.assign(geometry.Positions.size(), {1.0f, 1.0f, 1.0f});
			geometry.Alphas.assign(geometry.Positions.size(), 0.0f);
			geometry.Indices = shape.Mesh.Indices;

			const Entity part = parts[index] = make("MeshPart", shape.Name);
			const Entity mesh = make("EditableMesh", std::string(shape.Name) + " mesh");
			made = part != NULL_ENTITY && mesh != NULL_ENTITY && store.SetParent(part, head) &&
				   store.SetParent(mesh, part) &&
				   engine::scene::ReplaceEditableMesh(store, mesh, std::move(geometry)) ==
					   engine::scene::EditableMeshCommit::Applied;
			const auto set = [&](std::string_view name, PropertyType type, auto fill) {
				PropertyValue value;
				value.Type = type;
				fill(value);
				for (const engine::ecs::PropertyDescriptor &property : store.PropertiesOf(part))
					if (property.Name == Name(name))
						return engine::game::WriteAuthoredProperty(store, part, property, value);
				return false;
			};
			made = made && set("MeshId", PropertyType::Name, [&](PropertyValue &value) {
					   value.Name = engine::scene::EditableMeshContentName(store, mesh);
				   });
			made = made && set("Size", PropertyType::Vector3, [&](PropertyValue &value) {
					   value.Vector3 = high - low;
				   });
			made = made && set("CFrame", PropertyType::CFrame, [&](PropertyValue &value) {
					   value.CFrame = engine::core::CFrame(place + middle);
				   });
			made =
				made && set("Anchored", PropertyType::Bool, [](PropertyValue &value) { value.Bool = true; });
			made = made && set("Color", PropertyType::Color3, [&](PropertyValue &value) {
					   value.Color3 = FindCoatPreset(shape.Preset)->Colour;
				   });
		}
		if (!made || !store.SetParent(head, workspace)) {
			store.DestroyInstance(head);
			return NULL_ENTITY;
		}
		commands.RecordCreate(store, world, head, "Insert a head of hair");
		for (size_t index = 0; index < HEAD_PIECES; ++index)
			(void)CreateCoat(
				store,
				world,
				std::string(HeadShapes()[index].Name) + " coat",
				coats[index],
				std::span(&parts[index], 1),
				commands,
				index == size_t(HeadPiece::Stubble) ? jaw : Name{}
			);
		return head;
	}
}
