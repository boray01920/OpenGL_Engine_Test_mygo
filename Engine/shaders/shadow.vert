#version 330 core
// Shadow pass: only positions (and uvs for the see-through magenta pixels). Used by ShadowMaps (Shadows.h).
layout (location = 0) in vec3 aPos;
layout (location = 3) in vec2 aTex;

uniform mat4 camMatrix;   // the light's view * projection
uniform mat4 model;

out vec3 worldPos;
out vec2 texCoord;

void main()
{
	worldPos = vec3(model * vec4(aPos, 1.0));
	texCoord = aTex;
	gl_Position = camMatrix * vec4(worldPos, 1.0);
}
