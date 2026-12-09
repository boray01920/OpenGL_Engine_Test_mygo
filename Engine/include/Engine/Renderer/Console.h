#pragma once
// ~ console
//
//   Console console;
//   console.Init(window);                                          // after the window exists, grabs the key + char callbacks
//   console.Command("god", "toggle invulnerability", [&](const Console::Args& a) { ... });   // a[0] = the command name
//   console.Var("fov", &fov, "field of view in degrees");          // "fov" prints it, "fov 90" sets it (float / int / bool)
//   console.Draw(ui, deltaTime);
//
//	Built in: help (cmdlist), clear, echo, developer, quit
//  The game adds its own (main.cpp).
// Everything typed is echoed into the log as "] command", so it ends up in elephant.log too.
//
// While open, sets ui.blockInput so menus ignore the typing.

#include "Engine/Renderer/UI.h"
#include "Engine/Core/Log.h"

#include <GLFW/glfw3.h>
#include <glm/glm.hpp>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <functional>
#include <map>
#include <string>
#include <vector>

class Console {
public:
	using Args = std::vector<std::string>;          // args[0] = the command name itself
	using Func = std::function<void(const Args&)>;

	bool  open        = false;
	float heightFrac  = 0.5f;     // how much of the screen it covers when fully down
	float slideTime   = 0.15f;    // seconds to drop down / pull up
	int   textScale   = 2;        // UI font scale (eg 2 = 16 px)
	glm::vec4 background{ 0.04f, 0.04f, 0.06f, 0.88f };
	glm::vec4 border    { 0.90f, 0.45f, 0.10f, 1.00f };

	// true for the frame after Escape closed the console, so main does not ALSO pause the game
	// main clears it.
	bool escapeUsed = false;

	void Init(GLFWwindow* window) {
		win = window;
		Target() = this;
		// keep whatever callbacks were there before and pass the events on to them
		prevKey  = glfwSetKeyCallback(window, KeyCallback);
		prevChar = glfwSetCharCallback(window, CharCallback);
		AddBuiltins();
	}

	void Command(const std::string& name, const std::string& help, Func run) {
		Entry& e = entries[Lower(name)];
		e.help = help; e.run = std::move(run); e.get = nullptr; e.set = nullptr;
	}

	// a variable: get turns it into text, set parses text and returns false if it was not a valid value
	void Var(const std::string& name, const std::string& help, std::function<std::string()> get, std::function<bool(const std::string&)> set) {
		Entry& e = entries[Lower(name)];
		e.help = help; e.run = nullptr; e.get = std::move(get); e.set = std::move(set);
	}
	void Var(const std::string& name, float* v, const std::string& help) {
		Var(name, help, [v] { return Log::Join(*v); },
		    [v](const std::string& s) { try { *v = std::stof(s); return true; } catch (...) { return false; } });
	}
	void Var(const std::string& name, int* v, const std::string& help) {
		Var(name, help, [v] { return std::to_string(*v); },
		    [v](const std::string& s) { try { *v = std::stoi(s); return true; } catch (...) { return false; } });
	}
	void Var(const std::string& name, bool* v, const std::string& help) {
		Var(name, help, [v] { return std::string(*v ? "1" : "0"); },
		    [v](const std::string& s) { int b = ParseBool(s); if (b < 0) return false; *v = b == 1; return true; });
	}

	void Toggle() { if (open) Close(); else { open = true; scroll = 0; blink = 0.0f; } }
	void Close()  { open = false; histIndex = -1; }

	// runs a line of text, several commands can be split by ';'
	void Execute(const std::string& text) {
		size_t start = 0;
		while (start <= text.size()) {
			size_t semi = text.find(';', start);
			if (semi == std::string::npos) semi = text.size();
			ExecuteOne(text.substr(start, semi - start));
			start = semi + 1;
		}
	}

