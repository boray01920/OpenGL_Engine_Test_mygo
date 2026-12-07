#pragma once
// The entities this game has. Every class is ONE Register call: name, box size, the keys TrenchBroom should offer,
// and a spawn function that sets health / look / callbacks. The tables with the numbers are right here - tweak them.
//
// To add a class:
//   1. add a Register block below (copy a similar one)
//   2. rebuild and start the game once: assets/elephant.fgd is rewritten, TrenchBroom reloads it
//
// Everything here:
//   info_player_start            where you spawn (angle = the way you look)
//   info_teleport_destination    where a trigger_teleport sends you
//   item_health                  +amount health            (amount, default 25)
//   item_shells / item_nails     +amount ammo
//   weapon_shotgun / weapon_nailgun
//   monster_grunt                melee rusher
//   monster_soldier              ranged hitscan shooter
//   trigger_once / trigger_multiple      brush: fires its target (and shows its message) when you walk in
//   trigger_hurt                 brush: hurts you while you stand in it
//   trigger_teleport             brush: moves you to the info_teleport_destination it targets
//   func_group / func_illusionary / func_clip    brush: plain solid / look-only / invisible wall (replaces the .rules file for that brush)
//   light                        accepted so Quake maps load, does nothing (the renderer has one global light)

#include "Entities.h"
#include "WeaponDefs.h"

#include <random>

inline float Rand01() {
	static std::mt19937 rng{ std::random_device{}() };
	return std::uniform_real_distribution<float>(0.0f, 1.0f)(rng);
}

// ---------------------------------------------------------------------------
// shared key lists
// ---------------------------------------------------------------------------
inline std::vector<KeyDef> NameKeys() {
	return {
		{ "targetname", "target_source",      "", "Name (other entities point at this)" },
		{ "target",     "target_destination", "", "Target (fires the entity with this name)" },
	};
}
inline std::vector<KeyDef> Join(std::vector<KeyDef> a, const std::vector<KeyDef>& b) { a.insert(a.end(), b.begin(), b.end()); return a; }

// ---------------------------------------------------------------------------
// pickups
// ---------------------------------------------------------------------------
// give(): hand the stuff over and return true, or return false to leave the pickup lying there (already full)
using GiveFn = std::function<bool(Entity& self, EntitySystem& s)>;

inline void RegisterPickup(EntitySystem& sys, const std::string& name, const std::string& title, glm::vec3 color,
                           std::vector<KeyDef> keys, GiveFn give) {
	EntityClass c;
	c.name = name; c.title = title;
	c.halfMapUnits = glm::vec3(16.0f);
	c.color = color;
	c.keys = Join(NameKeys(), keys);
	c.spawn = [give](Entity& e) {
		e.spin = glm::radians(90.0f);
		e.touch = [give](Entity& self) {
			EntitySystem& s = *self.sys;
			if (!give(self, s)) return;
			s.UseTargets(self);          // Quake: picking an item up fires its target
			s.Remove(self);
		};
	};
	sys.Register(std::move(c));
}

inline bool GiveAmmoPickup(Entity& self, EntitySystem& s, AmmoType type, int amount, const char* label) {
	if (!s.weapons || s.weapons->ammo[type] >= s.weapons->maxAmmo[type]) return false;
	s.weapons->GiveAmmo(type, amount);
	s.Message("+" + std::to_string(amount) + " " + label);
	return true;
}

inline bool GiveWeaponPickup(Entity& self, EntitySystem& s, int weaponId, int ammoAmount) {
	WeaponSystem* w = s.weapons;
	if (!w) return false;
	const WeaponDef& d = w->defs[weaponId];
	bool had = w->owned[weaponId];
	if (had && (d.ammoType == AMMO_NONE || w->ammo[d.ammoType] >= w->maxAmmo[d.ammoType])) return false;
	w->Give(weaponId);
	w->GiveAmmo(d.ammoType, ammoAmount);
	if (!had) w->Select(weaponId);
	s.Message("You got the " + d.name);
	return true;
}

