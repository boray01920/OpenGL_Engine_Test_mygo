#pragma once
// Shadow maps for Lights.h.
//
//   Point lights: every light gets a "slot" in one big depth texture (the atlas). A slot is 6 tiles, one per cube
//   face (+X -X +Y -Y +Z -Z), 3 wide and 2 high. Each tile stores the distance from the light / its reach.
//   A slot is rendered once and kept while the light stays on screen: the level does not move, so the shadow
//   does not change. Only new lights (or ones that moved) cost anything.
//
//   Sun: one orthographic depth map over the whole level, rendered once (BakeSun).
//
// Only what drawCasters draws casts shadows (main passes the level). Monsters / the player do not
//
// The face layout (which way each tile looks) is written twice: FaceBasis here and PointShadow in default.frag.

#include "Engine/Renderer/Lights.h"
#include "Engine/Renderer/Camera.h"
#include "Engine/Core/Paths.h"

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <functional>
#include <iostream>
#include <memory>
#include <vector>

class ShadowMaps {
public:
	// atlas: SLOTS_X x SLOTS_Y slots, each 3x2 tiles of TILE texels. 8x8 slots of 256 = 6144x4096, 16 bit depth (48 MB)
	static const int TILE    = 256;
	static const int SLOTS_X = 8;
	static const int SLOTS_Y = MAX_LIGHTS / SLOTS_X;
	static const int SUN_SIZE = 4096;                 // sun map, 4096x4096 24 bit (64 MB)

	// texture units the maps sit on (Mesh::Draw uses the low ones for material textures)
	static const int ATLAS_UNIT = 14;
	static const int SUN_UNIT   = 15;

	// draws everything that casts shadows with the given shader / camera (camMatrix = the light's view)
	using DrawFn = std::function<void(Shader& shader, Camera& camera)>;

	void Init() {
		shader = std::make_unique<Shader>(Paths::Shader("shadow.vert").c_str(), Paths::Shader("shadow.frag").c_str());

		atlasW = SLOTS_X * 3 * TILE;
		atlasH = SLOTS_Y * 2 * TILE;
		atlasTex = MakeDepthTexture(atlasW, atlasH, GL_DEPTH_COMPONENT16);
		atlasFbo = MakeFbo(atlasTex);
		ClearDepth(atlasFbo, 0, 0, atlasW, atlasH);

		sunTex = MakeDepthTexture(SUN_SIZE, SUN_SIZE, GL_DEPTH_COMPONENT24);
		sunFbo = MakeFbo(sunTex);
		ClearDepth(sunFbo, 0, 0, SUN_SIZE, SUN_SIZE);

		slots.assign(MAX_LIGHTS, Slot());
	}

	// The sun's view covers 'mn'..'mx' (the level's bounds). Call again if the sun or the level changes.
	void BakeSun(const SunLight& sun, glm::vec3 mn, glm::vec3 mx, const DrawFn& drawCasters) {
		hasSun = sun.enabled;
		if (!sun.enabled) return;
		glm::vec3 centre = (mn + mx) * 0.5f;
		float r = std::max(glm::length(mx - mn) * 0.5f, 1.0f);   // a sphere around the level: any sun angle fits
		glm::vec3 dir = glm::normalize(sun.direction);
		glm::vec3 up = std::fabs(dir.y) > 0.99f ? glm::vec3(0.0f, 0.0f, 1.0f) : glm::vec3(0.0f, 1.0f, 0.0f);
		glm::mat4 view = glm::lookAt(centre - dir * r * 2.0f, centre, up);
		glm::mat4 proj = glm::ortho(-r, r, -r, r, r * 0.5f, r * 3.5f);
		sunMatrix = proj * view;
		sunTexelWorld = 2.0f * r / SUN_SIZE;
		sunBias = sunTexelWorld / (r * 3.0f);   // one texel, in depth units

		Begin(sunFbo);
		glViewport(0, 0, SUN_SIZE, SUN_SIZE);
		glClear(GL_DEPTH_BUFFER_BIT);
		Pass(sunMatrix, glm::vec3(0.0f), 1.0f, false, drawCasters);
		End();
		Log::Info("Shadows", "sun baked (", (int)(r * 2.0f), " m across, ", sunTexelWorld * 100.0f, " cm per texel)");
	}