	void Draw(UI& ui, float dt) {
		swallowChar = false;   // the ~ key's own character (if any) always arrives in the same poll, never later

		// slide
		float step = dt / std::max(slideTime, 0.001f);
		shown = open ? std::min(1.0f, shown + step) : std::max(0.0f, shown - step);
		if (shown <= 0.0f) return;
		blink += dt;

		const float W = (float)ui.Width();
		const float H = std::floor(ui.Height() * heightFrac);
		const float y0 = std::floor(H * shown - H);   // top edge, slides in from above the screen
		const float pad = 8.0f;
		const float cw = ui.TextWidth("x", textScale);
		const float lineH = ui.TextHeight("x", textScale) + 2.0f;
		const int cols = std::max(10, (int)((W - 2.0f * pad) / cw));

		ui.Rect(0.0f, y0, W, H, background);
		ui.Rect(0.0f, y0 + H - 2.0f, W, 2.0f, border);

		// ---- input line, scrolled sideways so the cursor stays on screen ---- //
		const float inputY = y0 + H - pad - lineH;
		std::string line = "] " + input;
		int cur = (int)cursor + 2;
		int first = std::max(0, cur - cols + 1);
		ui.Text(pad, inputY, line.substr(first, cols), textScale, UI::White);
		if (std::fmod(blink, 1.0f) < 0.5f) ui.Text(pad + (cur - first) * cw, inputY + 2.0f, "_", textScale, border);   // blinking cursor

		// ---- log lines, newest at the bottom ---- //
		int rows = std::max(1, (int)((inputY - (y0 + pad)) / lineH));
		lastRows = rows;
		std::vector<std::pair<std::string, glm::vec4>> vis;   // visual (wrapped) lines, newest first
		const size_t need = (size_t)(rows + scroll);
		std::deque<Log::Line> recent = Log::Recent();
		for (auto it = recent.rbegin(); it != recent.rend() && vis.size() < need; ++it) {
			std::vector<std::string> wrapped = Wrap(it->text, cols);
			for (auto w = wrapped.rbegin(); w != wrapped.rend(); ++w) vis.push_back({ *w, LevelColor(it->level, it->text) });
		}
		// scrolled past the oldest line: pull back
		scroll = std::max(0, std::min(scroll, (int)vis.size() - rows));

		for (int r = 0; r < rows; r++) {
			size_t idx = (size_t)(scroll + r);
			if (idx >= vis.size()) break;
			float y = inputY - lineH * (r + 1);
			if (scroll > 0 && r == 0) { ui.Text(pad, y, "^   ^   ^   ^   ^   ^   ^   ^", textScale, border); continue; }   // Quake's "scrolled back" marker
			ui.Text(pad, y, vis[idx].first, textScale, vis[idx].second);
		}
	}

private:
	struct Entry {
		std::string help;
		Func run;                                          // set for commands
		std::function<std::string()> get;                  // set for variables
		std::function<bool(const std::string&)> set;
	};
	std::map<std::string, Entry> entries;                 // sorted, so help lists them alphabetically

	GLFWwindow* win = nullptr;
	GLFWkeyfun  prevKey = nullptr;
	GLFWcharfun prevChar = nullptr;

	std::string input;
	size_t cursor = 0;
	std::vector<std::string> history;
	int histIndex = -1;          // -1 = not browsing history
	std::string savedInput;      // what was typed before browsing history
	int scroll = 0;              // visual lines scrolled back from the newest
	int lastRows = 10;           // rows that fit, from the last Draw (PageUp scrolls half of it)
	float shown = 0.0f;          // 0 = hidden
	float blink = 0.0f;
	bool swallowChar = false;    // eat the character the ~ key itself types

	static Console*& Target() { static Console* c = nullptr; return c; }

	static std::string Lower(std::string s) { for (char& c : s) c = (char)std::tolower((unsigned char)c); return s; }

