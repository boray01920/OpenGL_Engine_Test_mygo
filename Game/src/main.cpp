#include "Engine/Renderer/Model.h"
#include "Engine/Animation/Animation.h"
#include "Engine/Animation/Animator.h"
#include "Engine/Physics/Physics.h"
#include "Player.h"
#include "Engine/Renderer/Primitives.h"
#include "Engine/World/Level.h"
#include "WeaponDefs.h"
#include "GameEntities.h"
#include "Engine/Audio/Audio.h"
#include "Engine/Renderer/UI.h"
#include "Engine/Renderer/Shadows.h"
#include "Engine/Renderer/Console.h"

#define PI 3.1415926535897

const unsigned int width = 1280;
const unsigned int height = 720;

const float PLAYER_SCALE = 2.0f;
// Anything farther than FAR_PLANE is not drawn, kinda like render distance
// it IS render distance dumbass
const float NEAR_PLANE = 0.05f * PLAYER_SCALE; 
const float FAR_PLANE  = 5000.0f;


int main(int argc, char** argv) {

	Log::Init(argc, argv);   // bin/elephant.log + crash handlers
	// Run with -developer for the chatty stuff
	glfwSetErrorCallback([](int code, const char* text) { Log::Error("GLFW", text, " (code ", code, ")"); });
	glfwInit();

	// GLFW version, 3.3
	glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
	glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
	glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);

	GLFWwindow* window = glfwCreateWindow(width, height, "Quake Pro", NULL, NULL);
	if (window == NULL) {
		Log::Error("Main", "failed to create the GLFW window");
		glfwTerminate();
		Log::Shutdown();
		return -1;
	}

	glfwMakeContextCurrent(window);
	gladLoadGL();
// gets the GPU / computer information for evil purposes
	Log::Info("GL", (const char*)glGetString(GL_RENDERER), ", OpenGL ", (const char*)glGetString(GL_VERSION));

	glViewport(0, 0, width, height); // x:0, y:0 to x:800, y:800

	Shader shaderProgram(Paths::Shader("default.vert").c_str(), Paths::Shader("default.frag").c_str());
	Shader lightShader(Paths::Shader("light.vert").c_str(), Paths::Shader("light.frag").c_str());

	// the old single light. Only used when the map has no light entities, so maps without lights still look the same
	PointLight fallbackLight;
	fallbackLight.position = glm::vec3(2.0f, 10.0f, 2.0f);
	fallbackLight.color = glm::vec3(1.0f);
	fallbackLight.range = 1e6f;
	fallbackLight.falloff = LightFalloff::None;
	std::vector<PointLight> frameLights;

	shaderProgram.Activate();

	glEnable(GL_DEPTH_TEST);
	
	for (int i = 0; i < 100; i++) {
		glUniformMatrix4fv(glGetUniformLocation(shaderProgram.ID, ("finalBonesMatrices[" + std::to_string(i) + "]").c_str()),
			1, GL_FALSE, glm::value_ptr(glm::mat4(1.0f)));
	}

	Camera camera(width, height, glm::vec3(0.0f, 0.0f, 2.0f));
	camera.movementEnabled = false;

						// ---------------- level ---------------- //
	// Quake units (32 units = 1 m). 
	// floor slab top is at y=176 -> 5.5 m, so shift down to put it at y=0.
	Level level;
	const int levelNumber = 99;                       //assets/maps/map_99/
	const glm::vec3 levelOffset(0.0f, -5.5f, 0.0f);
	const float levelScale = 1.0f / 32.0f;
	level.LoadLevel(levelNumber, levelOffset, levelScale);   // loads the .obj and its .rules (edit the text file to change object types, no rebuild needed))

						// ---------------- entities ---------------- //
	// The entities come from the .map
	// Save it next to the .obj: assets/maps/map_<number>/<anything>.map
	// This must run BEFORE BuildPhysics: brush entities (triggers...) change what their level objects are.
	EntitySystem ents;
	RegisterGameEntities(ents, PLAYER_SCALE);
	ents.WriteFGD((Paths::Root() / "assets" / "elephant.fgd").generic_string());   // see GameEntities.h
	std::string mapFile = Paths::MapFile(levelNumber, ".map");
	if (!mapFile.empty()) ents.LoadMap(mapFile, level, levelOffset, levelScale);
	else Log::Warn("Entities", "no .map file in map_", levelNumber, ", no entities (using the hardcoded spawn point)");
	level.PrintObjects();   // developer mode only

	PhysicsWorld world;
	level.BuildPhysics(world);

						// ---------------- lighting ---------------- //