	// Gives every light its shadow slot (light.shadowSlot). Lights that cast shadows but have none yet are taken
	// OUT of the list for now (better a light that pops in than one that shines through walls).
	// maxNew: how many new shadows may be rendered this frame (6 level draws each). Moved lights are always redone.
	void Update(std::vector<PointLight>& lights, const DrawFn& drawCasters, int maxNew) {
		frame++;
		// lights that already have a slot keep it
		for (PointLight& l : lights) {
			l.shadowSlot = -1;
			if (l.shadowKey < 0) continue;
			for (int s = 0; s < MAX_LIGHTS; s++) {
				if (slots[s].key != l.shadowKey) continue;
				l.shadowSlot = s;
				slots[s].used = frame;
				break;
			}
		}
		// render what is missing
		int rendered = 0;
		std::vector<PointLight> kept;
		kept.reserve(lights.size());
		for (PointLight& l : lights) {
			if (l.shadowKey < 0) { kept.push_back(l); continue; }   // no shadows wanted
			if (l.shadowSlot >= 0) {
				Slot& s = slots[l.shadowSlot];
				if (s.pos != l.position || s.reach != l.Reach()) RenderSlot(l.shadowSlot, l, drawCasters);   // it moved
				kept.push_back(l);
				continue;
			}
			if (rendered >= maxNew) continue;                       // next frame
			int s = FreeSlot();
			if (s < 0) continue;
			l.shadowSlot = s;
			slots[s].key = l.shadowKey;
			slots[s].used = frame;
			RenderSlot(s, l, drawCasters);
			rendered++;
			kept.push_back(l);
		}
		lights.swap(kept);
	}

	// Forget every point shadow -> (the level changed)
	void Invalidate() { slots.assign(MAX_LIGHTS, Slot()); }

	// Binds the maps for the main shader
	// Call while it is active, every frame
	void Bind(Shader& main) {
		glActiveTexture(GL_TEXTURE0 + ATLAS_UNIT);
		glBindTexture(GL_TEXTURE_2D, atlasTex);
		glActiveTexture(GL_TEXTURE0 + SUN_UNIT);
		glBindTexture(GL_TEXTURE_2D, sunTex);
		glActiveTexture(GL_TEXTURE0);

		glUniform1i(glGetUniformLocation(main.ID, "shadowAtlas"), ATLAS_UNIT);
		glUniform2f(glGetUniformLocation(main.ID, "shadowTile"), (float)TILE / atlasW, (float)TILE / atlasH);
		glUniform1f(glGetUniformLocation(main.ID, "shadowTileTexels"), (float)TILE);
		glUniform1i(glGetUniformLocation(main.ID, "shadowSlotsX"), SLOTS_X);

		glUniform1i(glGetUniformLocation(main.ID, "sunShadowMap"), SUN_UNIT);
		glUniform1i(glGetUniformLocation(main.ID, "sunShadowOn"), hasSun);
		glUniformMatrix4fv(glGetUniformLocation(main.ID, "sunMatrix"), 1, GL_FALSE, glm::value_ptr(sunMatrix));
		glUniform1f(glGetUniformLocation(main.ID, "sunTexelWorld"), sunTexelWorld);
		glUniform1f(glGetUniformLocation(main.ID, "sunBias"), sunBias);
	}

	void Delete() {
		glDeleteFramebuffers(1, &atlasFbo); glDeleteTextures(1, &atlasTex);
		glDeleteFramebuffers(1, &sunFbo);   glDeleteTextures(1, &sunTex);
		if (shader) shader->Delete();
	}

	// which way tile 'face' looks: +X -X +Y -Y +Z -Z. Same as PointShadow in default.frag
	static void FaceBasis(int face, glm::vec3& forward, glm::vec3& up) {
		static const glm::vec3 f[6] = { {1,0,0}, {-1,0,0}, {0,1,0}, {0,-1,0}, {0,0,1}, {0,0,-1} };
		forward = f[face];
		up = (face == 2 || face == 3) ? glm::vec3(0.0f, 0.0f, 1.0f) : glm::vec3(0.0f, 1.0f, 0.0f);
	}

private:
	struct Slot {
		int key = -1;                  // PointLight::shadowKey of the light in it, -1 = free
		long long used = -1;           // last frame a light used it
		glm::vec3 pos = glm::vec3(1e30f);
		float reach = -1.0f;
	};

	std::unique_ptr<Shader> shader;
	GLuint atlasTex = 0, atlasFbo = 0, sunTex = 0, sunFbo = 0;
	int atlasW = 0, atlasH = 0;
	std::vector<Slot> slots;
	long long frame = 0;

