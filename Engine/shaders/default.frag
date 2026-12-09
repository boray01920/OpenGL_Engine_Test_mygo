#version 330 core
out vec4 FragColor;

in vec3 crntPos;
in vec3 Normal;
in vec3 color;
in vec2 texCoord;

uniform sampler2D diffuse0;
uniform sampler2D specular0;
uniform sampler2D emissive0;

// point lights, filled by UploadLights (Engine/Renderer/Lights.h)
const int MAX_LIGHTS = 64;
uniform int   numLights;
uniform vec3  lightPos[MAX_LIGHTS];
uniform vec3  lightColor[MAX_LIGHTS];     // brightness already in it (1 = normal)
uniform float lightRange[MAX_LIGHTS];     // meters
uniform float lightReach[MAX_LIGHTS];     // meters, nothing past this (and the shadow distances are stored / this)
uniform int   lightFalloff[MAX_LIGHTS];   // 0 linear (Quake), 1 inverse, 2 inverse square, 3 none
uniform int   lightShadow[MAX_LIGHTS];    // slot in the shadow atlas, -1 = no shadow
uniform float ambient;                    // light everything gets
uniform float angleScale;                 // Quake _anglescale: how much the surface angle matters (0.5 = Quake)

// sun
uniform bool  sunOn;
uniform vec3  sunToLight;                 // points AT the sun
uniform vec3  sunColor;

// shadow maps, from ShadowMaps (Engine/Renderer/Shadows.h)
uniform sampler2DShadow shadowAtlas;
uniform vec2  shadowTile;                 // one tile in atlas uv
uniform float shadowTileTexels;           // one tile in texels
uniform int   shadowSlotsX;               // slots per atlas row (a slot = 3x2 tiles)
uniform sampler2DShadow sunShadowMap;
uniform bool  sunShadowOn;
uniform mat4  sunMatrix;
uniform float sunTexelWorld;              // size of one sun shadow texel in meters
uniform float sunBias;

uniform vec3 camPos;
uniform bool hasDiffuse;
uniform bool hasSpecular;
uniform bool hasEmissive;
uniform vec4 baseColorFactor;
uniform vec3 emissiveFactor;

// 0 = in shadow, 1 = lit. The tile layout must match ShadowMaps::FaceBasis (+X -X +Y -Y +Z -Z)
float PointShadow(int i, vec3 normal) {
	int slot = lightShadow[i];
	if (slot < 0) return 1.0;

	// push the point off the surface by about 1.5 shadow texels (they get bigger further from the light)
	float d0 = length(crntPos - lightPos[i]);
	vec3 L = crntPos + normal * (2.0 * d0 / shadowTileTexels) * 1.5 - lightPos[i];

	// which cube face: the biggest axis
	vec3 a = abs(L);
	int face;
	vec3 f;
	if (a.x >= a.y && a.x >= a.z) { face = L.x > 0.0 ? 0 : 1; f = vec3(sign(L.x), 0.0, 0.0); }
	else if (a.y >= a.z)          { face = L.y > 0.0 ? 2 : 3; f = vec3(0.0, sign(L.y), 0.0); }
	else                          { face = L.z > 0.0 ? 4 : 5; f = vec3(0.0, 0.0, sign(L.z)); }
	vec3 up = (face == 2 || face == 3) ? vec3(0.0, 0.0, 1.0) : vec3(0.0, 1.0, 0.0);
	vec3 s = normalize(cross(f, up));   // same as glm::lookAt
	vec3 u = cross(s, f);
	vec2 uv = vec2(dot(L, s), dot(L, u)) / dot(L, f) * 0.5 + 0.5;

	// stay inside the tile so the smoothing does not read the next one
	float inset = 1.5 / shadowTileTexels;
	uv = clamp(uv, vec2(inset), vec2(1.0 - inset));
	vec2 tile = vec2(float((slot % shadowSlotsX) * 3 + face % 3), float((slot / shadowSlotsX) * 2 + face / 3));
	vec2 base = (tile + uv) * shadowTile;

	float ref = length(L) / lightReach[i] - 0.001;
	vec2 texel = shadowTile / shadowTileTexels;
	float lit = texture(shadowAtlas, vec3(base + vec2(-0.5, -0.5) * texel, ref))
	          + texture(shadowAtlas, vec3(base + vec2( 0.5, -0.5) * texel, ref))
	          + texture(shadowAtlas, vec3(base + vec2(-0.5,  0.5) * texel, ref))
	          + texture(shadowAtlas, vec3(base + vec2( 0.5,  0.5) * texel, ref));
	return lit * 0.25;
}