inline void RegisterPickups(EntitySystem& sys) {
	RegisterPickup(sys, "item_health", "Health", glm::vec3(210, 60, 60),
		{ { "amount", "integer", "25", "Health given" } },
		[](Entity& self, EntitySystem& s) {
			Player& p = *s.player;
			if (p.health >= p.maxHealth) return false;
			int amount = self.FieldI("amount", 25);
			p.health = std::min(p.maxHealth, p.health + amount);
			s.Message("+" + std::to_string(amount) + " health");
			return true;
		});

	RegisterPickup(sys, "item_shells", "Shotgun shells", glm::vec3(200, 130, 50),
		{ { "amount", "integer", "20", "Shells given" } },
		[](Entity& self, EntitySystem& s) { return GiveAmmoPickup(self, s, AMMO_SHELLS, self.FieldI("amount", 20), "shells"); });

	RegisterPickup(sys, "item_nails", "Nails", glm::vec3(190, 190, 70),
		{ { "amount", "integer", "25", "Nails given" } },
		[](Entity& self, EntitySystem& s) { return GiveAmmoPickup(self, s, AMMO_NAILS, self.FieldI("amount", 25), "nails"); });

	RegisterPickup(sys, "weapon_shotgun", "Shotgun", glm::vec3(120, 85, 50),
		{ { "amount", "integer", "10", "Shells that come with it" } },
		[](Entity& self, EntitySystem& s) { return GiveWeaponPickup(self, s, WEAPON_SHOTGUN, self.FieldI("amount", 10)); });

	RegisterPickup(sys, "weapon_nailgun", "Nailgun", glm::vec3(130, 130, 60),
		{ { "amount", "integer", "30", "Nails that come with it" } },
		[](Entity& self, EntitySystem& s) { return GiveWeaponPickup(self, s, WEAPON_NAILGUN, self.FieldI("amount", 30)); });
}

// ---------------------------------------------------------------------------
// monsters
// ---------------------------------------------------------------------------
struct MonsterParams {
	float health;
	float speed;        // m/s
	float sight;        // wakes up when it sees you closer than this (m)
	float reach;        // melee: how close it has to be. ranged: how far it shoots from (m)
	float damage;
	float cooldown;     // seconds between attacks
	float accuracy;     // ranged only: chance 0..1 that a shot hits
	bool  ranged;
};