// The sun comes from worldspawn (_sunlight...)
	ShadowMaps shadows;
	shadows.Init();
	auto drawCasters = [&](Shader& s, Camera& c) { level.DrawShadowCasters(s, c); };
	SunLight sun = ents.GetSun();
	glm::vec3 levelMin, levelMax;
	if (sun.enabled && level.VisibleBounds(levelMin, levelMax)) shadows.BakeSun(sun, levelMin, levelMax, drawCasters);
	bool firstLightFrame = true;


						// ---------------- player start ---------------- //	
	glm::vec3 spawnPoint(0.0f, -5.1f, -10.0f);
	camera.Orientation = glm::vec3(0.0f, 0.0f, -1.0f);
	if (Entity* start = ents.FindByClass("info_player_start")) {
		spawnPoint = start->origin - glm::vec3(0.0f, start->half.y, 0.0f);   // entity origin is the centre of its box, we want the feet
		camera.Orientation = start->Forward();
	}
	Player player(spawnPoint, PLAYER_SCALE);

						// ---------------- weapons ---------------- //
	WeaponSystem weapons;
	RegisterWeapons(weapons);
	GiveStartingLoadout(weapons);
	weapons.worldScale = PLAYER_SCALE;
	weapons.BindScroll(window);   // mouse wheel

						// ---------------- audio ---------------- //
	Audio audio;
	for (const WeaponDef& d : weapons.defs) audio.Preload(d.fireSound);
	weapons.onFire = [&](const WeaponDef& d) { audio.Play(d.fireSound, d.fireSoundVolume, d.fireSoundMax); };
	audio.PlayMusic("music/kessoku.mp3");   // drop a file in assets/sounds/music/ and uncomment
	ImpactMarkers impacts;
	weapons.onImpact = [&](const Impact& i) { impacts.Add(i); ents.OnImpact(i); };   // shots hurt whatever entity they hit
	weapons.traceEntities = [&](const glm::vec3& o, const glm::vec3& d, RayHit& h) { ents.TraceEntities(o, d, h); };

	// the entity system
	ents.player = &player; ents.physics = &world; ents.level = &level; ents.camera = &camera; ents.weapons = &weapons;
	ents.onSound = [&](const std::string& file, float vol) { audio.Play(file, vol); };
	if (ents.worldFields.count("music")) audio.PlayMusic(ents.worldFields["music"]);   // worldspawn "music" key

						// ---------------- ui ---------------- //
	UI ui;
	ui.Init(width, height); //initialize ui system for the dedicated window size
	ui.menuCursor = ui.LoadImage((Paths::Root() / "assets" / "ui" / "nina.png").generic_string());   // texture next to the hovered menu entry
	ents.onMessage = [&](const std::string& text) { ui.Notify(text, 2.5f, UI::Yellow); };

	enum class GameState { MainMenu, Playing, Paused };
	GameState state = GameState::MainMenu;
	int menuSelected = 0;
	float fps = 0.0f;

	float lastFrame = 0.0f;
	float fov = 60.0f;

						// ---------------- console ---------------- //
