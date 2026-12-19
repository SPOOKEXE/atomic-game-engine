// The lab's viewer: SDL's 2D renderer, a hand-made perspective projection,
// and a Dear ImGui panel. Cloth links are lines coloured by stretch, particles
// dots, anchored particles cyan, bodies circles and boxes. Once a cloth tears
// into pieces, every piece but the largest takes a colour of its own. With
// shots, it renders offscreen and saves PNGs instead of opening a window.

#include "Ladder.hpp"
#include "Pieces.hpp"
#include "Scenarios.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <imgui.h>
#include <imgui_impl_sdl3.h>
#include <imgui_impl_sdlrenderer3.h>
#include <optional>
#include <string>
#include <vector>

namespace complexsims {

	namespace {
		constexpr float PI = 3.14159265f;

		// Orbits `Target` at `Distance`, `Yaw` round Y and `Pitch` up from it.
		struct Camera {
			Vector3 Target;
			float Yaw = 0.6f;
			float Pitch = 0.35f;
			float Distance = 18.0f;
			float Fov = 0.9f;
		};

		// A camera's basis, and a world point to pixels.
		struct Projector {
			Vector3 Eye, Right, Up, Forward;
			float Focal = 1.0f, Cx = 0.0f, Cy = 0.0f;

			Projector(const Camera &camera, float width, float height) {
				const Vector3 offset(
					std::cos(camera.Pitch) * std::sin(camera.Yaw),
					std::sin(camera.Pitch),
					std::cos(camera.Pitch) * std::cos(camera.Yaw)
				);
				Eye = camera.Target + offset * camera.Distance;
				Forward = (camera.Target - Eye).Unit();
				Right = Forward.Cross(Vector3(0, 1, 0)).Unit();
				Up = Right.Cross(Forward);
				Focal = 0.5f * height / std::tan(0.5f * camera.Fov);
				Cx = 0.5f * width;
				Cy = 0.5f * height;
			}

			// False for a point behind the eye.
			bool Project(const Vector3 &p, SDL_FPoint &out, float *depth = nullptr) const {
				const Vector3 d = p - Eye;
				const float z = d.Dot(Forward);
				if (z < 0.05f) return false;
				out.x = Cx + Focal * d.Dot(Right) / z;
				out.y = Cy - Focal * d.Dot(Up) / z;
				if (depth != nullptr) *depth = z;
				return true;
			}
		};

		void Line(SDL_Renderer *renderer, const Projector &view, const Vector3 &a, const Vector3 &b) {
			SDL_FPoint pa, pb;
			if (view.Project(a, pa) && view.Project(b, pb)) SDL_RenderLine(renderer, pa.x, pa.y, pb.x, pb.y);
		}

		// Neutral grey at rest, toward amber at 1.5 x its rest and past.
		void StretchColour(SDL_Renderer *renderer, float stretch) {
			const float t = std::clamp((stretch - 1.0f) / 0.5f, 0.0f, 1.0f);
			auto mix = [t](float a, float b) { return Uint8(a + (b - a) * t); };
			SDL_SetRenderDrawColor(renderer, mix(161, 255), mix(161, 150), mix(170, 40), 255);
		}

		// Colours for the pieces after the largest, by size: none is grey or
		// amber, which the largest piece's stretch and its anchors use.
		constexpr Uint8 PIECE_COLOURS[][3] = {
			{96, 165, 250},
			{74, 222, 128},
			{244, 114, 182},
			{167, 139, 250},
			{248, 113, 113},
			{45, 212, 191},
			{190, 242, 100},
			{56, 189, 248},
		};

		// Each particle's colour slot: -1 for the largest piece (drawn by
		// stretch), else its piece's rank by size less one, wrapping round
		// the colours. Ties go to the lower id. Empty for one piece.
		std::vector<int> PieceSlots(const deform::ParticleSystem &system, const PieceWatch &watch) {
			if (watch.Count < 2 || watch.Labels.size() != system.Count()) return {};
			std::vector<Piece> pieces = ListPieces(system, watch.Labels);
			std::stable_sort(pieces.begin(), pieces.end(), [](const Piece &a, const Piece &b) {
				return a.Particles > b.Particles;
			});
			std::vector<int> rank(system.Count(), 0);
			for (size_t k = 0; k < pieces.size(); ++k)
				rank[pieces[k].Id] = int(k) - 1;
			std::vector<int> slots(system.Count());
			for (size_t i = 0; i < slots.size(); ++i) {
				const int r = rank[watch.Labels[i]];
				slots[i] = r < 0 ? -1 : r % int(std::size(PIECE_COLOURS));
			}
			return slots;
		}