float SunShadow(vec3 normal) {
	if (!sunShadowOn) return 1.0;
	vec4 p = sunMatrix * vec4(crntPos + normal * sunTexelWorld * 1.5, 1.0);
	vec3 q = p.xyz / p.w * 0.5 + 0.5;
	if (q.x < 0.0 || q.x > 1.0 || q.y < 0.0 || q.y > 1.0 || q.z > 1.0) return 1.0;   // outside the map: lit
	vec2 texel = 1.0 / vec2(textureSize(sunShadowMap, 0));
	float ref = q.z - sunBias;
	float lit = texture(sunShadowMap, vec3(q.xy + vec2(-0.5, -0.5) * texel, ref))
	          + texture(sunShadowMap, vec3(q.xy + vec2( 0.5, -0.5) * texel, ref))
	          + texture(sunShadowMap, vec3(q.xy + vec2(-0.5,  0.5) * texel, ref))
	          + texture(sunShadowMap, vec3(q.xy + vec2( 0.5,  0.5) * texel, ref));
	return lit * 0.25;
}

void main() {
	//RGB [255 0 255] will never render
	//use it with that ugly ass shade of purple

	if (hasDiffuse) {
		vec3 texRGB = texture(diffuse0, texCoord).rgb;
		if (distance(texRGB, vec3(1.0, 0.0, 1.0)) < 0.05) {discard;}
	}

	vec3 normal = normalize(Normal);
	vec3 viewDirection = normalize(camPos - crntPos);
	float specularLight = 0.50f;

	// add up every light: diffuse goes on the texture, specular on top of it
	vec3 diffuseSum = vec3(ambient);
	vec3 specularSum = vec3(0.0);
	for (int i = 0; i < numLights; i++) {
		vec3 toLight = lightPos[i] - crntPos;
		float dist = length(toLight);
		if (dist > lightReach[i]) continue;
		vec3 lightDirection = toLight / max(dist, 0.0001);

		// how much is left at this distance
		float range = lightRange[i];
		float fall;
		if      (lightFalloff[i] == 0) fall = max(1.0 - dist / range, 0.0);
		else if (lightFalloff[i] == 1) fall = min(range / max(dist, 0.001), 4.0);
		else if (lightFalloff[i] == 2) fall = min(pow(range / max(dist, 0.001), 2.0), 4.0);
		else                           fall = dist < range ? 1.0 : 0.0;
		if (fall <= 0.0) continue;

		// Quake style: facing away = nothing, otherwise half of it no matter the angle (angleScale 0.5)
		float d = dot(normal, lightDirection);
		if (d <= 0.0) continue;
		float diffuse = (1.0 - angleScale) + angleScale * d;

		float shadow = PointShadow(i, normal);
		if (shadow <= 0.0) continue;

		vec3 reflectionDirection = reflect(-lightDirection, normal);
		float specAmount = pow(max(dot(viewDirection, reflectionDirection), 0.0f), 16);

		diffuseSum  += lightColor[i] * diffuse * fall * shadow;
		specularSum += lightColor[i] * specAmount * specularLight * fall * shadow;
	}

	// the sun: same everywhere, only the angle and the shadow change it
	if (sunOn) {
		float d = dot(normal, sunToLight);
		if (d > 0.0) {
			float shadow = SunShadow(normal);
			float diffuse = (1.0 - angleScale) + angleScale * d;
			vec3 reflectionDirection = reflect(-sunToLight, normal);
			float specAmount = pow(max(dot(viewDirection, reflectionDirection), 0.0f), 16);
			diffuseSum  += sunColor * diffuse * shadow;
			specularSum += sunColor * specAmount * specularLight * shadow;
		}
	}
	diffuseSum = max(diffuseSum, vec3(0.0));   // negative lights (Quake darklights) can not go below black

	vec4 baseColor = (hasDiffuse ? texture(diffuse0, texCoord) : vec4(1.0)) * baseColorFactor;
	float specMask = hasSpecular ? texture(specular0, texCoord).r : 0.0;
	vec3 emissive = emissiveFactor * (hasEmissive ? texture(emissive0, texCoord).rgb : vec3(1.0));

	FragColor = vec4(baseColor.rgb * diffuseSum + specMask * max(specularSum, vec3(0.0)) + emissive, baseColor.a);
}