	// 1 / 0, or -1 when it is not a bool
	static int ParseBool(const std::string& s) {
		std::string l = Lower(s);
		if (l == "1" || l == "on" || l == "true" || l == "yes") return 1;
		if (l == "0" || l == "off" || l == "false" || l == "no") return 0;
		return -1;
	}

	static glm::vec4 LevelColor(Log::Level level, const std::string& text) {
		switch (level) {
		case Log::Level::Error: return UI::Red;
		case Log::Level::Warn:  return UI::Yellow;
		case Log::Level::Dev:   return UI::Gray;
		default: return (text.size() > 1 && text[0] == ']' && text[1] == ' ') ? glm::vec4(0.7f, 0.85f, 1.0f, 1.0f) : UI::White;   // typed commands light blue
		}
	}

	// splits on '\n', then cuts every line to cols characters
	static std::vector<std::string> Wrap(const std::string& text, int cols) {
		std::vector<std::string> out;
		std::string cur;
		auto flush = [&] {
			if (cur.empty()) { out.push_back(""); return; }
			for (size_t i = 0; i < cur.size(); i += cols) out.push_back(cur.substr(i, cols));
			cur.clear();
		};
		for (char c : text) {
			if (c == '\n') flush();
			else if (c == '\t') cur += "    ";
			else if (c != '\r') cur += c;
		}
		flush();
		return out;
	}

	// quoted strings stay one argument
	static Args Tokenize(const std::string& s) {
		Args a;
		size_t i = 0;
		while (i < s.size()) {
			while (i < s.size() && std::isspace((unsigned char)s[i])) i++;
			if (i >= s.size()) break;
			std::string tok;
			if (s[i] == '"') {
				i++;
				while (i < s.size() && s[i] != '"') tok += s[i++];
				i++;
			}
			else while (i < s.size() && !std::isspace((unsigned char)s[i])) tok += s[i++];
			a.push_back(tok);
		}
		return a;
	}

	void ExecuteOne(const std::string& text) {
		Args a = Tokenize(text);
		if (a.empty()) return;
		auto it = entries.find(Lower(a[0]));
		if (it == entries.end()) { Log::Print("unknown command \"", a[0], "\" (type help)"); return; }
		Entry& e = it->second;
		if (e.run) { e.run(a); return; }
		if (a.size() == 1) Log::Print(it->first, " is \"", e.get(), "\"");
		else if (e.set(a[1])) Log::Print(it->first, " set to \"", e.get(), "\"");
		else Log::Print("bad value for ", it->first, ": \"", a[1], "\"");
	}

	void AddBuiltins() {
		auto help = [this](const Args&) {
			for (const auto& [name, e] : entries)
				Log::Print("  ", name, e.get ? " = " + e.get() : "", "   - ", e.help);
		};
		Command("help", "lists every command and variable", help);
		Command("cmdlist", "same as help", help);
		Command("clear", "clears the console WARNING: STILL KEEPS LOGS IN .log FILE", [](const Args&) { Log::ClearRecent(); });
		Command("echo", "prints", [](const Args& a) {
			std::string s;
			for (size_t i = 1; i < a.size(); i++) s += (i > 1 ? " " : "") + a[i];
			Log::Print(s);
		});
		Command("quit", "quits the game", [this](const Args&) { glfwSetWindowShouldClose(win, GLFW_TRUE); });
		Var("developer", "1 = show Log::Dev lines",
		    [] { return std::string(Log::Developer() ? "1" : "0"); },
		    [](const std::string& s) { int b = ParseBool(s); if (b < 0) return false; Log::SetDeveloper(b == 1); return true; });
	}

	void Submit() {
		Log::Print("] ", input);
		if (!input.empty() && (history.empty() || history.back() != input)) history.push_back(input);
		std::string line = input;
		input.clear(); cursor = 0; histIndex = -1; scroll = 0;
		Execute(line);
	}