		void DrawBody(SDL_Renderer *renderer, const Projector &view, const Body &body, bool ball) {
			const Uint8 shade = body.Collides ? 228 : 82;
			SDL_SetRenderDrawColor(renderer, shade, shade, shade, 255);
			if (ball) SDL_SetRenderDrawColor(renderer, 255, 255, 255, 255);
			const CFrame frame = body.Frame();
			if (body.Shape == BodyShape::Sphere) {
				// A circle facing the camera, its radius at the centre's depth.
				SDL_FPoint centre;
				float depth = 0.0f;
				if (!view.Project(body.Position, centre, &depth)) return;
				const float r = view.Focal * body.Half.X / depth;
				SDL_FPoint ring[33];
				for (int k = 0; k <= 32; ++k) {
					const float a = 2.0f * PI * float(k) / 32.0f;
					ring[k] = {centre.x + r * std::cos(a), centre.y + r * std::sin(a)};
				}
				SDL_RenderLines(renderer, ring, 33);
				return;
			}
			Vector3 corners[8];
			for (int c = 0; c < 8; ++c)
				corners[c] = frame.PointToWorldSpace(Vector3(
					c & 1 ? body.Half.X : -body.Half.X,
					c & 2 ? body.Half.Y : -body.Half.Y,
					c & 4 ? body.Half.Z : -body.Half.Z
				));
			for (int a = 0; a < 8; ++a)
				for (int bit = 1; bit < 8; bit <<= 1)
					if (!(a & bit)) Line(renderer, view, corners[a], corners[a | bit]);
		}

		// The scene in 3D: ground grid, bodies, cloth links and particles,
		// pieces coloured by `slots` (`PieceSlots`; empty for none).
		void DrawScene(
			SDL_Renderer *renderer,
			const Scene &scene,
			const Camera &camera,
			int width,
			int height,
			const std::vector<int> &slots
		) {
			SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
			SDL_RenderClear(renderer);
			const Projector view(camera, float(width), float(height));
			if (scene.World.Ground) {
				const float y = *scene.World.Ground;
				SDL_SetRenderDrawColor(renderer, 31, 31, 35, 255);
				for (int k = -12; k <= 12; ++k) {
					Line(renderer, view, Vector3(float(k), y, -12), Vector3(float(k), y, 12));
					Line(renderer, view, Vector3(-12, y, float(k)), Vector3(12, y, float(k)));
				}
			}
			for (size_t b = 0; b < scene.World.Bodies.size(); ++b)
				DrawBody(renderer, view, scene.World.Bodies[b], int(b) == scene.Ball);
			const deform::ParticleSystem &system = scene.Net.System();
			for (const deform::Link &link : system.Links) {
				if (link.Torn || link.Kind != deform::LinkKind::Stretch || !(link.Rest > 0.0f)) continue;
				const Vector3 &a = system.Positions[link.A], &b = system.Positions[link.B];
				const int slot = slots.empty() ? -1 : slots[link.A];
				if (slot < 0)
					StretchColour(renderer, (b - a).Magnitude() / link.Rest);
				else {
					const Uint8 *c = PIECE_COLOURS[slot];
					SDL_SetRenderDrawColor(renderer, c[0], c[1], c[2], 255);
				}
				Line(renderer, view, a, b);
			}
			std::vector<uint8_t> held(system.Count(), 0);
			for (const auto &[particle, target] : scene.Net.HeldTargets())
				held[particle] = 1;
			for (size_t i = 0; i < system.Count(); ++i) {
				SDL_FPoint p;
				if (!view.Project(system.Positions[i], p)) continue;
				const int slot = slots.empty() ? -1 : slots[i];
				if (held[i])
					SDL_SetRenderDrawColor(renderer, 34, 211, 238, 255);
				else if (slot >= 0)
					SDL_SetRenderDrawColor(
						renderer, PIECE_COLOURS[slot][0], PIECE_COLOURS[slot][1], PIECE_COLOURS[slot][2], 255
					);
				else
					SDL_SetRenderDrawColor(renderer, 113, 113, 122, 255);
				const float size = held[i] || slot >= 0 ? 3.0f : 2.0f;
				const SDL_FRect dot{p.x - size * 0.5f, p.y - size * 0.5f, size, size};
				SDL_RenderFillRect(renderer, &dot);
			}
		}