// Idle until it sees you (or gets shot), then walks at you and attacks. No pathfinding: if a wall blocks it, it
// sidesteps for a moment and tries again.
inline void SpawnMonster(Entity& e, const MonsterParams& p) {
	EntitySystem& s = *e.sys;
	e.takeDamage = true;
	e.health = e.FieldF("health", p.health);
	e.usesBody = true;
	e.body.position = e.origin;
	e.body.halfExtents = e.half;
	e.body.useGravity = true;
	e.body.stepHeight = e.half.y * 0.38f;
	e.nose = true;
	e.state = 0;                         // 0 idle, 1 chase, 2/3 sidestepping left/right
	e.scratch = glm::vec3(e.origin.x, 0.0f, e.origin.z);   // x,z = where it was last frame, y = seconds spent stuck
	e.timer = s.time + 0.5f;             // first attack not before this
	s.monsters++;

	e.pain = [](Entity& self) { if (self.state == 0) self.state = 1; };
	e.die = [](Entity& self, Entity*) {
		self.sys->kills++;
		self.sys->UseTargets(self);      // Quake: a monster fires its target when it dies
		self.sys->Remove(self);
	};

	e.nextThink = s.time + 0.05f;
	e.think = [p](Entity& self) {
		EntitySystem& s = *self.sys;
		self.nextThink = s.time + 0.0001f;   // think every frame
		Player& pl = *s.player;

		glm::vec3 toP = pl.body.position - self.origin;
		glm::vec3 flat(toP.x, 0.0f, toP.z);
		float fd = glm::length(flat), dist = glm::length(toP);
		glm::vec3 eye = self.origin + glm::vec3(0.0f, self.half.y * 0.6f, 0.0f);
		bool alive = pl.health > 0.0f;
		bool sees = alive && dist < p.sight && s.CanSee(eye, pl.body.position);

		auto stop = [&]() { self.body.velocity.x = 0.0f; self.body.velocity.z = 0.0f; };

		if (self.state == 0) {
			if (!sees) { stop(); return; }
			self.state = 1;
		}
		if (!alive) { stop(); return; }

		glm::vec3 dir = fd > 1e-3f ? flat / fd : self.Forward();
		self.yaw = std::atan2(-dir.z, dir.x);

		bool inReach = p.ranged ? (sees && dist < p.reach)
		                        : (fd < p.reach && std::fabs(toP.y) < self.half.y + pl.body.halfExtents.y);
		if (inReach) {
			stop();
			if (s.time >= self.timer) {
				self.timer = s.time + p.cooldown * (0.8f + 0.4f * Rand01());
				self.flash = 0.12f;
				if (!p.ranged || Rand01() < p.accuracy) s.DamagePlayer(p.damage);
			}
			self.scratch = glm::vec3(self.origin.x, 0.0f, self.origin.z);
			return;
		}

		// walking. If last frame's step went nowhere we are stuck on something: sidestep for a bit.
		float moved = glm::length(glm::vec2(self.origin.x - self.scratch.x, self.origin.z - self.scratch.z));
		float stuck = (moved < p.speed * s.dt * 0.25f) ? self.scratch.y + s.dt : 0.0f;
		if (stuck > 0.3f && self.state == 1) {
			self.state = Rand01() < 0.5f ? 2 : 3;
			self.timer2 = s.time + 0.8f;
			stuck = 0.0f;
		}
		self.scratch = glm::vec3(self.origin.x, stuck, self.origin.z);
		if (self.state > 1 && s.time >= self.timer2) self.state = 1;

		if (self.state > 1) {
			glm::vec3 side(-dir.z, 0.0f, dir.x);
			dir = glm::normalize(dir * 0.4f + side * (self.state == 2 ? 1.0f : -1.0f));
		}
		self.body.velocity.x = dir.x * p.speed;
		self.body.velocity.z = dir.z * p.speed;
	};
}

inline void RegisterMonster(EntitySystem& sys, const std::string& name, const std::string& title, glm::vec3 color,
                            glm::vec3 halfMapUnits, const MonsterParams& p) {
	EntityClass c;
	c.name = name; c.title = title;
	c.halfMapUnits = halfMapUnits;
	c.color = color;
	c.hasAngle = true;
	c.keys = Join(NameKeys(), { { "health", "integer", std::to_string((int)p.health), "Health" } });
	c.spawn = [p](Entity& e) { SpawnMonster(e, p); };
	sys.Register(std::move(c));
}

