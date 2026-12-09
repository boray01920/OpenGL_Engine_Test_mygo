#include "Engine/Renderer/shaderClass.h"
#include "Engine/Core/Log.h"
#include <stdexcept>

std::string get_file_contents(const char* filename) {
	
	std::ifstream in(filename, std::ios::binary);
	if (in) {
		std::string contents;
		in.seekg(0, std::ios::end);
		contents.resize(in.tellg());
		in.seekg(0, std::ios::beg);
		in.read(&contents[0], contents.size());
		in.close();
		return(contents);
	}
	Log::Error("Shader", "could not open file: ", filename);
	throw std::runtime_error(std::string("could not open file: ") + filename);
}

Shader::Shader(const char* vertexFile, const char* fragmentFile) {
	std::string vertexCode = get_file_contents(vertexFile);
	std::string fragmentCode = get_file_contents(fragmentFile);

	const char* vertexSource = vertexCode.c_str();
	const char* fragmentSource = fragmentCode.c_str();

	int success;
	char infoLog[512];

	GLuint vertexShader = glCreateShader(GL_VERTEX_SHADER);
	glShaderSource(vertexShader, 1, &vertexSource, NULL);
	glCompileShader(vertexShader);
	glGetShaderiv(vertexShader, GL_COMPILE_STATUS, &success);
	if (!success) {
		glGetShaderInfoLog(vertexShader, 512, NULL, infoLog);
		Log::Error("Shader", "VERTEX SHADER COMPILATION FAILED (", vertexFile, ")\n", infoLog);
	}
	else {
		Log::Dev("Shader", "compiled ", vertexFile);
	}

	GLuint fragmentShader = glCreateShader(GL_FRAGMENT_SHADER);
	glShaderSource(fragmentShader, 1, &fragmentSource, NULL);
	glCompileShader(fragmentShader);
	glGetShaderiv(fragmentShader, GL_COMPILE_STATUS, &success);
	if (!success) {
		glGetShaderInfoLog(fragmentShader, 512, NULL, infoLog);
		Log::Error("Shader", "FRAGMENT SHADER COMPILATION FAILED (", fragmentFile, ")\n", infoLog);
	}
	else {
		Log::Dev("Shader", "compiled ", fragmentFile);
	}

	ID = glCreateProgram();
	glAttachShader(ID, vertexShader);
	glAttachShader(ID, fragmentShader);
	glLinkProgram(ID);
	glGetProgramiv(ID, GL_LINK_STATUS, &success);
	if (!success) {
		glGetProgramInfoLog(ID, 512, NULL, infoLog);
		Log::Error("Shader", "SHADER PROGRAM LINKING FAILED (", vertexFile, " + ", fragmentFile, ")\n", infoLog);
	}
	else {
		Log::Dev("Shader", "linked ", vertexFile, " + ", fragmentFile);
	}

	glDeleteShader(vertexShader);	                                               //delete the now useles Vertex and Shader objects
	glDeleteShader(fragmentShader);
}

void Shader::Activate() {
	glUseProgram(ID);
}

void Shader::Delete() {
	glDeleteProgram(ID);
}