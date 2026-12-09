#pragma once
// Entity system, modelled on Quake's: the map file says WHAT is WHERE, the code says what it DOES.
//
//   TrenchBroom                     game
//   -----------                     ----
//   "classname" "monster_grunt"  -> EntityClass registered under that name (GameEntities.h)
//   "origin" "128 64 24"         -> Entity::origin  (converted to game units, Y up)
//   "angle" "90"                 -> Entity::yaw
//   "target" / "targetname"      -> UseTargets(): entity A fires every entity whose targetname == A.target
//   brush entities (triggers..)  -> bounds = the brushes the .obj export made for them (entity<N>_brush<M>)
//
// Quake -> here:   spawn function -> EntityClass::spawn      think / nextthink -> Entity::think / nextThink
//                  touch          -> Entity::touch           use / SUB_UseTargets -> Entity::use / UseTargets
//                  T_Damage       -> EntitySystem::Damage    killed -> Entity::die
//
// Flow in main:
//   EntitySystem ents;  RegisterGameEntities(ents, PLAYER_SCALE);        // what classes exist (also writes the .fgd)
//   ents.LoadMap(mapFile, level, offset, scale);                          // BEFORE level.BuildPhysics (brush entities change object types)
//   ents.player = &player; ents.physics = &world; ...                      // hook up the game
//   ents.Update(dt);   ents.Draw(shader, camera);                          // every frame
//
// Entity position is the CENTRE of its box (that is what TrenchBroom shows too), box size comes from the class.

#include "Engine/World/MapParser.h"
#include "Engine/Physics/Physics.h"
#include "Engine/Physics/Raycast.h"
#include "Weapons.h"      // WeaponSystem, Impact here
#include "Engine/World/Level.h"
#include "Player.h"
#include "Engine/Renderer/Camera.h"
#include "Engine/Renderer/Primitives.h"
#include "Engine/Renderer/Model.h"
#include "Engine/Renderer/Lights.h"
#include "Engine/Core/Paths.h"

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <algorithm>
#include <cmath>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <set>
#include <sstream>
#include <string>
#include <vector>

class EntitySystem;

struct Entity {
	int  id = -1;
	bool removed = false;
	EntitySystem* sys = nullptr;

	// ---- identity ---- //
	std::string classname, targetname, target, message;
	std::map<std::string, std::string> fields;   // every key from the map file, for the spawn function to read
	int  mapIndex = -1;
	bool brushEntity = false;

	// ---- placement (game space: meters, Y up) ---- //
	glm::vec3 origin = glm::vec3(0.0f);          // centre of the box
	glm::vec3 half   = glm::vec3(0.5f);          // half size of the box
	float     yaw    = 0.0f;                     // radians. 0 faces +X (TrenchBroom's angle 0), pi/2 faces -Z (TrenchBroom's angle 90)

	// ---- look ---- //
	bool       visible = true;
	glm::vec4  color   = glm::vec4(1.0f);
	std::string model;                           // relative to assets/models/. Empty = coloured box
	float      modelScale = 1.0f;
	float      spin = 0.0f, spinAngle = 0.0f;    // item pickups spin to this. (radians per second / current)
	bool       nose = false;                     // small box on the front so I can see where it looks
	float      flash = 0.0f;                     // seconds left of the "hit" white flash

	// ---- light: anything can glow, the light follows the origin ---- //
	bool       hasLight = false;                 // true = this entity is a light (even while switched off)
	bool       lightOn  = true;
	bool       lightShadows = true;              // false = shines through walls (cheaper, for fill lights)
	PointLight light;                            // position is filled in from origin every frame

	// ---- physics (monsters): origin follows body.position ---- //
	bool usesBody = false;
	Body body;

	// ---- combat ---- //
	bool  takeDamage = false;    // can be shot
	float health = 0.0f;

	// ---- behaviour ---- //
	float nextThink = 0.0f;                      // absolute game time || think must set it again to keep thinking [ 0 = never ]
	std::function<void(Entity& self)>                    think;
	std::function<void(Entity& self)>                    touch;   // called every frame the player overlaps the box
	std::function<void(Entity& self, Entity* activator)> use;     // somebody targeted this entity
	std::function<void(Entity& self)>                    pain;
	std::function<void(Entity& self, Entity* attacker)>  die;     // health <= 0. Default: just removed

