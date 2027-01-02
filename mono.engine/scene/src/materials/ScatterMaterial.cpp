#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/content/StockShaders.hpp>
#include <engine/scene/materials/MaterialRef.hpp>
#include <engine/scene/materials/Materials.hpp>
#include <engine/scene/materials/ScatterMaterial.hpp>

#include <algorithm>

namespace engine::scene {
	const MaterialLayout &ScatterLayout() {
		static const MaterialLayout layout =
			ParseMaterialLayout(StockSurfaceShader(SCATTER_SHADER).value_or(""));
		return layout;
	}

	std::optional<ScatterMaterial> ScatterOf(const ecs::Store &store, ecs::Entity material) {
		const auto *const row = store.Alive(material) ? store.Get<MaterialRef>(material) : nullptr;
		if (row == nullptr || row->Shader.Text() != SCATTER_SHADER) return std::nullopt;
		const auto number = [&](const char *name) {
			const MaterialParameter *const parameter = ScatterLayout().Find(name);
			if (parameter == nullptr) return 0.0f;
			const uint32_t at = parameter->Offset;
			return (row->ParameterMask >> at & 1u) != 0 ? row->Parameters[at] : parameter->Default[0];
		};
		ScatterMaterial scatter;
		scatter.Size = std::max(number("size"), 1e-3f);
		scatter.Height = number("height");
		scatter.Wind = number("wind");
		scatter.World = number("world") > 0.5f;
		const int slot = ScatterLayout().FindTexture("scatter");
		const core::Name text = slot == 0 ? row->MaterialTexture0 : row->MaterialTexture1;
		if (text.IsValid() && !ParseScatterStyle(text.Text(), scatter.Style)) return std::nullopt;
		return scatter;
	}

	void PutScatterValues(const ScatterMaterial &scatter, std::span<float, 16> values, uint16_t &mask) {
		for (const auto &[name, value] :
			 {std::pair{"size", scatter.Size},
			  {"height", scatter.Height},
			  {"wind", scatter.Wind},
			  {"world", scatter.World ? 1.0f : 0.0f}})
			if (const MaterialParameter *const parameter = ScatterLayout().Find(name)) {
				values[parameter->Offset] = value;
				mask = static_cast<uint16_t>(mask | 1u << parameter->Offset);
			}
	}

	std::optional<std::vector<std::pair<std::string, float>>> BiomesAt(
		const ecs::Store &store, ecs::Entity part, const core::Vector3 &position, const core::Vector3 &normal
	) {
		const auto *const frame = store.Alive(part) ? store.Get<Transform>(part) : nullptr;
		const std::optional<ScatterMaterial> scatter = ScatterOf(store, MaterialOf(store, part));
		if (frame == nullptr || !scatter) return std::nullopt;
		const core::Vector3 place = scatter->World ? position : frame->Frame.PointToObjectSpace(position);
		const std::vector<float> weights =
			SampleBiomes(scatter->Style, place * (1.0f / scatter->Size), normal.Y);
		std::vector<std::pair<std::string, float>> named;
		for (size_t at = 0; at < weights.size(); ++at)
			named.emplace_back(scatter->Style.Biomes[at].Name, weights[at]);
		return named;
	}
}