	bool hasSun = false;
	glm::mat4 sunMatrix = glm::mat4(1.0f);
	float sunTexelWorld = 0.1f, sunBias = 0.001f;

	GLint savedViewport[4] = { 0, 0, 0, 0 };

	static GLuint MakeDepthTexture(int w, int h, GLenum format) {
		GLuint t;
		glGenTextures(1, &t);
		glBindTexture(GL_TEXTURE_2D, t);
		glTexImage2D(GL_TEXTURE_2D, 0, format, w, h, 0, GL_DEPTH_COMPONENT, GL_FLOAT, nullptr);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);   // LINEAR + compare = free 2x2 smoothing
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_FUNC, GL_LEQUAL);
		glBindTexture(GL_TEXTURE_2D, 0);
		return t;
	}

	static GLuint MakeFbo(GLuint depthTex) {
		GLuint f;
		glGenFramebuffers(1, &f);
		glBindFramebuffer(GL_FRAMEBUFFER, f);
		glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, depthTex, 0);
		glDrawBuffer(GL_NONE);   // depth only
		glReadBuffer(GL_NONE);
		if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) Log::Error("Shadows", "framebuffer is not complete");
		glBindFramebuffer(GL_FRAMEBUFFER, 0);
		return f;
	}

	void ClearDepth(GLuint fbo, int x, int y, int w, int h) {
		Begin(fbo);
		glEnable(GL_SCISSOR_TEST);
		glScissor(x, y, w, h);
		glClear(GL_DEPTH_BUFFER_BIT);
		glDisable(GL_SCISSOR_TEST);
		End();
	}

	void Begin(GLuint fbo) {
		glGetIntegerv(GL_VIEWPORT, savedViewport);
		glBindFramebuffer(GL_FRAMEBUFFER, fbo);
		glDepthMask(GL_TRUE);
		glCullFace(GL_FRONT);   // store the back faces: lit surfaces never shadow themselves (no acne)
	}
	void End() {
		glCullFace(GL_BACK);
		glBindFramebuffer(GL_FRAMEBUFFER, 0);
		glViewport(savedViewport[0], savedViewport[1], savedViewport[2], savedViewport[3]);
	}

	// one draw of the casters. linear = store distance / far (point lights), else normal depth (sun)
	void Pass(const glm::mat4& viewProj, glm::vec3 lightPos, float far, bool linear, const DrawFn& drawCasters) {
		shader->Activate();
		glUniform3fv(glGetUniformLocation(shader->ID, "shadowLightPos"), 1, glm::value_ptr(lightPos));
		glUniform1f(glGetUniformLocation(shader->ID, "shadowFar"), far);
		glUniform1i(glGetUniformLocation(shader->ID, "shadowLinear"), linear);
		Camera cam(1, 1, lightPos);
		cam.cameraMatrix = viewProj;
		drawCasters(*shader, cam);
	}

	void RenderSlot(int s, const PointLight& l, const DrawFn& drawCasters) {
		Slot& slot = slots[s];
		slot.pos = l.position;
		slot.reach = l.Reach();

		int sx = (s % SLOTS_X) * 3 * TILE, sy = (s / SLOTS_X) * 2 * TILE;
		Begin(atlasFbo);
		glEnable(GL_SCISSOR_TEST);
		glScissor(sx, sy, 3 * TILE, 2 * TILE);
		glClear(GL_DEPTH_BUFFER_BIT);
		glm::mat4 proj = glm::perspective(glm::radians(90.0f), 1.0f, 0.02f, l.Reach());
		for (int face = 0; face < 6; face++) {
			glm::vec3 f, up;
			FaceBasis(face, f, up);
			int tx = sx + (face % 3) * TILE, ty = sy + (face / 3) * TILE;
			glViewport(tx, ty, TILE, TILE);
			glScissor(tx, ty, TILE, TILE);
			Pass(proj * glm::lookAt(l.position, l.position + f, up), l.position, l.Reach(), true, drawCasters);
		}
		glDisable(GL_SCISSOR_TEST);
		End();
	}

	// a free slot, or the one unused for the longest time (never one in use this frame)
	int FreeSlot() {
		int best = -1;
		for (int s = 0; s < MAX_LIGHTS; s++) {
			if (slots[s].key < 0) return s;
			if (slots[s].used < frame && (best < 0 || slots[s].used < slots[best].used)) best = s;
		}
		return best;
	}
};
