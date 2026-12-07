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

#define PI 3.1415926535897

const unsigned int width = 1280;
const unsigned int height = 720;

const float PLAYER_SCALE = 2.0f;
// Anything farther than FAR_PLANE is not drawn, kinda like render distance
// it IS render distance dumbass
const float NEAR_PLANE = 0.05f * PLAYER_SCALE; 
const float FAR_PLANE  = 5000.0f;


int main() {

	glfwInit();

	// GLFW version, 3.3
	glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
	glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
	glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);

	GLFWwindow* window = glfwCreateWindow(width, height, "Quake Pro", NULL, NULL);
	if (window == NULL) {
		std::cout << "Failed to create GLFW window" << std::endl;
		glfwTerminate();
		return -1;
	}

	glfwMakeContextCurrent(window); 
	gladLoadGL(); 

	glViewport(0, 0, width, height); // x:0, y:0 to x:800, y:800

	Shader shaderProgram(Paths::Shader("default.vert").c_str(), Paths::Shader("default.frag").c_str());
	Shader lightShader(Paths::Shader("light.vert").c_str(), Paths::Shader("light.frag").c_str());

	glm::vec3 lightPos = glm::vec3(2.0f, 10.0f, 2.0f);
	glm::vec4 lightColor = glm::vec4(1.0f, 1.0f, 1.0f, 1.0f);
	glm::mat4 lightModel = glm::translate(glm::mat4(1.0f), lightPos);

	shaderProgram.Activate();
	glUniform4f(glGetUniformLocation(shaderProgram.ID, "lightColor"), lightColor.x, lightColor.y, lightColor.z, lightColor.w);
	glUniform3f(glGetUniformLocation(shaderProgram.ID, "lightPos"), lightPos.x, lightPos.y, lightPos.z);

	glEnable(GL_DEPTH_TEST);
	
	for (int i = 0; i < 100; i++) {
		glUniformMatrix4fv(glGetUniformLocation(shaderProgram.ID, ("finalBonesMatrices[" + std::to_string(i) + "]").c_str()),
			1, GL_FALSE, glm::value_ptr(glm::mat4(1.0f)));
	}

	Camera camera(width, height, glm::vec3(0.0f, 0.0f, 2.0f));
	camera.movementEnabled = false;

						// ---------------- level ---------------- //
	// maptest.obj 
	// Quake units (32 units = 1 m). 
	// floor slab top is at y=176 -> 5.5 m, so shift down to put it at y=0.
	Level level;
	const int levelNumber = 99;                       //assets/maps/map_99/
	const glm::vec3 levelOffset(0.0f, -5.5f, 0.0f);
	const float levelScale = 1.0f / 32.0f;
	level.LoadLevel(levelNumber, levelOffset, levelScale);   // loads the .obj and its .rules (edit the text file to change object types, no rebuild needed))

						// ---------------- entities ---------------- //
	// The entities come from the .map file TrenchBroom saves (the .obj export has no point entities).
	// Save it next to the .obj: assets/maps/map_<number>/<anything>.map
	// This must run BEFORE BuildPhysics: brush entities (triggers...) change what their level objects are.
	EntitySystem ents;
	RegisterGameEntities(ents, PLAYER_SCALE);
	ents.WriteFGD((Paths::Root() / "assets" / "elephant.fgd").generic_string());   // load this in TrenchBroom, see GameEntities.h
	std::string mapFile = Paths::MapFile(levelNumber, ".map");
	if (!mapFile.empty()) ents.LoadMap(mapFile, level, levelOffset, levelScale);
	else std::cout << "Entities: no .map file in map_" << levelNumber << ", no entities (using the hardcoded spawn point)" << std::endl;
	level.PrintObjects();

	PhysicsWorld world;
	level.BuildPhysics(world);

						// ------- Harcoded data for spawning the player ------- //
	// 
	// y = -6.0 is the perfect for spawning on the ground at y:0 value of trenchbroom
	// I keep it at -5.1 so you can feel the spawning jump but anything above this should instantly spawn the player with no visible effect
	// Every level will use this spawnpoint and the maps will be made accordingly to this spawnpoint...
	// That is until i figure out entities in trenchbroom
	// Now the map can say it: an info_player_start entity overrides this, the hardcoded point is only the fallback.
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

	// the entity system needs to reach the game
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

	while (!glfwWindowShouldClose(window)) {

		glClearColor(0.54f, 0.84f, 0.89f, 1.0f); //sky color rgb(139, 215, 228)
		glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);


		float currentFrame = (float)glfwGetTime();
		float deltaTime = currentFrame - lastFrame;
		lastFrame = currentFrame;
		deltaTime = std::min(deltaTime, 0.05f);

		ui.Begin(window, deltaTime);
		fps = glm::mix(fps, 1.0f / std::max(deltaTime, 0.0001f), 0.05f);

		if (ui.KeyPressed(GLFW_KEY_ESCAPE)) {
			if (state == GameState::Playing)     state = GameState::Paused;
			else if (state == GameState::Paused) state = GameState::Playing;
		}

		// ---- input + physics (frozen while a menu is up) ---- //
		if (state == GameState::Playing) {
			camera.Inputs(window);   // mouse look only
			player.Update(window, camera, world, deltaTime);
			weapons.Update(window, camera, world, deltaTime);   // after the player so the camera is in its final position
			ents.Update(deltaTime);                             // after the weapons so this frame's shots already landed
			impacts.Update(deltaTime);

			// dead: Quake reloads the level. Same here, entities respawn and you start over.
			if (player.health <= 0.0f) {
				ents.Restart();
				player.health = player.maxHealth;
				player.Teleport(spawnPoint);
				camera.Orientation = (ents.FindByClass("info_player_start")) ? ents.FindByClass("info_player_start")->Forward() : glm::vec3(0.0f, 0.0f, -1.0f);
				GiveStartingLoadout(weapons);
				ui.Notify("you died", 2.0f, UI::Red);
			}
		}

		shaderProgram.Activate();
		
		camera.updateMatrix(60.0f, NEAR_PLANE, FAR_PLANE);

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
		ui.End();

		glfwSwapBuffers(window);
		glfwPollEvents();
	}


	ui.Delete();
	shaderProgram.Delete();


	glfwDestroyWindow(window);
	glfwTerminate();
	return 0;

}

//to defy