	// scratch space for the class' own use
	int       state = 0;
	float     timer = 0.0f, timer2 = 0.0f;
	glm::vec3 scratch = glm::vec3(0.0f);

	AABB Bounds() const { return AABB::FromCenter(origin, half); }
	glm::vec3 Forward() const { return glm::vec3(std::cos(yaw), 0.0f, -std::sin(yaw)); }

	bool        Has(const std::string& k) const { return fields.count(k) != 0; }
	std::string Field(const std::string& k, const std::string& def = "") const { auto it = fields.find(k); return it == fields.end() ? def : it->second; }
	float       FieldF(const std::string& k, float def) const { auto it = fields.find(k); if (it == fields.end()) return def; try { return std::stof(it->second); } catch (...) { return def; } }
	int         FieldI(const std::string& k, int def)   const { return (int)FieldF(k, (float)def); }
};

// One line of the .fgd for a class: key(type) : "Description" : default
struct KeyDef {
	std::string name;
	std::string type;      // string | integer | float | target_source | target_destination
	std::string def;       // default shown in TrenchBroom (empty = none)
	std::string desc;
};

struct EntityClass {
	std::string name;
	std::string title;                           // short description in TrenchBroom
	bool        brush = false;                   // brush entity (@SolidClass) or point entity (@PointClass)
	ObjectType  brushType = ObjectType::Trigger; // what its brushes become in the Level (Trigger = invisible, no collision)
	glm::vec3   halfMapUnits = glm::vec3(16.0f); // point entities: half size in MAP units as TrenchBroom sees it (x, y horizontal, z up)
	glm::vec3   color = glm::vec3(160.0f);       // 0..255. Editor colour and the default in-game colour
	bool        drawn = true;                    // false = never drawn in game (spawn points, markers)
	bool        hasAngle = false;                // gets an "angle" key
	std::vector<std::pair<int, std::string>> flags;   // spawnflags bits shown as checkboxes in TrenchBroom: { 1, "Start off" }
	std::vector<KeyDef> keys;
	std::function<void(Entity&)> spawn;          // sets up callbacks / health / look. ------ May call sys->Remove(self)
};

class EntitySystem {
public:
	// ---- game hooks, set these from main ---- //
	Player*        player  = nullptr;
	PhysicsWorld*  physics = nullptr;
	Level*         level   = nullptr;
	Camera*        camera  = nullptr;
	WeaponSystem*  weapons = nullptr;
	std::function<void(const std::string&)>                    onMessage;   // text for the player (pickups, trigger messages)
	std::function<void(const std::string& file, float volume)> onSound;     // file -->  [assets/sounds/...]

	// ---- state ---- //
	float time = 0.0f;                           // game time, only advances in Update
	float dt   = 0.0f;                           // length of the current frame
	int   kills = 0, monsters = 0;               // kills and total monsters count 
	float hurtFlash = 0.0f;                      // seconds left, main can tint the screen red with it
	std::map<std::string, std::string> worldFields;   // keys of worldspawn ("music", "message", etc...)
	float WorldF(const std::string& k, float def) const { auto it = worldFields.find(k); if (it == worldFields.end()) return def; try { return std::stof(it->second); } catch (...) { return def; } }
	float unitsPerMeter = 32.0f;                 // TrenchBroom units per meter ------ set by RegisterGameEntities / LoadMap

	std::vector<std::unique_ptr<Entity>> entities;

	// =============================== classes ===============================  //
	void Register(EntityClass c) {
		std::string n = c.name;
		classes[n] = std::move(c);
	}
	const EntityClass* FindClass(const std::string& name) const { auto it = classes.find(name); return it == classes.end() ? nullptr : &it->second; }