		// Where each scenario is best seen from.
		Camera CameraFor(const std::string &name) {
			Camera camera;
			if (name == "trampoline") {
				camera.Target = Vector3(0, 9, 0);
				camera.Pitch = 0.35f;
				camera.Distance = 30.0f;
			} else if (name == "ladder") {
				camera.Target = Vector3(0, 8, 0);
				camera.Pitch = 0.75f;
				camera.Distance = 26.0f;
			} else if (name == "slingshot") {
				camera.Target = Vector3(0, 2.5f, 0);
				camera.Yaw = 0.25f;
				camera.Pitch = 0.15f;
				camera.Distance = 14.0f;
			} else if (name == "swing") {
				camera.Target = Vector3(0, 8, 0);
				camera.Yaw = 1.2f;
				camera.Distance = 14.0f;
			} else if (name == "free") {
				camera.Target = Vector3(0, 0, 0);
				camera.Pitch = 0.3f;
				camera.Distance = 9.0f;
			} else {
				camera.Target = Vector3(0, -0.5f, 0);
				camera.Distance = 16.0f;
			}
			return camera;
		}

		// The viewer's whole state.
		struct Viewer {
			Options Opt;
			Scene Current;
			Camera Eye;
			bool Playing = false;
			int TicksPerFrame = 1;
			// The cloth's pieces, found on build and on each tick that tore.
			PieceWatch Pieces;
			bool ColourPieces = true;

			void Reset() {
				Current = MakeScene(Opt);
				Eye = CameraFor(Current.Name);
				Pieces = PieceWatch{};
				Pieces.Update(Current.Net);
			}

			// One tick, then the pieces if it tore.
			void Advance() {
				Current.Advance();
				Pieces.Update(Current.Net);
			}