// ---------------------------------------------------------------------------
// the registry
// ---------------------------------------------------------------------------
inline void RegisterGameEntities(EntitySystem& sys, float playerScale) {
	const float U = sys.unitsPerMeter;                                   // map units per meter (32)
	// the player's box as TrenchBroom sees it: (x, y horizontal, z up)
	const glm::vec3 playerHalf = glm::vec3(0.3f, 0.3f, 0.9f) * playerScale * U;

	// ---- markers ---- //
	{
		EntityClass c;
		c.name = "info_player_start"; c.title = "Player spawn point";
		c.halfMapUnits = playerHalf; c.color = glm::vec3(60, 200, 80);
		c.drawn = false; c.hasAngle = true;
		sys.Register(c);

		c.name = "info_teleport_destination"; c.title = "Teleport destination";
		c.color = glm::vec3(80, 140, 230);
		c.keys = { { "targetname", "target_source", "", "Name (set the trigger_teleport target to this)" } };
		sys.Register(c);

		EntityClass l;
		l.name = "light"; l.title = "Light (not used by the game yet)";
		l.halfMapUnits = glm::vec3(8.0f); l.color = glm::vec3(255, 255, 120); l.drawn = false;
		l.keys = { { "light", "integer", "300", "Brightness" }, { "_color", "string", "1 1 1", "Color" } };
		sys.Register(l);
	}

	// ---- pickups ---- //
	RegisterPickups(sys);

	// ---- monsters ----                                     health speed sight reach damage cooldown accuracy ranged
	RegisterMonster(sys, "monster_grunt",   "Grunt (melee)",     glm::vec3(190, 60, 50),
		glm::vec3(20, 20, 58), { 60.0f,  9.0f, 60.0f,  2.6f, 12.0f, 0.9f, 1.0f, false });
	RegisterMonster(sys, "monster_soldier", "Soldier (hitscan)", glm::vec3(80, 160, 70),
		glm::vec3(20, 20, 58), { 30.0f,  5.0f, 70.0f, 50.0f,  6.0f, 1.3f, 0.55f, true });

	// ---- triggers ---- //
	auto fire = [](Entity& self) {
		self.sys->Message(self.message);
		self.sys->UseTargets(self);
	};
	{
		EntityClass c;
		c.brush = true; c.brushType = ObjectType::Trigger; c.color = glm::vec3(70, 120, 230);

		c.name = "trigger_once"; c.title = "Trigger, fires once";
		c.keys = Join(NameKeys(), { { "message", "string", "", "Text shown to the player" } });
		c.spawn = [fire](Entity& e) {
			e.touch = [fire](Entity& self) { fire(self); self.sys->Remove(self); };
		};
		sys.Register(c);

		c.name = "trigger_multiple"; c.title = "Trigger, fires every time";
		c.keys = Join(NameKeys(), { { "message", "string", "", "Text shown to the player" },
		                            { "wait", "float", "0.5", "Seconds before it can fire again" } });
		c.spawn = [fire](Entity& e) {
			e.touch = [fire](Entity& self) {
				if (self.sys->time < self.timer) return;
				self.timer = self.sys->time + self.FieldF("wait", 0.5f);
				fire(self);
			};
		};
		sys.Register(c);

		c.name = "trigger_hurt"; c.title = "Hurts the player while inside";
		c.keys = { { "dmg", "integer", "10", "Damage per tick" }, { "wait", "float", "1", "Seconds between ticks" } };
		c.spawn = [](Entity& e) {
			e.touch = [](Entity& self) {
				if (self.sys->time < self.timer) return;
				self.timer = self.sys->time + self.FieldF("wait", 1.0f);
				self.sys->DamagePlayer(self.FieldF("dmg", 10.0f));
			};
		};
		sys.Register(c);

		c.name = "trigger_teleport"; 
		c.title = "Teleports the player to its target";
		c.keys = { { "target", "target_destination", "", "info_teleport_destination to go to" } };
		c.spawn = [](Entity& e) {
			e.touch = [](Entity& self) {
				Entity* d = self.sys->FindByTargetname(self.target);
				if (!d) return;
				self.sys->TeleportPlayer(d->origin - glm::vec3(0.0f, d->half.y, 0.0f), d->yaw);
			};
		};
		sys.Register(c);
	}

	// ---- brush classes that only decide what the brushes are (so no .rules file is needed for them) ---- //
	{
		EntityClass c;
		c.brush = true; c.keys = {};
		c.name = "func_group";       c.title = "Solid and visible";                 c.brushType = ObjectType::Solid; c.color = glm::vec3(170, 170, 170); sys.Register(c);
		c.name = "func_illusionary"; c.title = "Visible, you walk through it";      c.brushType = ObjectType::Decor; c.color = glm::vec3(170, 120, 200); sys.Register(c);
		c.name = "func_clip";        c.title = "Invisible wall";                    c.brushType = ObjectType::Clip;  c.color = glm::vec3(200, 100, 100); sys.Register(c);
	}
}
