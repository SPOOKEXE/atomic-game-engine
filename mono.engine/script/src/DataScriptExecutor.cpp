#include <engine/assets/ContentHash.hpp>
#include <engine/script/DataScriptExecutor.hpp>

#include <span>

namespace engine::script {
	namespace {
		bool ValidPackageInputPath(std::string_view path) {
			if (path.empty() || path.size() > 256 || path.front() == '/' ||
				path.find('\\') != std::string_view::npos)
				return false;
			size_t segment = 0;
			while (segment < path.size()) {
				const size_t end = path.find('/', segment);
				const std::string_view part = path.substr(
					segment, end == std::string_view::npos ? path.size() - segment : end - segment
				);
				if (part.empty() || part == "." || part == "..") return false;
				if (end == std::string_view::npos) return true;
				segment = end + 1;
			}
			return false;
		}

		const DataScriptAssetInput *
		InputFor(std::span<const DataScriptAssetInput> inputs, std::string_view path) {
			const DataScriptAssetInput *found = nullptr;
			for (const DataScriptAssetInput &input : inputs) {
				if (!ValidPackageInputPath(input.Path)) return nullptr;
				if (input.Path == path) {
					if (found != nullptr) return nullptr;
					found = &input;
				}
			}
			return found;
		}
	}

	std::optional<std::span<const std::byte>> DataScriptPackageContext::Asset(std::string_view path) const {
		if (Package == nullptr) return std::nullopt;
		for (const DataScriptPackageAsset &asset : Package->Assets) {
			if (asset.Path != path) continue;
			const DataScriptAssetInput *input = InputFor(Inputs, path);
			if (input == nullptr || input->Bytes.size() > Package->Budget.AssetBytes ||
				assets::Hasher::Of(input->Bytes) != asset.Hash)
				return std::nullopt;
			return std::span<const std::byte>(input->Bytes);
		}
		return std::nullopt;
	}

	uint64_t DataScriptPackageContext::SeedStream(std::string_view name) const {
		return Package == nullptr ? 0 : DataScriptSeedStream(Package->Seed, name);
	}
}
