#version 330 core
// Shadow pass
// Point lights store distance / far (so any cube face can be compared the same way), the sun normal depth.
in vec3 worldPos;
in vec2 texCoord;

uniform sampler2D diffuse0;
uniform bool hasDiffuse;
uniform vec3  shadowLightPos;
uniform float shadowFar;
uniform bool  shadowLinear;

void main()
{
	// magenta pixels are holes, light goes through them too
	if (hasDiffuse) {
		vec3 texRGB = texture(diffuse0, texCoord).rgb;
		if (distance(texRGB, vec3(1.0, 0.0, 1.0)) < 0.05) {discard;}
	}
	gl_FragDepth = shadowLinear ? length(worldPos - shadowLightPos) / shadowFar : gl_FragCoord.z;
}