	// =============================== loading =============================== //
	// Reads the .map
	// offset / scale: the same ones the Level was loaded with (the level places the .obj at 'offset' and scales it by 'scale').
	// Call again (or Restart()) to reload: all entities are thrown away and spawned fresh.
	bool LoadMap(const std::string& path, Level& lvl, glm::vec3 offset, float scale) {
		Clear();
		mapPath = path; mapLevel = &lvl; mapOffset = offset; mapScale = scale;
		unitsPerMeter = 1.0f / scale;
		level = &lvl;

		std::vector<MapEntity> raw;
		if (!ParseMapFile(path, raw)) { Log::Error("Entities", "could not read '", path, "'"); return false; }

		std::set<std::string> complained;
		for (const MapEntity& m : raw) {
			std::string cn = m.Get("classname");
			if (cn == "worldspawn") { worldFields = m.fields; continue; }
			const EntityClass* cls = FindClass(cn);
			if (!cls) {
				if (complained.insert(cn).second)
					Log::Warn("Entities", "unknown classname '", cn, "' (ignored", m.brushCount ? ", its brushes stay plain solid walls" : "", ")");
				continue;
			}

			auto e = std::make_unique<Entity>();
			e->id = nextId++;
			e->sys = this;
			e->classname = cn;
			e->fields = m.fields;
			e->targetname = m.Get("targetname");
			e->target = m.Get("target");
			e->message = m.Get("message");
			e->mapIndex = m.index;
			e->color = glm::vec4(cls->color / 255.0f, 1.0f);
			e->visible = cls->drawn && !cls->brush;

			if (cls->brush) {
				e->brushEntity = true;
				if (!SetupBrushEntity(*e, *cls, lvl)) continue;
			}
			else {
				e->origin = MapToGame(ParseVec3(m.Get("origin", "0 0 0")));
				e->half = glm::vec3(cls->halfMapUnits.x, cls->halfMapUnits.z, cls->halfMapUnits.y) * scale;
				e->yaw = glm::radians(e->FieldF("angle", 0.0f));
			}
			entities.push_back(std::move(e));
		}

		// spawn functions run after everyone exists
		size_t count = entities.size();
		for (size_t i = 0; i < count; i++) {
			Entity& e = *entities[i];
			const EntityClass* cls = FindClass(e.classname);
			if (cls && cls->spawn) cls->spawn(e);
		}
		Sweep();
		Log::Info("Entities", entities.size(), " spawned from ", path, " (", monsters, " monsters)");
		return true;
	}

	// reloading or respawning or whatever, it reloads everything in the map
	bool Restart() { return mapPath.empty() || !mapLevel ? false : LoadMap(mapPath, *mapLevel, mapOffset, mapScale); }

	void Clear() { entities.clear(); kills = monsters = 0; hurtFlash = 0.0f; }

	// TrenchBroom (x, y, z) in map units, Z up  ->  game (x, y, z) in meters, Y up.
	// TrenchBroom writes its .obj as (x, z, -y), so the same is done here. If entities show up mirrored
	// front-to-back in game compared to the editor, this is the one line to change.
	glm::vec3 MapToGame(const glm::vec3& p) const { return glm::vec3(p.x, p.z, -p.y) * mapScale + mapOffset; }

	// =============================== spawning / lookup =============================== //
	// Runtime spawn (no map involved) 
	// The spawn function of the class runs.
	Entity* Spawn(const std::string& classname, glm::vec3 origin, float yawRadians = 0.0f) {
		const EntityClass* cls = FindClass(classname);
		if (!cls || cls->brush) return nullptr;
		auto e = std::make_unique<Entity>();
		e->id = nextId++;
		e->sys = this;
		e->classname = classname;
		e->color = glm::vec4(cls->color / 255.0f, 1.0f);
		e->visible = cls->drawn;
		e->origin = origin;
		e->half = glm::vec3(cls->halfMapUnits.x, cls->halfMapUnits.z, cls->halfMapUnits.y) / unitsPerMeter;
		e->yaw = yawRadians;
		Entity* raw = e.get();
		entities.push_back(std::move(e));
		if (cls->spawn) cls->spawn(*raw);
		return raw;
	}

	void Remove(Entity& e) { e.removed = true; e.nextThink = 0.0f; }

	Entity* Find(int id) {
		for (auto& e : entities) if (e->id == id && !e->removed) return e.get();
		return nullptr;
	}
	Entity* FindByClass(const std::string& classname) {
		for (auto& e : entities) if (!e->removed && e->classname == classname) return e.get();
		return nullptr;
	}
	Entity* FindByTargetname(const std::string& name) {
		if (name.empty()) return nullptr;
		for (auto& e : entities) if (!e->removed && e->targetname == name) return e.get();
		return nullptr;
	}