	void HistoryUp() {
		if (history.empty()) return;
		if (histIndex < 0) { savedInput = input; histIndex = (int)history.size() - 1; }
		else if (histIndex > 0) histIndex--;
		input = history[histIndex]; cursor = input.size();
	}
	void HistoryDown() {
		if (histIndex < 0) return;
		if (histIndex < (int)history.size() - 1) input = history[++histIndex];
		else { histIndex = -1; input = savedInput; }
		cursor = input.size();
	}

	void Complete() {
		if (input.find(' ') != std::string::npos) return;   // only the command name is completed
		std::string pre = Lower(input);
		std::vector<std::string> hits;
		for (const auto& [name, e] : entries) if (name.compare(0, pre.size(), pre) == 0) hits.push_back(name);
		if (hits.empty()) return;
		if (hits.size() == 1) input = hits[0] + " ";
		else {
			Log::Print("] ", input);
			for (const std::string& h : hits) Log::Print("  ", h);
			std::string common = hits[0];
			for (const std::string& h : hits) {
				size_t n = 0;
				while (n < common.size() && n < h.size() && common[n] == h[n]) n++;
				common.resize(n);
			}
			input = common;
		}
		cursor = input.size();
	}

	void Insert(const std::string& s) {
		for (char c : s) {
			if (c < 32 || c > 126) continue;   // the font only has ASCII ???????????
			input.insert(input.begin() + cursor, c);
			cursor++;
		}
	}

	void OnKey(int key, int action, int mods) {
		if (action == GLFW_RELEASE) return;
		if (key == GLFW_KEY_GRAVE_ACCENT) {   // the key left of 1, whatever it is 
			if (action == GLFW_PRESS) { Toggle(); swallowChar = true; }
			return;
		}
		if (!open) return;
		blink = 0.0f;   // keep the cursor visible
		bool ctrl = (mods & GLFW_MOD_CONTROL) != 0;
		switch (key) {
		case GLFW_KEY_ESCAPE:    if (action == GLFW_PRESS) { Close(); escapeUsed = true; } break;
		case GLFW_KEY_ENTER:
		case GLFW_KEY_KP_ENTER:  Submit(); break;
		case GLFW_KEY_BACKSPACE: if (cursor > 0) input.erase(--cursor, 1); break;
		case GLFW_KEY_DELETE:    if (cursor < input.size()) input.erase(cursor, 1); break;
		case GLFW_KEY_LEFT:      if (cursor > 0) cursor--; break;
		case GLFW_KEY_RIGHT:     if (cursor < input.size()) cursor++; break;
		case GLFW_KEY_HOME:      cursor = 0; break;
		case GLFW_KEY_END:       cursor = input.size(); break;
		case GLFW_KEY_UP:        HistoryUp(); break;
		case GLFW_KEY_DOWN:      HistoryDown(); break;
		case GLFW_KEY_PAGE_UP:   scroll += std::max(1, lastRows / 2); break;   // Draw clamps it at the oldest line
		case GLFW_KEY_PAGE_DOWN: scroll = std::max(0, scroll - std::max(1, lastRows / 2)); break;
		case GLFW_KEY_TAB:       Complete(); break;
		case GLFW_KEY_V:         if (ctrl) { const char* clip = glfwGetClipboardString(win); if (clip) Insert(clip); } break;
		default: break;
		}
	}

	void OnChar(unsigned int codepoint) {
		if (!open) { swallowChar = false; return; }
		if (swallowChar) { swallowChar = false; return; }
		if (codepoint >= 32 && codepoint <= 126) Insert(std::string(1, (char)codepoint));
	}

	static void KeyCallback(GLFWwindow* w, int key, int scancode, int action, int mods) {
		Console* c = Target();
		if (!c) return;
		c->OnKey(key, action, mods);
		if (c->prevKey) c->prevKey(w, key, scancode, action, mods);
	}
	static void CharCallback(GLFWwindow* w, unsigned int codepoint) {
		Console* c = Target();
		if (!c) return;
		c->OnChar(codepoint);
		if (c->prevChar) c->prevChar(w, codepoint);
	}
};
