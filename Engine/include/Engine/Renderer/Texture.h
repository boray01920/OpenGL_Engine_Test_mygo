#ifndef TEXTURE_CLASS_H
#define TEXTURE_CLASS_H

#include <string>
#include <glad/glad.h>
#include <stb/stb_image.h>
#include "Engine/Renderer/shaderClass.h"

class Texture {
	public:
		GLuint ID = 0;
		std::string type;        // was const char*
		GLuint unit = 0;
		bool valid = false;

		Texture(const char* image, const char* texType, GLuint slot);

			void texUnit(Shader& shader, const char* uniform, GLuint unit);
			void Bind();
			void Unbind();
			void Delete();

};

#endif
