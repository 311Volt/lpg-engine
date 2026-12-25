// This demo will slowly move from plain alia to lpg-engine as core engine features get implemented.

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


class PerlinNoiseGenerator
{
public:
	PerlinNoiseGenerator(uint32_t seed = 0x12345678): seed(seed) {}

	float operator()(alia::vec2f pos, int octaves = 1)
	{
		octaves = std::max(1, octaves);
		float sum = 0, max = 0;
		for(int i=0; i<octaves; i++) {
			double coeff = 1.0 / (1 << i);
			max += coeff;
			sum += baseOctave(pos * (1<<i)) * coeff;
		}
		return sum / max;
	}

	float baseOctave(alia::vec2f pos)
	{
		// https://en.wikipedia.org/wiki/Perlin_noise
		alia::vec2f floorPos(std::floor(pos.x), std::floor(pos.y));
		auto interp = pos - floorPos;

		float n[4];
		for(int i=0; i<4; i++) {
			alia::vec2f ipos = floorPos + alia::vec2f(!!(i&1), !!(i&2));
			alia::vec2f gradient = randomGradient(alia::vec2i(ipos));
			alia::vec2f offset = pos - ipos;
			n[i] = gradient.x * offset.x + gradient.y * offset.y;
		}

		float ix0 = interpolate(n[0], n[1], interp.x);
		float ix1 = interpolate(n[2], n[3], interp.x);
		
		return std::clamp(interpolate(ix0, ix1, interp.y), -1.0f, 1.0f) * 0.5 + 0.5;
	}
private:
	uint32_t seed = 0x12345678;

	static float interpolate(float a, float b, float weight) 
	{
		weight = std::clamp(weight, 0.0f, 1.0f);
		return (b - a) * (3.0 - weight * 2.0) * weight * weight + a;
	}

	alia::vec2f randomGradient(alia::vec2i pos)
	{
		uint32_t a = pos.x * 89733 + pos.y * 2879327 + 0xB16B00B5;
		a = a<<13 | a>>19;
		a ^= seed;
		a *= 0xD398A93F;
		return alia::vec2f(std::cos(a), std::sin(a));
	}
};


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


struct Mesh 
{
	std::vector<Vertex> vertices;
	std::vector<uint16_t> indices;
};


struct Camera {
	alia::vec3f pos;
	alia::vec2d rot;
	constexpr static alia::vec3f Up {0,0,-1};

	alia::vec3f forward() 
	{
		return alia::vec3f(
			std::cos(rot.x) * std::cos(rot.y),
			std::cos(rot.x) * std::sin(rot.y),
			std::sin(-rot.x)
		).normalized();
	}
	
	void rotate(alia::vec2d delta) 
	{
		rot += delta;
		rot.x = std::clamp(rot.x, -1.5706, 1.5706);
		rot.y = std::fmod(rot.y, std::numbers::pi * 2.0);
	}

	alia::vec3f right() 
	{
		return forward().cross(Up).normalized();
	}

	alia::transform transform() 
	{
		return alia::transform::look_at(pos, pos+forward(), Up);
	}
};

struct Skybox {
	alia::texture texture;
	Mesh skyboxMesh;

	Skybox(alia::texture&& texture)
		: texture(std::move(texture))
	{
		skyboxMesh = createSkyboxMesh();
	}

	static Mesh createSkyboxMesh()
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

		Mesh result;
		for(unsigned i=0; i<std::size(wallUV); i++)
			result.vertices.push_back({positions[(i%5)%4 + 4*(i/5)], alia::white, cellToUV(wallUV[i])});
		for(unsigned i=0; i<std::size(floorCeilingUV); i++)
			result.vertices.push_back({positions[i], alia::white, cellToUV(floorCeilingUV[i])});
		for(auto i: wallIndices) result.indices.push_back(i);
		for(auto i: floorCeilingIndices) result.indices.push_back(i + std::size(wallUV));

