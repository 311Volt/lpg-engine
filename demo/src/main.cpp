// The game runs on lpg-engine; rendering is still plain alia, until the engine has rendering of its own.

#include <alia/core/timing.hpp>
#include <alia/events/event_queue.hpp>
#include <alia/gfx/bitmap/image_io.hpp>
#include <alia/gfx/frame.hpp>
#include <alia/gfx/gfx_device.hpp>
#include <alia/gfx/prim_buffers.hpp>
#include <alia/gfx/text/font.hpp>
#include <alia/gfx/texture.hpp>
#include <alia/os/keyboard.hpp>
#include <alia/os/terminate.hpp>
#include <alia/os/window.hpp>

#include <lpg/core/World.hpp>

#include <lpg_generated/lpg_engine_demo.types.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <format>
#include <iterator>
#include <numbers>
#include <span>
#include <stdexcept>
#include <vector>


struct Vertex
{
	alia::vec3f position;
	alia::color color;
	alia::vec2f uv;

	static constexpr auto elements() {
		return std::array<alia::vertex_element, 3>{{
			{alia::vertex_attr::position, alia::vertex_storage::float_3, offsetof(Vertex, position)},
			{alia::vertex_attr::color_attr, alia::vertex_storage::float_4, offsetof(Vertex, color)},
			{alia::vertex_attr::tex_coord, alia::vertex_storage::float_2, offsetof(Vertex, uv)},
		}};
	}
};


/* Drawn white, or in the color of the texture. */
struct TexturedVertex
{
	alia::vec3f position;
	alia::vec2f uv;

	static constexpr auto elements() {
		return std::array<alia::vertex_element, 2>{{
			{alia::vertex_attr::position, alia::vertex_storage::float_3, offsetof(TexturedVertex, position)},
			{alia::vertex_attr::tex_coord, alia::vertex_storage::float_2, offsetof(TexturedVertex, uv)},
		}};
	}
};


struct PositionVertex
{
	alia::vec3f position;

	static constexpr auto elements() {
		return std::array<alia::vertex_element, 1>{{
			{alia::vertex_attr::position, alia::vertex_storage::float_3, offsetof(PositionVertex, position)},
		}};
	}
};


template<typename TVertex>
struct Mesh
{
	std::vector<TVertex> vertices;
	std::vector<uint16_t> indices;
};


// the world's up is +z; this points down to mirror the view, which the projection then flips back
constexpr alia::vec3f ViewUp {0, 0, -1};

struct Skybox {
	alia::texture texture;
	Mesh<TexturedVertex> skyboxMesh;

	Skybox(alia::texture&& texture)
		: texture(std::move(texture))
	{
		skyboxMesh = createSkyboxMesh();
	}

	static Mesh<TexturedVertex> createSkyboxMesh()
	{
		static constexpr alia::vec3f positions[] = {
			{-1, -1, -1}, {-1, 1, -1}, {1, 1, -1}, {1, -1, -1}, // low part, clockwise
			{-1, -1, 1},  {-1, 1, 1},  {1, 1, 1},  {1, -1, 1}, // high part, clockwise
		};
		static constexpr alia::vec2f wallUV[] = {
			{0, 2}, {1, 2}, {2, 2}, {3, 2}, {4, 2},
			{0, 1}, {1, 1}, {2, 1}, {3, 1}, {4, 1}
		};
		static constexpr alia::vec2f floorCeilingUV[] {
			{1, 3}, {1, 2}, {2, 2}, {2, 3},
			{1, 0}, {1, 1}, {2, 1}, {2, 0}
		};
		static constexpr int floorCeilingIndices[] = {
			0, 1, 2, 0, 2, 3,
			4, 5, 6, 4, 6, 7
		};
		static constexpr int wallIndices[] = {
			0, 1, 5, 1, 5, 6,
			1, 2, 6, 2, 6, 7,
			2, 3, 7, 3, 7, 8,
			3, 4, 8, 4, 8, 9
		};
		// the texture is a 4x3 cross
		auto cellToUV = [](alia::vec2f cell) {
			return alia::vec2f(cell.x / 4.0f, cell.y / 3.0f);
		};

		Mesh<TexturedVertex> result;
		for(unsigned i=0; i<std::size(wallUV); i++)
			result.vertices.push_back({positions[(i%5)%4 + 4*(i/5)], cellToUV(wallUV[i])});
		for(unsigned i=0; i<std::size(floorCeilingUV); i++)
			result.vertices.push_back({positions[i], cellToUV(floorCeilingUV[i])});
		for(auto i: wallIndices) result.indices.push_back(i);
		for(auto i: floorCeilingIndices) result.indices.push_back(i + std::size(wallUV));

		return result;
	}

	void render(alia::frame& frame) 
	{
		frame.set_texture(0, texture, alia::linear_clamp);
		frame.draw_indexed<TexturedVertex>(skyboxMesh.vertices, skyboxMesh.indices);
	}
};



Mesh<Vertex> CreateTerrainMesh(const demo::Terrain& terrain, alia::vec2i textureSize)
{
	Mesh<Vertex> result;
	const int size = terrain.size;
	for(int y=0; y<size; y++) {
		for(int x=0; x<size; x++) {
			alia::vec2f pos(x, y);
			float vh = terrain.vertexHeight(x, y);
			alia::vec2f uv(pos.x * 15.0f / textureSize.x, pos.y * 15.0f / textureSize.y);
			result.vertices.push_back({{pos.x, pos.y, vh}, alia::color::gray(vh/terrain.maxHeight), uv});
			if(x < size-1 && y < size-1) {
				// Terrain::heightAt follows this triangulation
				for(auto offset: {0, 1, size, 1, size+1, size}) {
					result.indices.push_back(y*size+x+offset);
				}
			}
		}
	}

	return result;
}


