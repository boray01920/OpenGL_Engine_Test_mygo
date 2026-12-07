#pragma once
// Reads the entity part of a Quake style .map file (what TrenchBroom saves).
//
//   {
//   "classname" "item_health"
//   "origin" "128 64 24"
//   }
//
// Only the key/value pairs are kept. The brush geometry inside an entity is skipped (the game already gets it from
// the exported .obj), but the brushes are counted. Works for the Standard, Valve and Quake 2/3 style .map flavours.
//
// The index of an entity is its position in the file. TrenchBroom's .obj export names its objects after it:
// brush 3 of entity 5 is the object "entity5_brush3" (entity 0 is always worldspawn).

#include <cctype>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

struct MapEntity {
	int index      = 0;
	int brushCount = 0;
	std::map<std::string, std::string> fields;

	bool Has(const std::string& key) const { return fields.count(key) != 0; }
	std::string Get(const std::string& key, const std::string& fallback = "") const {
		auto it = fields.find(key);
		return it == fields.end() ? fallback : it->second;
	}
};

inline bool ParseMapText(const std::string& s, std::vector<MapEntity>& out) {
	enum Tok { End, Open, Close, Str, Word };
	size_t i = 0;

	auto next = [&](std::string& text) -> Tok {
		for (;;) {
			while (i < s.size() && std::isspace((unsigned char)s[i])) i++;
			if (i + 1 < s.size() && s[i] == '/' && s[i + 1] == '/') { while (i < s.size() && s[i] != '\n') i++; continue; }
			break;
		}
		if (i >= s.size()) return End;
		char c = s[i];
		if (c == '{') { i++; return Open; }
		if (c == '}') { i++; return Close; }
		if (c == '"') {
			size_t j = ++i;
			while (j < s.size() && s[j] != '"' && s[j] != '\n') j++;
			text = s.substr(i, j - i);
			i = (j < s.size()) ? j + 1 : j;
			return Str;
		}
		size_t j = i;
		while (j < s.size() && !std::isspace((unsigned char)s[j]) && s[j] != '{' && s[j] != '}' && s[j] != '"') j++;
		text = s.substr(i, j - i);
		i = j;
		return Word;
	};

	std::string t;
	for (Tok k = next(t); k != End; k = next(t)) {
		if (k != Open) continue;                       // stray token between entities
		MapEntity e;
		e.index = (int)out.size();
		for (;;) {
			k = next(t);
			if (k == End || k == Close) break;
			if (k == Str) {
				std::string key = t, value;
				if (next(value) != Str) break;         // malformed pair
				e.fields[key] = value;
			}
			else if (k == Open) {                      // a brush (or patch): skip to its matching '}'
				e.brushCount++;
				int depth = 1;
				while (depth > 0) {
					k = next(t);
					if (k == End) break;
					if (k == Open) depth++;
					else if (k == Close) depth--;
				}
			}
		}
		out.push_back(std::move(e));
	}
	return !out.empty();
}

inline bool ParseMapFile(const std::string& path, std::vector<MapEntity>& out) {
	std::ifstream in(path, std::ios::binary);
	if (!in) return false;
	std::stringstream ss;
	ss << in.rdbuf();
	return ParseMapText(ss.str(), out);
}