		return result;
	}

	void render(alia::frame& frame) 
	{
		frame.set_texture(0, texture, alia::linear_clamp);
		frame.draw_indexed<Vertex>(skyboxMesh.vertices, skyboxMesh.indices);
	}
};



Mesh CreateTerrain(int sx, int sy, float height, alia::vec2i textureSize)
{
	Mesh result;
	PerlinNoiseGenerator perlin;
	for(int y=0; y<sy; y++) {
		for(int x=0; x<sx; x++) {
			alia::vec2f pos(x, y);
			float vh = height*perlin(pos*0.01, 8);
			alia::vec2f uv(pos.x * 15.0f / textureSize.x, pos.y * 15.0f / textureSize.y);
			result.vertices.push_back({{pos.x, pos.y, vh}, alia::color::gray(vh/height), uv});
			if(x < sx-1 && y < sy-1) {
				for(auto offset: {0, 1, sx, 1, sx+1, sx}) {
					result.indices.push_back(y*sx+x+offset);
				}
			}
		}
	}

	return result;
}


int main()
{
	std::set_terminate(alia::terminate);

	alia::window window({1024, 768}, {.title = "LPG Engine Demo"});
	alia::gfx_device device = alia::gfx_device::create();
	auto swapchain = device.create_swapchain({
		.target = window,
		.vsync = alia::vsync_mode::suggest,
		.framebuffer = {
			.depth_bits = {32},
			.float_depth = {true}
		}
	});

	alia::texture rockTexture(device, alia::load_image("data/rock.jpg"));
	Skybox skybox(alia::texture(device, alia::load_image("data/nightsky.jpg")));

	// 128x128 is within reach of 16-bit indices, which all hardware supports
	Mesh terrain = CreateTerrain(128, 128, 96, rockTexture.size());
	alia::vertex_buffer<Vertex> terrainVB(device, std::span<const Vertex>(terrain.vertices));
	alia::index_buffer<uint16_t> terrainIB(device, std::span<const uint16_t>(terrain.indices));

	Camera camera;
	camera.pos = {30, 30, 100};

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
				//rotate the camera when we move the mouse
				camera.rotate({mouse->delta.y * 0.002, mouse->delta.x * 0.002});
			}
		}

		//handle keyboard input
		float movDelta = clock.tick().delta * 30.0f;
		auto keyb = alia::get_keyboard_state();
		if(keyb[alia::key::W]) camera.pos += camera.forward() * movDelta;
		if(keyb[alia::key::S]) camera.pos -= camera.forward() * movDelta;
		if(keyb[alia::key::A]) camera.pos -= camera.right() * movDelta;
		if(keyb[alia::key::D]) camera.pos += camera.right() * movDelta;

		auto frame = swapchain.begin_frame();

		//clear the framebuffer (color is technically unnecessary since we have a skybox)
		frame.clear(alia::black, 1.0f);
		{
			auto scene = frame.save_state();
			auto size = frame.target_size();
			float aspect = size.y > 0 ? float(size.x) / size.y : 1.0f;
			// Camera::Up points down the z axis, so the projection flips y
			// to put +z at the top of the screen
			frame.set_projection(
				device.perspective_vfov(78, aspect, 0.01f, 10000)
				* alia::transform::scale(alia::vec3f(1, -1, 1)));

			//render the skybox
			frame.set_view(alia::transform::look_at({0,0,0}, camera.forward(), Camera::Up));
			skybox.render(frame);

			//render the terrain
			frame.set_depth(alia::depth_test_write);
			frame.set_view(camera.transform());
			frame.set_texture(0, rockTexture, alia::linear_wrap);
			frame.draw_indexed(terrainVB, terrainIB);
		}

		//render the HUD
		alia::draw_text({
			.target = frame,
			.glyphs = glyphs,
			.text = std::format("{:.0f} fps", displayedFPS),
			.texture_slot = 0,
			.position = {15, 15}
		});

		frame.present();
		if(fps.count_frame())
			displayedFPS = fps.interval().fps();
	}
}