/* One triangle per particle, facing the camera. */
void CollectParticleTriangles(lpg::World& world, alia::vec3f lookDirection, std::vector<PositionVertex>& result)
{
	constexpr float Size = 0.08f;
	const alia::vec3f right = lookDirection.cross(ViewUp).normalized() * Size;
	const alia::vec3f up = lookDirection.cross(right).normalized() * Size;

	const auto particles = world.queryView<demo::Particle>();
	result.clear();
	result.reserve(particles.size() * 3);
	for(const demo::Particle& particle: particles) {
		const alia::vec3f center = particle.position;
		result.push_back({center + up});
		result.push_back({center - up * 0.5f - right * 0.866f});
		result.push_back({center - up * 0.5f + right * 0.866f});
	}
}


int main()
{
	std::set_terminate(alia::terminate);

	alia::window window({1024, 768}, {.title = "LPG Engine Demo"});
	alia::gfx_device device = alia::gfx_device::create();
	auto swapchain = device.create_swapchain({
		.target = window,
		.vsync = alia::vsync_mode::disable,
		.framebuffer = {
			.depth_bits = {32},
			.float_depth = {true}
		}
	});

	alia::texture rockTexture(device, alia::load_image("data/rock.jpg"));
	Skybox skybox(alia::texture(device, alia::load_image("data/nightsky.jpg")));

	lpg::TypeRegistrar types;
	lpg::generated::register_lpg_engine_demo(types);
	lpg::World world;

	const auto terrainRef = world.spawnEntity<demo::Terrain>();
	const demo::Terrain& ground = *world.at(terrainRef);

	const auto playerRef = world.spawnEntity<demo::Player>();
	demo::Player& player = *world.at(playerRef);
	player.terrain = terrainRef;
	player.position = alia::vec3f(30, 30, ground.heightAt(30, 30));

	Mesh<Vertex> terrain = CreateTerrainMesh(ground, rockTexture.size());
	std::vector<PositionVertex> particleVertices;
	alia::vertex_buffer<Vertex> terrainVB(device, std::span<const Vertex>(terrain.vertices));
	alia::index_buffer<uint16_t> terrainIB(device, std::span<const uint16_t>(terrain.indices));

	alia::ttf_font font = alia::load_ttf_font("data/roboto.ttf", 16);
	alia::hardware_glyph_buffer glyphs(device, font);

	alia::event_queue events;
	events.register_source(&window.get_event_source());

	if(!window.set_mouse_mode(alia::mouse_mode::relative))
		throw std::runtime_error("relative mouse input is unavailable");

	alia::frame_clock clock;
	alia::fps_counter fps(0.25);
	double displayedFPS = 0;

	bool running = true;
	while(running) {
		window.poll();
		while(!events.empty()) {
			const auto event = events.pop();
			if(event.get_if<alia::window_close_event>()) {
				running = false;
			} else if(const auto* key = event.get_if<alia::window_key_down_event>()) {
				if(key->key == alia::key::escape)
					running = false;
			} else if(const auto* mouse = event.get_if<alia::mouse_relative_event>()) {
				//turn the player when we move the mouse
				world.sendMessage(player, demo::Look{
					.pitch = float(mouse->delta.y * 0.002),
					.yaw = float(mouse->delta.x * 0.002)
				});
			}
		}

		//handle keyboard input
		auto keyb = alia::get_keyboard_state();
		world.sendMessage(player, demo::PlayerInput{
			.forward = float(keyb[alia::key::W]) - float(keyb[alia::key::S]),
			.strafe = float(keyb[alia::key::D]) - float(keyb[alia::key::A]),
			.jump = keyb[alia::key::space],
			.fire = keyb[alia::key::F]
		});

		world.tick(clock.tick().delta);

		const alia::vec3f eye = player.eyePosition();
		const alia::vec3f look = player.lookDirection();
		CollectParticleTriangles(world, look, particleVertices);

		auto frame = swapchain.begin_frame();

		//clear the framebuffer (color is technically unnecessary since we have a skybox)
		frame.clear(alia::black, 1.0f);
		{
			auto scene = frame.save_state();
			auto size = frame.target_size();
			float aspect = size.y > 0 ? float(size.x) / size.y : 1.0f;
			// ViewUp points down the z axis, so the projection flips y
			// to put +z at the top of the screen
			frame.set_projection(
				device.perspective_vfov(78, aspect, 0.01f, 10000)
				* alia::transform::scale(alia::vec3f(1, -1, 1)));

			//render the skybox
			frame.set_view(alia::transform::look_at({0,0,0}, look, ViewUp));
			skybox.render(frame);

			//render the terrain
			frame.set_depth(alia::depth_test_write);
			frame.set_view(alia::transform::look_at(eye, eye + look, ViewUp));
			frame.set_texture(0, rockTexture, alia::linear_wrap);
			frame.draw_indexed(terrainVB, terrainIB);

			//render the particles
			frame.draw<PositionVertex>(particleVertices);
		}

		//render the HUD
		alia::draw_text({
			.target = frame,
			.glyphs = glyphs,
			.text = std::format("{:.0f} fps, {} particles - WASD: walk, space: jump, F: spray",
				displayedFPS, particleVertices.size() / 3),
			.texture_slot = 0,
			.position = {15, 15}
		});

		frame.present();
		if(fps.count_frame())
			displayedFPS = fps.interval().fps();
	}
}