	// =============================== per frame =============================== //
	void Update(float frameDt) {
		dt = frameDt;
		time += dt;
		hurtFlash = std::max(0.0f, hurtFlash - dt);

		for (size_t i = 0; i < entities.size(); i++) {      // index loop: think functions may spawn entities
			Entity& e = *entities[i];
			if (e.removed) continue;

			e.flash = std::max(0.0f, e.flash - dt);
			e.spinAngle += e.spin * dt;

			if (e.nextThink > 0.0f && time >= e.nextThink && e.think) {
				e.nextThink = 0.0f;
				e.think(e);
				if (e.removed) continue;
			}
			if (e.usesBody && physics) {
				physics->Step(e.body, dt);
				e.origin = e.body.position;
			}
			if (e.touch && player && e.Bounds().Overlaps(player->body.Bounds())) e.touch(e);
		}
		Sweep();
	}

	// 	Entity boxes, for everything that is visible
	//	Brush entities are not drawn: their brushes are Level objects
	void Draw(Shader& shader, Camera& cam) {
		glFrontFace(GL_CCW);
		for (auto& up : entities) {
			Entity& e = *up;
			if (e.removed || !e.visible || e.brushEntity) continue;
			glm::vec4 col = glm::mix(e.color, glm::vec4(1.0f), std::min(1.0f, e.flash * 6.0f));

			if (!e.model.empty()) {
				if (Model* m = GetModel(e.model)) {
					m->position = e.origin;
					m->rotation = glm::angleAxis(e.yaw + e.spinAngle, glm::vec3(0.0f, 1.0f, 0.0f));
					m->scale = glm::vec3(e.modelScale);
					m->Draw(shader, cam);
					continue;
				}
			}
			if (!box) box = std::make_unique<Mesh>(MakeBoxMesh(glm::vec4(1.0f)));
			glm::mat4 at = glm::translate(glm::mat4(1.0f), e.origin);
			box->material.baseColor = col;
			// the body box stays axis aligned (that is the hit box) unless it spins
			glm::mat4 body = at * glm::rotate(glm::mat4(1.0f), e.spinAngle, glm::vec3(0.0f, 1.0f, 0.0f)) * glm::scale(glm::mat4(1.0f), e.half * 2.0f);
			box->Draw(shader, cam, body);
			if (e.nose) {
				box->material.baseColor = glm::mix(col, glm::vec4(1.0f), 0.5f);
				glm::mat4 n = at * glm::rotate(glm::mat4(1.0f), e.yaw, glm::vec3(0.0f, 1.0f, 0.0f))
				            * glm::translate(glm::mat4(1.0f), glm::vec3(e.half.x, e.half.y * 0.45f, 0.0f))
				            * glm::scale(glm::mat4(1.0f), glm::vec3(e.half.x * 0.7f, e.half.x * 0.35f, e.half.x * 0.35f));
				box->Draw(shader, cam, n);
			}
		}
	}

	// Every light that is on, for UploadLights. Returns how many light entities exist at all (on or off),
	// so main can tell "this map has no lights" (use the old global light) from "all lights are off" (dark).
	int CollectLights(std::vector<PointLight>& out) const {
		int count = 0;
		for (const auto& up : entities) {
			const Entity& e = *up;
			if (e.removed || !e.hasLight) continue;
			count++;
			if (!e.lightOn) continue;
			PointLight l = e.light;
			l.position = e.origin;
			// the shadow is kept by this key: the map index survives Restart(), so dying does not redo every shadow
			l.shadowKey = !e.lightShadows ? -1 : (e.mapIndex >= 0 ? e.mapIndex : 1000000 + e.id);
			out.push_back(l);
		}
		return count;
	}

	// The sun, from worldspawn (ericw-tools keys):
	//   _sunlight        brightness, 0 = no sun (255 = normal, like a light's "light")
	//   _sunlight_color  color
	//   _sun_mangle      "yaw pitch roll" of the way the light travels. pitch -90 = straight down
	SunLight GetSun() const {
		SunLight sun;
		float value = WorldF("_sunlight", 0.0f);
		if (value == 0.0f) return sun;
		sun.enabled = true;
		auto it = worldFields.find("_sunlight_color");
		sun.color = ParseColor(it == worldFields.end() ? "255 255 255" : it->second) * (value / 255.0f);

		glm::vec3 mangle(0.0f, -90.0f, 0.0f);
		it = worldFields.find("_sun_mangle");
		if (it != worldFields.end()) { std::istringstream in(it->second); in >> mangle.x >> mangle.y; }
		float yaw = glm::radians(mangle.x), pitch = glm::radians(mangle.y);
		// TrenchBroom (x, y, z up) -> game (x, z, -y), like MapToGame
		glm::vec3 tb(std::cos(pitch) * std::cos(yaw), std::cos(pitch) * std::sin(yaw), std::sin(pitch));
		sun.direction = glm::normalize(glm::vec3(tb.x, tb.z, -tb.y));
		return sun;
	}

