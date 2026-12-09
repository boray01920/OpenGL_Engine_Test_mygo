#pragma once
// Logging
//   Log::Info ("Level", "loaded ", n, " objects");   // normal message
//   Log::Warn ("Audio", "could not load '", file, "'");
//   Log::Error("Shader", "compile failed\n", infoLog);
//   Log::Dev  ("Texture", "loaded ", path);           // only with developer mode on (chatty stuff)
//
// Every line goes to the console AND to bin/elephant.log (made fresh each run, next to the exe).
// Each line is written and flushed right away, no queue, so a crash never eats the last messages.
//   [   12.345s  f1234] WARN  Audio: could not load 'boom.wav'
//    time since start   frame   level  category
//
// Developer mode: start the exe with -developer (like Quake's "developer 1"), or set ELEPHANT_DEVELOPER=1.
// The same message is printed at most MAX_REPEATS times, the rest are counted and summed up at shutdown.
//
// The last MAX_RECENT lines are also kept in memory for the ~ console (Log::Recent).
//   Log::Print("plain text")   // console style output: no category, never hidden as a repeat
#include <chrono>
#include <deque>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <mutex>
#include <sstream>
#include <string>

extern "C" __declspec(dllimport) unsigned long __stdcall GetModuleFileNameA(void*, char*, unsigned long);