			// The panel. Live settings go onto the cloth at once; the rest
			// rebuild the scene.
			void Panel() {
				ImGui::SetNextWindowPos(ImVec2(8, 8), ImGuiCond_Always);
				ImGui::SetNextWindowSize(ImVec2(400, 0), ImGuiCond_Always);
				ImGui::Begin("complexsims", nullptr, ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize);
				bool rebuild = false;
				const std::vector<std::string> &names = ScenarioNames();
				if (ImGui::BeginCombo("scenario", Opt.Scenario.c_str())) {
					for (const std::string &name : names)
						if (ImGui::Selectable(name.c_str(), name == Opt.Scenario)) {
							Opt.Scenario = name;
							rebuild = true;
						}
					ImGui::EndCombo();
				}
				int solver = Opt.Solver == deform::SolverKind::VBD ? 1 : 0;
				bool changed = ImGui::RadioButton("XPBD", &solver, 0);
				ImGui::SameLine();
				changed = ImGui::RadioButton("VBD", &solver, 1) || changed;
				if (changed) {
					Opt.Solver = solver ? deform::SolverKind::VBD : deform::SolverKind::XPBD;
					Current.Net.Settings.Solver = Opt.Solver;
				}
				int rate = Opt.Rate;
				changed = ImGui::RadioButton("60 ticks", &rate, 60);
				ImGui::SameLine();
				changed = ImGui::RadioButton("30 ticks", &rate, 30) || changed;
				if (changed) {
					Opt.Rate = rate;
					rebuild = true;
				}
				int coupling = int(Opt.Coupling);
				if (ImGui::Combo("coupling", &coupling, "today\0carried\0subticks\0")) {
					Opt.Coupling = complexsims::Coupling(coupling);
					rebuild = true;
				}
				ClothSettings &live = Current.Net.Settings;
				if (ImGui::SliderFloat("Damping", &live.Damping, 0.0f, 1.0f, "%.4f"))
					Opt.Damping = live.Damping;
				if (ImGui::SliderFloat("Bounciness", &live.Bounciness, -1.0f, 1.0f, "%.3f"))
					Opt.Bounciness = live.Bounciness;
				float speed = Opt.Speed.value_or(Current.Result.Speed);
				if (ImGui::SliderFloat("speed", &speed, 0.0f, 120.0f, "%.1f")) Opt.Speed = speed;
				if (ImGui::IsItemDeactivatedAfterEdit()) rebuild = true;
				// Only lets the engine's limit be: it is set on a Fixed sheet that
				// pushes bodies and cannot tear, never on a Spring sheet.
				if (ImGui::Checkbox("stretch limit", &Opt.StretchLimit)) live.StretchLimit = Opt.StretchLimit;
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip(
						"the engine's limit, where it sets one: Fixed sheets that push and cannot tear"
					);
				ImGui::SameLine();
				if (ImGui::Checkbox("tethers", &Opt.Tethers)) rebuild = true;
				if (ImGui::Button(Playing ? "pause" : "play")) Playing = !Playing;
				ImGui::SameLine();
				if (ImGui::Button("step")) {
					Playing = false;
					if (!Current.Done()) Advance();
				}
				ImGui::SameLine();
				if (ImGui::Button("reset")) rebuild = true;
				ImGui::SameLine();
				ImGui::SetNextItemWidth(60);
				ImGui::SliderInt("x", &TicksPerFrame, 1, 8);
				ImGui::Separator();
				const Summary &r = Current.Result;
				ImGui::Text("tick %d / %d", Current.Tick, Current.Ticks);
				if (!Current.Samples.empty()) {
					const Sample &s = Current.Samples.back();
					if (s.HasBall) ImGui::Text("ball speed %8.3f", double(s.BallVelocity.Magnitude()));
					ImGui::Text("stretch    %8.3f  (most %.3f)", double(s.MaxStretch), double(r.MaxStretch));
					ImGui::Text("drift      %8.1e  torn %zu", double(s.AnchorDrift), s.Torn);
					// The video's HUD: the most stretched link a tear reads, as a
					// share of the tear limit, now and at its peak.
					const float tear = Current.Net.Lattice.TearStretch;
					if (tear > 1.0f)
						ImGui::Text(
							"fabric stretch %5.1f%% of tear limit (peak %.1f%%)",
							double(s.PeakLink / tear * 100.0f),
							double(r.PeakLink / tear * 100.0f)
						);
					if (s.HasBall && Current.Ball >= 0)
						ImGui::Text("ball mass  %g", double(Current.World.Bodies[size_t(Current.Ball)].Mass));
					ImGui::Text("R this tick %+.3e%s", s.R, s.Judged ? "" : " (not judged)");
					ImGui::Text(
						"limit      %s", Current.Net.LimitUsed() > 0.0f ? "on" : "none on this sheet"
					);
				}
				size_t held = 0;
				for (const Piece &piece : ListPieces(Current.Net.System(), Pieces.Labels))
					held += piece.Held;
				ImGui::Text(
					"pieces     %zu (%zu held), %zu finds, last %.1f us",
					Pieces.Count,
					held,
					Pieces.Finds,
					double(Pieces.LastNanoseconds) * 1e-3
				);
				ImGui::Checkbox("colour pieces", &ColourPieces);
				if (r.Speed > 0.0f)
					ImGui::Text(
						"back %.3f of %.1f%s",
						double(r.Rebound / r.Speed),
						double(r.Speed),
						r.Through ? ", through" : ""
					);
				if (r.Speed > 0.0f && r.Hit && r.Entry > 0.0)
					ImGui::Text("hit R %+.3f of entry", r.R / r.Entry);
				const Split &e = r.Energy;
				const double scale = e.Scale > 0.0 ? e.Scale : Current.Scale;
				if (e.Steps > 0 && scale > 0.0)
					ImGui::Text(
						"split of %.4g: R %+.3f, unjudged %+.3f, torn %.3f",
						scale,
						e.R / scale,
						e.Unjudged / scale,
						e.Torn / scale
					);
				if (r.Sling.ExitTick >= 0)
					ImGui::Text(
						"launch %.2f studs/s, %.3f of %.4g stored",
						double(r.Sling.ExitSpeed),
						r.Sling.Exit / Current.Scale,
						Current.Scale
					);
				ImGui::End();
				if (rebuild) Reset();
			}
		};

