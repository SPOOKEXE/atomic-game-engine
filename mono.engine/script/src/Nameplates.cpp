#include <engine/ecs/Store.hpp>
#include <engine/gui/Components.hpp>
#include <engine/gui/Registration.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/script/Nameplates.hpp>

#include <cmath>
#include <string>
#include <utility>
#include <vector>

namespace engine::script {
	namespace {
		using ecs::Entity;
		using ecs::Store;

		std::string NameplateText(const Store &store, Entity player, const scene::PlayerIdentity &identity) {
			const std::string_view display = identity.DisplayName.Text();
			// The instance name, not NameOf: that reads the store's lookup-name table.
			return std::string(display.empty() ? store.InstanceNameOf(player).Text() : display);
		}

		// The part a nameplate hangs over: the rig's Head, else its root.
		Entity NameplateAnchor(const Store &store, Entity model) {
			const Entity head = store.FindFirstChild(model, "Head");
			if (head != ecs::NULL_ENTITY) return head;
			const auto *rig = store.Get<scene::Character>(model);
			return rig != nullptr ? rig->Root : ecs::NULL_ENTITY;
		}

		Entity MakeNameplate(Store &store, Entity player, Entity model, Entity anchor, std::string text) {
			const Entity plate = store.CreateInstance(gui::GuiClass("BillboardGui"), NAMEPLATE_NAME);
			const Entity label = store.CreateInstance(gui::GuiClass("TextLabel"), "DisplayName");
			if (plate == ecs::NULL_ENTITY || label == ecs::NULL_ENTITY) return ecs::NULL_ENTITY;
			// Derived every tick from the player, so a clone, a save or a portal
			// transfer of the character leaves it behind and the host that owns
			// the copy makes its own.
			store.Set(plate, ecs::NotArchivable{});
			auto *billboard = store.GetMutableImmediate<gui::Billboard>(plate);
			billboard->Adornee = anchor;
			billboard->PlayerToHideFrom = player;
			billboard->Size = core::UDim2{0.0f, 200.0f, 0.0f, 32.0f};
			billboard->ExtentsOffsetWorldSpace = core::Vector3::YAxis;
			billboard->StudsOffsetWorldSpace = core::Vector3::YAxis;
			auto *element = store.GetMutableImmediate<gui::Element>(label);
			element->Size = core::UDim2{1.0f, 0.0f, 1.0f, 0.0f};
			store.GetMutableImmediate<gui::Background>(label)->Transparency = 1.0f;
			auto *labelText = store.GetMutableImmediate<gui::Label>(label);
			labelText->Text = std::move(text);
			labelText->Color = core::Color3{1.0f, 1.0f, 1.0f};
			labelText->Size = 18;
			labelText->StrokeTransparency = 0.0f;
			store.SetParent(label, plate);
			store.SetParent(plate, model);
			return plate;
		}
	}

	namespace {
		// Keeps a plate over the head of a character that stands its own way. One whose offsets
		// a script has changed is left alone.
		bool TurnNameplate(Store &store, const scene::WorldGravity &world, Entity model, Entity plate) {
			constexpr float LEAST_TURN = 0.02f;
			const auto *billboard = store.Get<gui::Billboard>(plate);
			const auto *rig = store.Get<scene::Character>(model);
			const auto *placed = rig == nullptr ? nullptr : store.Get<scene::Transform>(rig->Root);
			if (billboard == nullptr || placed == nullptr) return false;
			const core::Vector3 held = billboard->StudsOffsetWorldSpace;
			if (held != billboard->ExtentsOffsetWorldSpace || std::abs(held.Magnitude() - 1.0f) > 1.0e-3f)
				return false;
			const core::Vector3 up =
				scene::HasOwnUp(store, world, rig->Root) ? placed->Frame.UpVector() : core::Vector3::YAxis;
			if ((up - held).Magnitude() < (up == core::Vector3::YAxis ? 1.0e-6f : LEAST_TURN)) return false;
			auto *turned = store.GetMutableImmediate<gui::Billboard>(plate);
			turned->StudsOffsetWorldSpace = turned->ExtentsOffsetWorldSpace = up;
			return true;
		}
	}

	size_t SyncNameplates(Store &store) {
		struct Pending {
			Entity Player;
			Entity Model;
			std::string Text;
		};
		// Collected first: creating instances under a walk would move archetypes beneath it.
		std::vector<Pending> pending;
		store.Each<const scene::PlayerIdentity>([&](Entity player, const scene::PlayerIdentity &identity) {
			const Entity model = scene::CharacterOf(store, player);
			if (model != ecs::NULL_ENTITY)
				pending.push_back({player, model, NameplateText(store, player, identity)});
		});
		size_t touched = 0;
		const scene::WorldGravity world = scene::WorldGravityOf(store);
		for (auto &row : pending) {
			const Entity plate = store.FindFirstChild(row.Model, NAMEPLATE_NAME);
			if (plate == ecs::NULL_ENTITY) {
				const Entity anchor = NameplateAnchor(store, row.Model);
				if (anchor == ecs::NULL_ENTITY) continue;
				if (MakeNameplate(store, row.Player, row.Model, anchor, std::move(row.Text)) !=
					ecs::NULL_ENTITY)
					++touched;
				continue;
			}
			touched += TurnNameplate(store, world, row.Model, plate) ? 1 : 0;
			const Entity label = store.FindFirstChild(plate, "DisplayName");
			const auto *current = store.Get<gui::Label>(label);
			if (current == nullptr || current->Text == row.Text) continue;
			store.GetMutableImmediate<gui::Label>(label)->Text = std::move(row.Text);
			++touched;
		}
		return touched;
	}
}