namespace Log {

enum class Level { Dev, Info, Warn, Error };

const int MAX_REPEATS = 3;   // copies of the exact same line before it goes quiet
const size_t MAX_RECENT = 512;   // lines the ~ console can scroll back through

// one line as the console shows it ("Category: message", no time / frame prefix)
struct Line { Level level; std::string text; };

// all the state, in one place (inline so every .cpp shares the same one)
struct State {
	std::deque<Line> recent;                     // last MAX_RECENT lines, oldest first
	std::ofstream file;
	bool opened = false;                         // tried to open the file yet
	bool developer = false;                      // print Log::Dev lines
	long long frame = 0;                         // bumped by NextFrame() once per frame
	std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
	std::map<std::string, int> seen;             // message -> how many times it came in
	std::recursive_mutex lock;                   // audio callbacks etc. could log from another thread
	int warnings = 0, errors = 0;
};
inline State& S() { static State s; return s; }

// bin/elephant.log
inline std::filesystem::path FilePath() {
	char buf[1024];
	if (GetModuleFileNameA(nullptr, buf, sizeof(buf))) return std::filesystem::path(buf).parent_path() / "elephant.log";
	return "elephant.log";
}

inline void OpenFile() {
	State& s = S();
	if (s.opened) return;
	s.opened = true;
	s.file.open(FilePath(), std::ios::out | std::ios::trunc);
	if (!s.file) { std::cout << "Log: could not open " << FilePath().string() << ", console only" << std::endl; return; }
	// header with the date, so old logs someone sends you can be placed in time
	std::time_t now = std::time(nullptr);
	char date[64];
	std::strftime(date, sizeof(date), "%Y-%m-%d %H:%M:%S", std::localtime(&now));
	s.file << "==== elephant log, started " << date << " ====\n";
	s.file.flush();
}


inline void Write(Level level, const char* category, const std::string& msg) {
	State& s = S();
	std::lock_guard<std::recursive_mutex> guard(s.lock);
	if (level == Level::Warn) s.warnings++;
	if (level == Level::Error) s.errors++;
	if (level == Level::Dev && !s.developer) return;
	OpenFile();

	// empty category
	bool plain = category[0] == '\0';
	std::string text = plain ? msg : std::string(category) + ": " + msg;

	// same message over and over agian? count it and hide the repeats
	int count = plain ? 1 : ++s.seen[text];
	if (count > MAX_REPEATS) return;
	if (count == MAX_REPEATS) text += "   (repeats from now on are hidden, counted at shutdown)";

	static const char* names[] = { "DEV  ", "INFO ", "WARN ", "ERROR" };
	double t = std::chrono::duration<double>(std::chrono::steady_clock::now() - s.start).count();
	char prefix[64];
	std::snprintf(prefix, sizeof(prefix), "[%9.3fs  f%-6lld] %s ", t, s.frame, names[(int)level]);
	std::string line = prefix + text;

	(level >= Level::Warn ? std::cerr : std::cout) << line << std::endl;
	if (s.file) { s.file << line << '\n'; s.file.flush(); }   // flush every line

	//~ console
	s.recent.push_back({ level, text });
	if (s.recent.size() > MAX_RECENT) s.recent.pop_front();
}


template <typename... Args>
inline std::string Join(const Args&... args) { // glue
	std::ostringstream o;
	(o << ... << args);
	return o.str();
}

template <typename... Args> inline void Dev  (const char* cat, const Args&... a) { if (S().developer) Write(Level::Dev, cat, Join(a...)); }
template <typename... Args> inline void Info (const char* cat, const Args&... a) { Write(Level::Info,  cat, Join(a...)); }
template <typename... Args> inline void Warn (const char* cat, const Args&... a) { Write(Level::Warn,  cat, Join(a...)); }
template <typename... Args> inline void Error(const char* cat, const Args&... a) { Write(Level::Error, cat, Join(a...)); }
template <typename... Args> inline void Print(const Args&... a)                  { Write(Level::Info,  "",  Join(a...)); }

// copy of the in-memory lines (oldest first) --console--
inline std::deque<Line> Recent() { std::lock_guard<std::recursive_mutex> g(S().lock); return S().recent; }
inline void ClearRecent()        { std::lock_guard<std::recursive_mutex> g(S().lock); S().recent.clear(); }   // the file keeps everything

inline bool Developer() { return S().developer; }
inline void SetDeveloper(bool on) { S().developer = on; Info("Log", "developer mode ", on ? "on" : "off"); }

// call once per frame from the main loop, so every line says which frame it came from
inline void NextFrame() { S().frame++; }

// crashes
inline void OnSignal(int sig) {
	const char* name = sig == SIGSEGV ? "SIGSEGV (bad memory access)" : sig == SIGFPE ? "SIGFPE (math error)" :
	                   sig == SIGILL ? "SIGILL (illegal instruction)" : sig == SIGABRT ? "SIGABRT (abort)" : "unknown signal";
	Write(Level::Error, "Crash", Join("game crashed: ", name));
	std::signal(sig, SIG_DFL);
	std::raise(sig);
}

// uncaught C++ exceptions 
// the shader loader throws when a file is missing eg
inline void OnTerminate() {
	std::string what = "unknown exception";
	if (std::exception_ptr e = std::current_exception()) {
		try { std::rethrow_exception(e); }
		catch (const std::exception& ex) { what = ex.what(); }
		catch (...) {}
	}
	Write(Level::Error, "Crash", Join("uncaught exception: ", what));
	std::abort();
}

// reads -developer from the command line
// hooks up the crash handlers
inline void Init(int argc = 0, char** argv = nullptr) {
	bool dev = false;
	for (int i = 1; i < argc; i++)
		if (std::strcmp(argv[i], "-developer") == 0) dev = true;
	if (const char* env = std::getenv("ELEPHANT_DEVELOPER")) dev = dev || (env[0] && env[0] != '0');
	S().developer = dev;

	std::signal(SIGSEGV, OnSignal);
	std::signal(SIGFPE, OnSignal);
	std::signal(SIGILL, OnSignal);
	std::signal(SIGABRT, OnSignal);
	std::set_terminate(OnTerminate);

	Info("Log", "writing to ", FilePath().string(), dev ? " (developer mode)" : "");
}

// call at the end of main()
// hidden repeat counts + totals
inline void Shutdown() {
	State& s = S();
	std::lock_guard<std::recursive_mutex> guard(s.lock);
	for (const auto& [msg, count] : s.seen)
		if (count > MAX_REPEATS) Write(Level::Info, "Log", Join("hidden ", count - MAX_REPEATS, " more copies of: ", msg));
	Write(Level::Info, "Log", Join("shut down after ", s.frame, " frames, ", s.warnings, " warnings, ", s.errors, " errors"));
	s.file.close();
}

}