		bool SavePng(SDL_Renderer *renderer, const std::string &path) {
			SDL_Surface *surface = SDL_RenderReadPixels(renderer, nullptr);
			if (surface == nullptr) return false;
			const bool saved = SDL_SavePNG(surface, path.c_str());
			SDL_DestroySurface(surface);
			return saved;
		}

		void Frame(SDL_Renderer *renderer, Viewer &viewer, int width, int height) {
			ImGui_ImplSDLRenderer3_NewFrame();
			ImGui_ImplSDL3_NewFrame();
			ImGui::NewFrame();
			viewer.Panel();
			ImGui::Render();
			const std::vector<int> slots = viewer.ColourPieces
											   ? PieceSlots(viewer.Current.Net.System(), viewer.Pieces)
											   : std::vector<int>{};
			DrawScene(renderer, viewer.Current, viewer.Eye, width, height, slots);
			ImGui_ImplSDLRenderer3_RenderDrawData(ImGui::GetDrawData(), renderer);
		}
	}

	int
	RunViewer(const Options &options, const std::vector<std::string> &shots, const std::string &directory) {
		const bool offscreen = !shots.empty();
		// Offscreen: SDL's offscreen video driver and its software renderer, so
		// nothing opens on the desktop.
		if (offscreen) SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "offscreen");
		if (!SDL_Init(SDL_INIT_VIDEO)) {
			std::fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
			return 1;
		}
		const int width = 1280, height = 800;
		SDL_Window *window = SDL_CreateWindow(
			"complexsims", width, height, offscreen ? SDL_WINDOW_HIDDEN : SDL_WINDOW_RESIZABLE
		);
		SDL_Renderer *renderer =
			window ? SDL_CreateRenderer(window, offscreen ? "software" : nullptr) : nullptr;
		if (renderer == nullptr) {
			std::fprintf(stderr, "window or renderer: %s\n", SDL_GetError());
			SDL_Quit();
			return 1;
		}
		if (!offscreen) SDL_SetRenderVSync(renderer, 1);
		IMGUI_CHECKVERSION();
		ImGui::CreateContext();
		ImGui::GetIO().IniFilename = nullptr;
		ImGui::StyleColorsDark();
		ImGuiStyle &style = ImGui::GetStyle();
		style.WindowRounding = style.FrameRounding = style.GrabRounding = 2.0f;
		style.Colors[ImGuiCol_WindowBg] = ImVec4(0.04f, 0.04f, 0.04f, 0.94f);
		ImGui_ImplSDL3_InitForSDLRenderer(window, renderer);
		ImGui_ImplSDLRenderer3_Init(renderer);