//see console.h
	Console console;
	console.Init(window);
	console.Var("fov", &fov, "field of view in degrees");
	console.Var("sensitivity", &camera.sensitivity, "mouse look speed");
	console.Command("god", "toggle invulnerability", [&](const Console::Args&) {
		player.godMode = !player.godMode;
		Log::Print("godmode ", player.godMode ? "ON" : "OFF");
	});
	console.Command("noclip", "toggle flying through walls", [&](const Console::Args&) {
		player.noclip = !player.noclip;
		Log::Print("noclip ", player.noclip ? "ON" : "OFF");
	});
	console.Command("kill", "suicide, restarts the level", [&](const Console::Args&) { player.health = 0.0f; });
	console.Command("give", "give all | weapons | ammo | health (Quake's impulse 9 = give all)", [&](const Console::Args& a) {
		std::string what = a.size() > 1 ? a[1] : "all";
		bool all = what == "all";
		if (!all && what != "weapons" && what != "ammo" && what != "health") { Log::Print("usage: give all | weapons | ammo | health"); return; }
		if (all || what == "weapons") for (const WeaponDef& d : weapons.defs) weapons.Give(d.id);
		if (all || what == "ammo")    for (int t = 0; t < AMMO_COUNT; t++) weapons.ammo[t] = weapons.maxAmmo[t];
		if (all || what == "health")  player.health = player.maxHealth;
		Log::Print("gave ", what);
	});

	Log::Info("Main", "startup done, entering the main loop");
	while (!glfwWindowShouldClose(window)) {
		Log::NextFrame();   // log lines say which frame they came from

		glClearColor(0.54f, 0.84f, 0.89f, 1.0f); //sky color rgb(139, 215, 228) // It is not a skybox though
		glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);


		float currentFrame = (float)glfwGetTime();
		float deltaTime = currentFrame - lastFrame;
		lastFrame = currentFrame;
		deltaTime = std::min(deltaTime, 0.05f);

		ui.blockInput = console.open;   // menus ignore keys while typing in the console
		ui.Begin(window, deltaTime);
		fps = glm::mix(fps, 1.0f / std::max(deltaTime, 0.0001f), 0.05f);

		if (ui.KeyPressed(GLFW_KEY_ESCAPE) && !console.escapeUsed) {
			if (state == GameState::Playing)     state = GameState::Paused;
			else if (state == GameState::Paused) state = GameState::Playing;
		}
		console.escapeUsed = false;

		// ---- input + physics ---- //
		if (state == GameState::Playing && !console.open) {
			camera.Inputs(window);   // mouse look only
			player.Update(window, camera, world, deltaTime);
			weapons.Update(window, camera, world, deltaTime);   // after the player so the camera is in its final position
			ents.Update(deltaTime);                             // after the weapons so this frame's shots already landed
			impacts.Update(deltaTime);
		}

		// dead: Quake reloads the level. Same here, entities respawn and you start over.
		// Outside the block above so "kill" in the console works right away.
		if (state == GameState::Playing) {
			if (player.health <= 0.0f) {
				Log::Info("Game", "player died, restarting the level");
				ents.Restart();
				player.health = player.maxHealth;
				player.Teleport(spawnPoint);
				camera.Orientation = (ents.FindByClass("info_player_start")) ? ents.FindByClass("info_player_start")->Forward() : glm::vec3(0.0f, 0.0f, -1.0f);
				GiveStartingLoadout(weapons);
				ui.Notify("you died", 2.0f, UI::Red);
			}
		}

		shaderProgram.Activate();
		
		camera.updateMatrix(fov, NEAR_PLANE, FAR_PLANE);   // fov: console variable

		// ---- light entities---- //
		frameLights.clear();
		if (ents.CollectLights(frameLights) > 0 || sun.enabled) {
			SelectLights(frameLights, camera.Position);
			// new shadows cost 6 level draws each: all at once on the first frame, then a few per frame
			shadows.Update(frameLights, drawCasters, firstLightFrame ? MAX_LIGHTS : 6);
			firstLightFrame = false;
			shaderProgram.Activate();
			float ambient = ents.WorldF("_minlight", 25.0f) / 255.0f;
			float angleScale = ents.WorldF("_anglescale", 0.5f);
			UploadLights(shaderProgram, frameLights, sun, ambient, angleScale);
		}
		else UploadLights(shaderProgram, { fallbackLight }, SunLight(), 0.20f, 1.0f);   // 0.20 ambient + plain lambert, like before
		shadows.Bind(shaderProgram);

		level.Draw(shaderProgram, camera);
		ents.Draw(shaderProgram, camera);
		impacts.Draw(shaderProgram, camera);
		weapons.DrawViewModel(shaderProgram, camera);   // last clears depth so it draws over everything

		// ---------------- UI draw last---------------- //
		if (state == GameState::Playing) {
			// crosshair
			ui.TextCentered(width / 2, height / 2 - 12, "+", 3, UI::White);

			// ammo / weapon, bottom right
			const WeaponDef& wd = weapons.Current();
			ui.TextRight(width - 30, height - 100, wd.name, 4, UI::Orange);
			if (wd.ammoType != AMMO_NONE)
				ui.TextF(width - 30 - ui.TextWidth("000", 5), height - 60, 5, UI::Yellow, "%3d", weapons.ammo[wd.ammoType]);

			ui.TextRight(width - 20, 20, std::to_string((int)fps) + " FPS", 2, UI::Gray);

			// health bottom left, kills top left
			ui.TextF(30, height - 60, 5, player.health > 25.0f ? UI::White : UI::Red, "%3d", (int)std::ceil(std::max(0.0f, player.health)));
			//if (ents.monsters > 0) ui.TextF(20, 20, 2, UI::Gray, "KILLS %d/%d", ents.kills, ents.monsters);
			if (ents.hurtFlash > 0.0f) ui.Rect(0, 0, (float)width, (float)height, glm::vec4(0.8f, 0.0f, 0.0f, std::min(0.4f, ents.hurtFlash)));
		}
		else {

			if (state == GameState::MainMenu) {
				int pick = ui.Menu("BIG NAME", { "  Play  ", "Options", "  Quit  " }, menuSelected);
				if (pick == 0) state = GameState::Playing;
				if (pick == 1) ui.Notify("lorem ipsum", 2.0f, UI::Yellow);
				 //am i fucking schizophrenic why is there a green triangle in the editor
				if (pick == 2) glfwSetWindowShouldClose(window, GLFW_TRUE);
				ui.TextCentered(width / 2, height - 60, "lorem ipsum", 2, UI::Gray);
			}
			else {
				int pick = ui.Menu("pause", { "Resume", "Main Menu", "Quit" }, menuSelected);
				if (pick == 0) state = GameState::Playing;
				if (pick == 1) { state = GameState::MainMenu; menuSelected = 0; }
				if (pick == 2) glfwSetWindowShouldClose(window, GLFW_TRUE);
			}
		}
		console.Draw(ui, deltaTime);   // over everything else
		ui.End();

		glfwSwapBuffers(window);
		glfwPollEvents();
	}


	ui.Delete();
	shadows.Delete();
	shaderProgram.Delete();


	glfwDestroyWindow(window);
	glfwTerminate();
	Log::Shutdown();   // totals + hidden repeat counts
	return 0;

}

//to defy