#pragma once
// Dynamic lights for default.frag: point lights + one sun. Shadows come from ShadowMaps (Shadows.h).
//
// Every frame:
//   std::vector<PointLight> lights = ...;          // the entity system fills it from the map's light entities
//   SelectLights(lights, camera.Position);          // keeps the MAX_LIGHTS that matter most
//   shadows.Update(lights, ...);                    // gives each one its shadow (may drop ones still waiting for it)
//   UploadLights(shader, lights, sun, ambient, angleScale);   // while the shader is active

#include "Engine/Renderer/shaderClass.h"

#include <glm/glm.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <algorithm>
#include <cmath>
#include <sstream>
#include <string>
#include <vector>

// must match MAX_LIGHTS in default.frag. Also the number of shadow slots in ShadowMaps
const int MAX_LIGHTS = 64;

// how the brightness drops with distance (Quake / ericw-tools "delay" key)
enum class LightFalloff : int {
	Linear       = 0,   // Quake: full at the centre, 0 at 'range'
	Inverse      = 1,   // 1/d,   'range' is the distance where it is at 'color'
	InverseSq    = 2,   // 1/d^2, same
	None         = 3,   // same brightness everywhere (up to 'range')
};

struct PointLight {
	glm::vec3    position = glm::vec3(0.0f);
	glm::vec3    color    = glm::vec3(1.0f);   // already multiplied by brightness (1 = normal, more = overbright)
	float        range    = 10.0f;             // meters. Linear: where it reaches 0. Inverse ones: the reference distance
	float        reach    = 0.0f;              // meters, where it stops for good (inverse ones never reach 0). 0 = same as range
	LightFalloff falloff  = LightFalloff::Linear;

	int shadowKey  = -1;   // who this light is, so its shadow can be reused next frame. -1 = casts no shadows
	int shadowSlot = -1;   // filled in by ShadowMaps::Update. -1 = no shadow

	float Reach() const { return reach > 0.0f ? reach : range; }
};

// Quake's (ericw-tools) sun: lights everything from one direction, as if from very far away
struct SunLight {
	bool      enabled   = false;
	glm::vec3 direction = glm::vec3(0.0f, -1.0f, 0.0f);   // the way the light TRAVELS (down = (0,-1,0))
	glm::vec3 color     = glm::vec3(1.0f);                // brightness already in it
};

// "1 0.5 0" or "255 128 0" both work (anything above 1 means the 0-255 kind)
inline glm::vec3 ParseColor(const std::string& text, glm::vec3 def = glm::vec3(1.0f)) {
	std::istringstream in(text);
	glm::vec3 c(1.0f);
	if (!(in >> c.x >> c.y >> c.z)) return def;
	if (c.x > 1.0f || c.y > 1.0f || c.z > 1.0f) c /= 255.0f;
	return c;
}

// too many lights: keep the ones whose sphere is closest to the camera (nearest first)
inline void SelectLights(std::vector<PointLight>& lights, const glm::vec3& camPos) {
	auto closer = [&](const PointLight& a, const PointLight& b) {
		return glm::distance(a.position, camPos) - a.Reach() < glm::distance(b.position, camPos) - b.Reach();
	};
	if ((int)lights.size() > MAX_LIGHTS) {
		std::partial_sort(lights.begin(), lights.begin() + MAX_LIGHTS, lights.end(), closer);
		lights.resize(MAX_LIGHTS);
	}
	else std::sort(lights.begin(), lights.end(), closer);
}

// ambient:    light everything gets, even in the dark (0..1)
// angleScale: Quake's "_anglescale". 0 = the angle of the surface does not matter, 1 = plain lambert. Quake used 0.5
inline void UploadLights(Shader& shader, const std::vector<PointLight>& lights, const SunLight& sun, float ambient, float angleScale) {
	int n = std::min((int)lights.size(), MAX_LIGHTS);
	std::vector<glm::vec3> pos(n), col(n);
	std::vector<float>     range(n), reach(n);
	std::vector<int>       fall(n), slot(n);
	for (int i = 0; i < n; i++) {
		pos[i]   = lights[i].position;
		col[i]   = lights[i].color;
		range[i] = std::max(lights[i].range, 0.001f);
		reach[i] = std::max(lights[i].Reach(), 0.001f);
		fall[i]  = (int)lights[i].falloff;
		slot[i]  = lights[i].shadowSlot;
	}

	glUniform1i(glGetUniformLocation(shader.ID, "numLights"), n);
	glUniform1f(glGetUniformLocation(shader.ID, "ambient"), ambient);
	glUniform1f(glGetUniformLocation(shader.ID, "angleScale"), angleScale);

	glUniform1i(glGetUniformLocation(shader.ID, "sunOn"), sun.enabled);
	glm::vec3 toSun = -glm::normalize(sun.direction);
	glUniform3fv(glGetUniformLocation(shader.ID, "sunToLight"), 1, glm::value_ptr(toSun));
	glUniform3fv(glGetUniformLocation(shader.ID, "sunColor"), 1, glm::value_ptr(sun.color));

	if (n == 0) return;
	glUniform3fv(glGetUniformLocation(shader.ID, "lightPos"),     n, glm::value_ptr(pos[0]));
	glUniform3fv(glGetUniformLocation(shader.ID, "lightColor"),   n, glm::value_ptr(col[0]));
	glUniform1fv(glGetUniformLocation(shader.ID, "lightRange"),   n, range.data());
	glUniform1fv(glGetUniformLocation(shader.ID, "lightReach"),   n, reach.data());
	glUniform1iv(glGetUniformLocation(shader.ID, "lightFalloff"), n, fall.data());
	glUniform1iv(glGetUniformLocation(shader.ID, "lightShadow"),  n, slot.data());
}