	// =============================== gameplay helpers =============================== //
	// SUB_UseTargets: runs 'use' on every entity named like self.target.
	void UseTargets(Entity& self, Entity* activator = nullptr) {
		if (self.target.empty()) return;
		for (size_t i = 0; i < entities.size(); i++) {
			Entity& t = *entities[i];
			if (!t.removed && &t != &self && t.targetname == self.target && t.use) t.use(t, activator ? activator : &self);
		}
	}

	// T_Damage on an entity. 
	// Calls  hit, or die when it runs out of health.
	void Damage(Entity& e, float amount, Entity* attacker = nullptr) {
		if (!e.takeDamage || e.removed) return;
		e.health -= amount; 	// gets damaged
		e.flash = 0.15f;
		if (e.health <= 0.0f) {
			e.takeDamage = false;
			if (e.die) e.die(e, attacker); else Remove(e);
		}
		else if (e.pain) e.pain(e);
	}

	void DamagePlayer(float amount) {
		if (!player || amount <= 0.0f || player->godMode) return;   // god: console cheat
		player->health -= amount; //I get damaged
		hurtFlash = 0.3f;
	}

	void Message(const std::string& text) { if (onMessage && !text.empty()) onMessage(text); }
	void Sound(const std::string& file, float volume = 1.0f) { if (onSound && !file.empty()) onSound(file, volume); }

	void TeleportPlayer(glm::vec3 feet, float yawRadians) {
		if (!player) { return; }
		player->Teleport(feet);
		if (camera) camera->Orientation = glm::vec3(std::cos(yawRadians), 0.0f, -std::sin(yawRadians));
	}

	// Clear line of sight between two points (world geometry only).
	bool CanSee(const glm::vec3& a, const glm::vec3& b) const {
		if (!physics){ return true; }
		glm::vec3 d = b - a;
		float len = glm::length(d);
		if (len < 1e-4f) return true;
		return !Raycast(*physics, a, d, len).hit;
	}

	// ---- shooting ---- //
	// Gives entities a say in a trace. 'hit' is the closest thing found so far (the world); a nearer entity replaces it.
	//I got lost in here too, I don't remember anything from the tutorials
	void TraceEntities(const glm::vec3& origin, glm::vec3 dir, RayHit& hit) const {
		float len = glm::length(dir);
		if (len < 1e-8f) return;
		dir /= len;
		for (const auto& up : entities) {
			const Entity& e = *up;
			if (e.removed || !e.takeDamage) continue;
			float t; glm::vec3 n;
			if (RayVsAABB(origin, dir, e.Bounds(), hit.dist, t, n)) {
				hit.hit = true; hit.dist = t; hit.normal = n; hit.kind = HitKind::Entity; hit.entity = e.id;
				hit.point = origin + dir * t;
			}
		}
	}

		// Hook this to WeaponSystem::onImpact: 
		// shots that hit an entity hurt it.
	void OnImpact(const Impact& i) {
		if (i.hit.kind != HitKind::Entity) return;
		if (Entity* e = Find(i.hit.entity)) Damage(*e, i.damage, nullptr);
	}

				// =============================== TrenchBroom =============================== //