		Viewer viewer;
		viewer.Opt = options;
		int status = 0;
		if (offscreen) {
			for (const std::string &name : shots) {
				viewer.Opt.Scenario = name;
				// The tick the most stretched link peaked after the throw,
				// found by a first run, then the same run stopped there.
				Scene probe = MakeScene(viewer.Opt);
				int at = 0, lastTear = -1;
				float most = 0.0f;
				size_t torn = 0;
				while (!probe.Done()) {
					const Sample &s = probe.Advance();
					if (s.HasBall && s.MaxStretch > most) {
						most = s.MaxStretch;
						at = s.Tick;
					}
					if (s.Torn != torn) lastTear = s.Tick;
					torn = s.Torn;
				}
				// A ladder rung is named by its mass (and VBD or a rate other
				// than 60), and is also shown at its first bounce's top and once
				// the ball is through.
				std::string stem = name;
				std::optional<Rung> rung;
				if (name == "ladder") {
					char mass[32];
					std::snprintf(mass, sizeof(mass), "-mass%g", double(viewer.Opt.BallMass.value_or(1.0f)));
					stem += mass;
					if (viewer.Opt.Solver == deform::SolverKind::VBD) stem += "-vbd";
					if (viewer.Opt.Rate != 60) stem += "-" + std::to_string(viewer.Opt.Rate);
					rung = RunRung(viewer.Opt);
					// Its peak is the tear's reading, links of every kind.
					at = rung->PeakTick;
				}
				// The slingshot is also shown as the ball leaves the band.
				std::vector<std::pair<std::string, int>> saves{{stem, at}};
				if (rung && !rung->ApexTicks.empty())
					saves.emplace_back(stem + "-apex", rung->ApexTicks.front());
				if (rung && rung->ThroughAfter >= 0.0f)
					saves.emplace_back(
						stem + "-through",
						rung->FirstTear + int(std::lround(rung->ThroughAfter * float(probe.Opt.Rate)))
					);
				if (probe.Result.Sling.ExitTick >= 0)
					saves.emplace_back(name + "-exit", probe.Result.Sling.ExitTick);
				// A cloth that tore is also shown in pieces, a sixth of a
				// second after its last tear (free scraps fall with nothing
				// under them), and at its last tick.
				if (lastTear >= 0) {
					saves.emplace_back(
						stem + "-pieces", std::min(lastTear + probe.Opt.Rate / 6, probe.Ticks - 1)
					);
					saves.emplace_back(stem + "-end", probe.Ticks - 1);
				}
				for (const auto &[file, tick] : saves) {
					viewer.Reset();
					while (viewer.Current.Tick <= tick && !viewer.Current.Done())
						viewer.Advance();
					// Two frames for the panel to size itself, the third saved.
					for (int frame = 0; frame < 3; ++frame)
						Frame(renderer, viewer, width, height);
					const std::string path = directory + "/" + file + ".png";
					if (SavePng(renderer, path))
						std::printf(
							"%s at tick %d (most stretch %.3f, %zu pieces)\n",
							path.c_str(),
							tick,
							double(most),
							viewer.Pieces.Count
						);
					else {
						std::fprintf(stderr, "%s: %s\n", path.c_str(), SDL_GetError());
						status = 1;
					}
					SDL_RenderPresent(renderer);
				}
			}
		} else {
			viewer.Reset();
			bool running = true, dragging = false;
			while (running) {
				SDL_Event event;
				while (SDL_PollEvent(&event)) {
					ImGui_ImplSDL3_ProcessEvent(&event);
					const bool mine = !ImGui::GetIO().WantCaptureMouse;
					if (event.type == SDL_EVENT_QUIT) running = false;
					if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_SPACE)
						viewer.Playing = !viewer.Playing;
					if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN && mine) dragging = true;
					if (event.type == SDL_EVENT_MOUSE_BUTTON_UP) dragging = false;
					if (event.type == SDL_EVENT_MOUSE_MOTION && dragging) {
						viewer.Eye.Yaw -= event.motion.xrel * 0.008f;
						viewer.Eye.Pitch =
							std::clamp(viewer.Eye.Pitch + event.motion.yrel * 0.008f, -1.4f, 1.4f);
					}
					if (event.type == SDL_EVENT_MOUSE_WHEEL && mine)
						viewer.Eye.Distance =
							std::clamp(viewer.Eye.Distance * std::pow(0.9f, event.wheel.y), 2.0f, 80.0f);
				}
				if (viewer.Playing)
					for (int k = 0; k < viewer.TicksPerFrame && !viewer.Current.Done(); ++k)
						viewer.Advance();
				int w = width, h = height;
				SDL_GetRenderOutputSize(renderer, &w, &h);
				Frame(renderer, viewer, w, h);
				SDL_RenderPresent(renderer);
			}
		}
		ImGui_ImplSDLRenderer3_Shutdown();
		ImGui_ImplSDL3_Shutdown();
		ImGui::DestroyContext();
		SDL_DestroyRenderer(renderer);
		SDL_DestroyWindow(window);
		SDL_Quit();
		return status;
	}
}