	// 	Writes the .fgd for every registered class. 
	//	In TrenchBroom: Entity inspector -> Entity Definitions -> Choose...
	// 	Written from the code on every start, so the editor can never disagree with the game about key names.
	bool WriteFGD(const std::string& file) const {
		std::ostringstream o;
		o << "// elephant.fgd - GENERATED by EntitySystem::WriteFGD on every game start. Edit the class registrations\n"
		  << "// in GameEntities.h instead of this file.\n\n";
		o << "@SolidClass = worldspawn : \"World\" [\n"
		  << "\tmessage(string) : \"Level name\"\n"
		  << "\tmusic(string) : \"Music (relative to assets/sounds/)\"\n"
		  << "\t_minlight(integer) : \"Ambient light, 0-255 (only used when the map has lights or a sun)\" : 25\n"
		  << "\t_anglescale(float) : \"How much the surface angle matters, 0-1 (Quake 0.5)\" : 0.5\n"
		  << "\t_sunlight(integer) : \"Sun brightness, 0 = no sun\" : 0\n"
		  << "\t_sunlight_color(color255) : \"Sun color\" : \"255 255 255\"\n"
		  << "\t_sun_mangle(string) : \"Sun direction: yaw pitch roll (0 -90 0 = straight down)\" : \"0 -90 0\"\n"
		  << "]\n\n";

		for (const auto& kv : classes) {
			const EntityClass& c = kv.second;
			if (c.brush) {
				o << "@SolidClass";
			}
			else {
				const glm::vec3 h = c.halfMapUnits;
				o << "@PointClass size(" << -h.x << " " << -h.y << " " << -h.z << ", " << h.x << " " << h.y << " " << h.z << ")";
			}
			o << " color(" << (int)c.color.r << " " << (int)c.color.g << " " << (int)c.color.b << ") = " << c.name << " : \"" << c.title << "\" [\n";
			if (c.hasAngle) o << "\tangle(integer) : \"Yaw (0 = east, 90 = north)\" : 0\n";
			for (const KeyDef& k : c.keys) {
				o << "\t" << k.name << "(" << k.type << ") : \"" << k.desc << "\"";
				if (!k.def.empty()) {
					bool quoted = k.type == "string" || k.type == "color255" || k.type == "color1";
					if (quoted) o << " : \"" << k.def << "\""; else o << " : " << k.def;
				}
				o << "\n";
			}
			if (!c.flags.empty()) {
				o << "\tspawnflags(flags) =\n\t[\n";
				for (const auto& f : c.flags) o << "\t\t" << f.first << " : \"" << f.second << "\" : 0\n";
				o << "\t]\n";
			}
			o << "]\n\n";
		}

		std::ofstream out(file, std::ios::binary);
		if (!out) { Log::Error("Entities", "could not write '", file, "'"); return false; }
		out << o.str();
		return true;
	}

private:
	std::map<std::string, EntityClass> classes;
	int nextId = 1;

	std::string mapPath;
	Level*      mapLevel = nullptr;
	glm::vec3   mapOffset = glm::vec3(0.0f);
	float       mapScale = 1.0f / 32.0f;

	std::unique_ptr<Mesh> box;
	std::map<std::string, std::unique_ptr<Model>> models;

	static glm::vec3 ParseVec3(const std::string& s) {
		std::istringstream in(s);
		glm::vec3 v(0.0f);
		in >> v.x >> v.y >> v.z;
		return v;
	}

	void Sweep() {
		entities.erase(std::remove_if(entities.begin(), entities.end(), [](const std::unique_ptr<Entity>& e) { return e->removed; }), entities.end());
	}

	// A brush entity is made of the Level objects "entity<N>_brush<M>". 
	// Its box is their union, and the Level is told
	// what those brushes are (trigger = invisible and no collision, ...).
	bool SetupBrushEntity(Entity& e, const EntityClass& cls, Level& lvl) {
		const std::string prefix = "entity" + std::to_string(e.mapIndex) + "_brush";
		AABB b{ glm::vec3(1e30f), glm::vec3(-1e30f) };
		std::vector<std::string> names;
		for (const LevelObject& o : lvl.objects) {
			if (o.name.compare(0, prefix.size(), prefix) != 0) continue;
			names.push_back(o.name);
			b.min = glm::min(b.min, o.bounds.min);
			b.max = glm::max(b.max, o.bounds.max);
		}
		if (names.empty()) {
			Log::Warn("Entities", e.classname, " (entity ", e.mapIndex, ") has no brushes in the .obj, export the .obj again from the same map version (looked for '", prefix, "*')");
			return false;
		}
		for (const std::string& n : names) lvl.SetType(n, cls.brushType);
		e.origin = b.Center();
		e.half = b.Size() * 0.5f;
		return true;
	}

	Model* GetModel(const std::string& file) {
		auto it = models.find(file);
		if (it == models.end()) {
			auto m = std::make_unique<Model>((Paths::Root() / "assets" / "models" / file).generic_string().c_str());
			if (m->MeshCount() == 0) { Log::Warn("Entities", "could not load model '", file, "', using a box"); m.reset(); }
			it = models.emplace(file, std::move(m)).first;
		}
		return it->second.get();
	}
};
